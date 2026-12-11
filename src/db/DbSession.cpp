#include "db/DbSession.h"

#include "core/SqlDialect.h"
#include "db/SshTunnel.h"

#include <QElapsedTimer>
#include <QThreadPool>

namespace {

// The server-side current database is the source of truth; re-read it after any USE.
std::optional<QString> databaseAfter(DbClient &client, const QueryResult &result)
{
    if (!result.ok() || !SqlDialect::selectsDatabase(client.type(), result.sql))
        return std::nullopt;
    return client.currentDatabase();
}

bool lost(const QueryResult &r)
{
    return r.delivery != Delivery::Answered;
}

} // namespace

DbTask::DbTask(DbSession *session) : QObject(session), m_session(session) {}

void DbTask::cancel()
{
    m_cancelled = true;
    if (!m_running)
        return;
    Canceller own;
    {
        std::lock_guard<std::mutex> lock(m_cancellerMutex);
        own = m_canceller;
    }
    if (own)
        DbSession::runCanceller(own);
    else
        m_session->cancel();
}

void DbTask::setCanceller(Canceller canceller)
{
    std::lock_guard<std::mutex> lock(m_cancellerMutex);
    m_canceller = std::move(canceller);
}

bool DbTask::reportDue()
{
    static const QElapsedTimer clock = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    const qint64 now = clock.elapsed();
    if (m_lastReportMs >= 0 && now - m_lastReportMs < 100)
        return false;
    m_lastReportMs = now;
    return true;
}

void DbTask::report(qint64 done, qint64 total, const QString &detail)
{
    emit progress(done, total, detail);
}

DbSession::DbSession(ConnectionConfig config, QObject *parent)
    : QObject(parent), m_config(std::move(config)), m_client(DbClient::create(m_config.dbType))
{
    m_thread.setObjectName(QStringLiteral("mage-db-") + m_config.name);
    m_worker = new QObject;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
}

DbSession::~DbSession()
{
    // Close the client on its own thread, then stop the thread.
    QMetaObject::invokeMethod(m_worker, [client = m_client.get()] { client->close(); }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

void DbSession::enqueue(Job job)
{
    if (++m_pending == 1)
        emit busyChanged(true);
    m_queue.push_back(std::move(job));
    pump();
}

void DbSession::pump()
{
    if (m_frontRunning || m_queue.empty() || m_state == State::Opening)
        return;
    m_frontRunning = true;
    QMetaObject::invokeMethod(m_worker, [this, run = m_queue.front().run] {
        const Loss loss = run(*m_client);
        QMetaObject::invokeMethod(this, [this, loss] { jobRan(loss); });
    });
}

void DbSession::jobRan(Loss loss)
{
    if (loss == Loss::None)
        finishFront({});
    else if (m_state == State::Closed)
        finishFront(tr("接続は閉じられています。"));
    else
        reconnect(loss, true);
}

void DbSession::finishFront(const QString &reconnectError)
{
    Job job = std::move(m_queue.front());
    m_queue.pop_front();
    m_frontRunning = false;
    if (--m_pending == 0)
        emit busyChanged(false);
    pump();
    job.finish(reconnectError);
}

void DbSession::resolveTarget(bool reuseTunnel, TargetReady ready)
{
    if (!m_config.ssh.enabled) {
        ready(ConnectTarget::direct(m_config), {});
        return;
    }
    if (reuseTunnel && m_tunnel && m_tunnel->isRunning()) {
        ready(ConnectTarget::viaTunnel(m_config, m_tunnel->localPort()), {});
        return;
    }
    if (!m_tunnel)
        m_tunnel = new SshTunnel(this);
    m_tunnel->start(m_config.ssh, m_config.effectiveHost(), m_config.port,
                    [this, ready = std::move(ready)](int localPort, const QString &error) {
                        ready(error.isEmpty() ? ConnectTarget::viaTunnel(m_config, localPort) : ConnectTarget{}, error);
                    });
}

void DbSession::connectWorker(const ConnectTarget &target, std::function<void(const Connected &)> done)
{
    m_target = target;
    // A reconnect selects the database the old connection was using, which only the
    // worker knows for certain (a USE may have run in the job that lost the connection).
    const bool restoreDatabase = m_state == State::Reconnecting;
    QMetaObject::invokeMethod(m_worker, [this, target, restoreDatabase, done = std::move(done)]() mutable {
        const QString database = restoreDatabase ? m_workerDatabase : QString();
        Connected c;
        ErrorKind kind = ErrorKind::Other;
        bool ok = m_client->open(target, database, &c.error, &kind);
        if (!ok && !database.isEmpty() && kind == ErrorKind::UnknownDatabase) {
            // The database was dropped meanwhile: better connected without one than not at all.
            c.error.clear();
            ok = m_client->open(target.withoutSelectedDatabase(), {}, &c.error);
        }
        if (ok) {
            c.database = m_client->currentDatabase();
            m_workerDatabase = c.database;
            c.info.version = m_client->serverVersion();
            c.info.tlsVersion = m_client->tlsVersion();
            c.info.connectedDatabase = m_client->connectedDatabase();
            c.threadId = m_client->connectionId();
            c.canceller = m_client->canceller();
        }
        QMetaObject::invokeMethod(this, [c, done = std::move(done)] { done(c); });
    });
}

void DbSession::open(QObject *context, OpenCallback done)
{
    QPointer<QObject> ctx(context);
    if (m_config.ssh.enabled && m_config.hostType == HostType::Socket) {
        m_state = State::Closed;
        if (ctx)
            done(tr("SSH 経由ではソケット接続を使えません。接続方式を Host/IP にしてください。"));
        return;
    }
    const quint64 epoch = ++m_epoch;
    m_state = State::Opening;
    // Other types learn theirs from the server once connected.
    m_database = m_config.dbType == DbType::MySql ? m_config.database : QString();
    resolveTarget(false, [this, epoch, ctx, done = std::move(done)](const ConnectTarget &target, const QString &error) {
        if (epoch != m_epoch)
            return;
        if (!error.isEmpty()) {
            m_state = State::Closed;
            if (ctx)
                done(error);
            return;
        }
        if (++m_pending == 1)
            emit busyChanged(true);
        connectWorker(target, [this, epoch, ctx, done](const Connected &c) {
            if (--m_pending == 0)
                emit busyChanged(false);
            if (epoch != m_epoch) {
                if (ctx)
                    done(tr("接続は閉じられています。"));
                return;
            }
            m_state = c.error.isEmpty() ? State::Open : State::Closed;
            m_serverInfo = c.info;
            m_threadId = c.threadId;
            m_canceller = c.canceller;
            if (c.error.isEmpty())
                setDatabase(c.database);
            pump();
            if (ctx)
                done(c.error);
        });
    });
}

void DbSession::reconnect(Loss loss, bool reuseTunnel)
{
    const quint64 epoch = m_epoch;
    m_state = State::Reconnecting;
    const bool tunnelReused = reuseTunnel && m_tunnel && m_tunnel->isRunning();
    resolveTarget(reuseTunnel, [this, epoch, loss, tunnelReused](const ConnectTarget &target, const QString &error) {
        if (epoch != m_epoch)
            return;
        if (!error.isEmpty()) {
            m_state = State::Disconnected;
            finishFront(error);
            return;
        }
        connectWorker(target, [this, epoch, loss, tunnelReused](const Connected &c) {
            if (epoch != m_epoch)
                return;
            if (!c.error.isEmpty()) {
                // An ssh process can outlive its connection for a while; a fresh tunnel settles it.
                if (tunnelReused) {
                    reconnect(loss, false);
                    return;
                }
                m_state = State::Disconnected;
                finishFront(c.error);
                return;
            }
            m_state = State::Open;
            m_serverInfo = c.info;
            m_threadId = c.threadId;
            m_canceller = c.canceller;
            setDatabase(c.database);
            emit reconnected();
            Job &front = m_queue.front();
            if (loss == Loss::BeforeFirstStatement && !front.repeated) {
                front.repeated = true;
                m_frontRunning = false;
                pump();
            } else {
                finishFront({});
            }
        });
    });
}

void DbSession::close()
{
    ++m_epoch;
    QMetaObject::invokeMethod(m_worker, [client = m_client.get()] { client->close(); }, Qt::QueuedConnection);
    if (m_tunnel)
        m_tunnel->stop();
    const bool reconnecting = m_state == State::Reconnecting;
    m_state = State::Closed;
    // The reconnect's own callbacks are stale now, so its job would never finish.
    if (reconnecting)
        finishFront(tr("接続は閉じられています。"));
}

void DbSession::describeLoss(QueryResult &r, const QString &message, const QString &reconnectError)
{
    r.error = reconnectError.isEmpty() ? message
                                       : message + QLatin1Char('\n') + tr("再接続できませんでした: %1").arg(reconnectError);
}

void DbSession::exec(const QString &sql, QObject *context, ResultCallback done, bool log)
{
    struct Run {
        QueryResult result;
        QDateTime at;
        std::optional<QString> database;
        QString serverDatabase;  // where the connection is after a USE (SQL Server)
    };
    auto run = std::make_shared<Run>();
    QPointer<QObject> ctx(context);
    Job job;
    job.run = [this, sql, run](DbClient &client) {
        run->result = client.query(sql);
        run->at = QDateTime::currentDateTime();
        run->database = databaseAfter(client, run->result);
        if (run->database) {
            m_workerDatabase = *run->database;
            run->serverDatabase = client.connectedDatabase();
        }
        switch (run->result.delivery) {
        case Delivery::Answered: return Loss::None;
        case Delivery::NotSent: return Loss::BeforeFirstStatement;
        case Delivery::Unknown: break;
        }
        return Loss::Midway;
    };
    job.finish = [this, run, ctx, log, done = std::move(done)](const QString &reconnectError) {
        QueryResult &r = run->result;
        if (r.delivery == Delivery::NotSent)
            describeLoss(r, tr("サーバーとの接続が切れていたため、この文は実行されていません。"), reconnectError);
        else if (r.delivery == Delivery::Unknown)
            describeLoss(r, tr("実行中にサーバーとの接続が切れました。この文が実行されたかどうかは分かりません。"), reconnectError);
        if (run->database)
            followDatabase(*run->database, run->serverDatabase);
        if (log)
            emit statementExecuted(run->at, r.sql, r);
        if (ctx && done)
            done(r);
    };
    enqueue(std::move(job));
}

void DbSession::execBatch(const QStringList &statements, bool transaction, QObject *context, BatchCallback done,
                          int rowLimit)
{
    // The role of the statement a batch stopped at decides what a lost connection means.
    enum class Step { Begin, Body, Commit, Rollback };
    struct Run {
        QList<QueryResult> results;
        QList<QDateTime> times;
        std::optional<QString> database;
        QString serverDatabase;
        Step last = Step::Body;
    };
    auto run = std::make_shared<Run>();
    QPointer<QObject> ctx(context);
    Job job;
    job.run = [this, statements, transaction, rowLimit, run](DbClient &client) {
        *run = Run{};
        Fetch fetch;
        fetch.rowLimit = rowLimit;
        auto step = [&](Step kind, const QString &sql) {
            run->last = kind;
            run->results << client.query(sql, fetch);
            run->times << QDateTime::currentDateTime();
            if (auto db = databaseAfter(client, run->results.last())) {
                run->database = db;
                m_workerDatabase = *db;
                run->serverDatabase = client.connectedDatabase();
            }
            return run->results.last().ok();
        };
        bool ok = true;
        if (transaction)
            ok = step(Step::Begin, SqlDialect::begin(client.type()));
        for (int i = 0; ok && i < statements.size(); ++i)
            ok = step(Step::Body, statements[i]);
        // A dead connection has rolled back by itself; there is nothing left to end.
        if (transaction && !lost(run->results.last()))
            ok ? step(Step::Commit, QStringLiteral("COMMIT;")) : step(Step::Rollback, QStringLiteral("ROLLBACK;"));
        if (run->results.isEmpty() || !lost(run->results.last()))
            return Loss::None;
        return run->results.size() == 1 && run->results.last().delivery == Delivery::NotSent ? Loss::BeforeFirstStatement
                                                                                           : Loss::Midway;
    };
    job.finish = [this, transaction, run, ctx, done = std::move(done)](const QString &reconnectError) {
        if (!run->results.isEmpty() && lost(run->results.last())) {
            QueryResult &r = run->results.last();
            const bool unknown = r.delivery == Delivery::Unknown;
            QString message;
            if (!transaction)
                message = unknown ? tr("実行中にサーバーとの接続が切れました。この文が実行されたかどうかは分かりません。"
                                       "これ以降の文は実行されていません。")
                                  : tr("サーバーとの接続が切れたため、この文とそれ以降の文は実行されていません。");
            else if (run->last == Step::Commit && unknown)
                message = tr("COMMIT の途中でサーバーとの接続が切れました。変更が確定したかどうかは分かりません。");
            else
                message = tr("サーバーとの接続が切れたため、トランザクションはロールバックされました。"
                             "変更は適用されていません。");
            describeLoss(r, message, reconnectError);
        }
        if (run->database)
            followDatabase(*run->database, run->serverDatabase);
        for (int i = 0; i < run->results.size(); ++i)
            emit statementExecuted(run->times[i], run->results[i].sql, run->results[i]);
        if (ctx && done)
            done(run->results);
    };
    enqueue(std::move(job));
}

DbTask *DbSession::runTask(TaskWork work)
{
    struct Run {
        QString error;
        bool started = false;
    };
    auto run = std::make_shared<Run>();
    auto *task = new DbTask(this);
    Job job;
    job.run = [task, run, work = std::move(work)](DbClient &client) {
        // Not started on a dead connection, so that the session can replace it first.
        if (!client.isAlive())
            return Loss::BeforeFirstStatement;
        run->started = true;
        task->m_running = true;
        run->error = work(client, *task);
        task->m_running = false;
        return client.isOpen() ? Loss::None : Loss::Midway;
    };
    job.finish = [task, run](const QString &reconnectError) {
        if (!run->started)
            run->error = tr("サーバーとの接続が切れています。") + QLatin1Char('\n')
                         + tr("再接続できませんでした: %1").arg(reconnectError);
        emit task->finished(run->error);
        task->deleteLater();
    };
    enqueue(std::move(job));
    return task;
}

void DbSession::useDatabase(const QString &database, QObject *context, ResultCallback done)
{
    const QString sql = SqlDialect::use(m_config.dbType, database);
    if (!sql.isEmpty()) {
        exec(sql, context, std::move(done));
        return;
    }
    // SQLite names an attached database in each statement; nothing has to be selected.
    QPointer<QObject> ctx(context);
    QMetaObject::invokeMethod(this, [this, database, ctx, done = std::move(done)] {
        setDatabase(database);
        if (ctx && done)
            done(QueryResult{});
    }, Qt::QueuedConnection);
}

// A USE can move a SQL Server connection to another database while the schema stays "dbo": the
// sidebar and the status bar have to be told even though the schema name did not change.
void DbSession::followDatabase(const QString &database, const QString &serverDatabase)
{
    const bool moved = !serverDatabase.isEmpty() && serverDatabase != m_serverInfo.connectedDatabase;
    if (moved)
        m_serverInfo.connectedDatabase = serverDatabase;
    if (moved && m_database == database) {
        emit databaseChanged(database);
        return;
    }
    setDatabase(database);
}

void DbSession::setDatabase(const QString &database)
{
    if (m_database == database)
        return;
    m_database = database;
    emit databaseChanged(database);
}

void DbSession::cancel()
{
    if (isBusy() && m_canceller)
        runCanceller(m_canceller);
}

void DbSession::runCanceller(const Canceller &canceller)
{
    // A cancel opens a connection of its own; the caller must not wait for it.
    QThreadPool::globalInstance()->start([canceller] { canceller(); });
}
