#pragma once

#include "core/ConnectionConfig.h"
#include "core/QueryResult.h"
#include "db/DbClient.h"

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <atomic>
#include <mutex>
#include <deque>
#include <functional>
#include <memory>
#include <optional>

class DbSession;
class SshTunnel;

// A long job on a session's connection (export, import), created by DbSession::runTask.
// Lives on the session's thread and deletes itself after finished().
class DbTask : public QObject {
    Q_OBJECT
public:
    // Stops the work at its next row or statement, and kills the statement it is waiting for.
    void cancel();
    bool isCancelled() const { return m_cancelled.load(); }
    // For work that runs its statements on a connection of its own: cancel() stops them there.
    void setCanceller(Canceller canceller);

    // For the work itself, on the worker thread. reportDue() is true about ten times a
    // second, so that a per-row caller does not format a message for every row.
    bool reportDue();
    void report(qint64 done, qint64 total, const QString &detail);  // total <= 0: unknown

signals:
    void progress(qint64 done, qint64 total, const QString &detail);
    void finished(const QString &error);  // empty on success and after a cancel (see isCancelled)

private:
    friend class DbSession;
    explicit DbTask(DbSession *session);

    DbSession *m_session;
    std::atomic<bool> m_cancelled{false};
    std::atomic<bool> m_running{false};
    std::mutex m_cancellerMutex;
    Canceller m_canceller;  // empty: the session's connection
    qint64 m_lastReportMs = -1;  // worker thread
};

// One live connection. All SQL runs on a dedicated worker thread in submission
// order; callbacks are delivered on the caller's thread through `context`
// and are dropped if `context` has been destroyed.
//
// A connection that dies (idle timeout, network loss, dead SSH tunnel) is replaced
// transparently: the session reconnects, restarts the tunnel when needed and selects
// the current database again. A statement is repeated on the new connection only when
// the server cannot have seen it (Delivery::NotSent); otherwise it fails with a message
// saying that its outcome is unknown.
class DbSession : public QObject {
    Q_OBJECT
public:
    //  Closed --open()--> Opening --ok--> Open
    //                             --error--> Closed
    //  Open --connection lost--> Reconnecting --ok--> Open
    //                                         --error--> Disconnected
    //  Disconnected --next statement--> Reconnecting
    //  any --close()--> Closed
    enum class State { Closed, Opening, Open, Reconnecting, Disconnected };

    struct ServerInfo {
        QString version;     // "MySQL 8.4.3", "PostgreSQL 17.6", "SQLite 3.51.0"
        QString tlsVersion;  // "TLSv1.3", empty when not encrypted
        QString connectedDatabase;  // DbClient::connectedDatabase
    };

    using OpenCallback = std::function<void(const QString &error)>;
    using ResultCallback = std::function<void(const QueryResult &)>;
    using BatchCallback = std::function<void(const QList<QueryResult> &)>;

    explicit DbSession(ConnectionConfig config, QObject *parent = nullptr);
    ~DbSession() override;

    const ConnectionConfig &config() const { return m_config; }
    State state() const { return m_state; }
    const ServerInfo &serverInfo() const { return m_serverInfo; }
    bool isBusy() const { return m_pending > 0; }
    QString database() const { return m_database; }
    quint64 connectionId() const { return m_threadId; }

    void open(QObject *context, OpenCallback done);
    void close();

    // Single statement. Logged via statementExecuted unless log == false.
    void exec(const QString &sql, QObject *context, ResultCallback done, bool log = true);
    // Several statements in order. Stops at the first error.
    // With transaction == true, wraps them in START TRANSACTION / COMMIT and rolls back on error.
    // rowLimit > 0 keeps at most that many rows per result set and marks the rest as truncated.
    void execBatch(const QStringList &statements, bool transaction, QObject *context, BatchCallback done,
                   int rowLimit = 0);
    // Any successful USE statement (here or through exec/execBatch) updates database()
    // and emits databaseChanged.
    void useDatabase(const QString &database, QObject *context, ResultCallback done);

    // Runs `work` on the worker thread with exclusive use of the connection, in order with
    // everything else. It returns an error text, empty on success. Connect to the task's
    // signals right after this call.
    using TaskWork = std::function<QString(DbClient &, DbTask &)>;
    DbTask *runTask(TaskWork work);

    // Stops whatever is running now (KILL QUERY, a PostgreSQL cancel request). Returns immediately.
    void cancel();

signals:
    void busyChanged(bool busy);
    void statementExecuted(const QDateTime &at, const QString &sql, const QueryResult &result);
    void databaseChanged(const QString &database);
    // A new connection replaced a dead one. User variables, temporary tables, session
    // settings and any open transaction of the old connection are gone.
    void reconnected();

private:
    // What a job found out about the connection, as far as repeating the job goes.
    enum class Loss {
        None,
        BeforeFirstStatement,  // nothing of the job reached the server: safe to run it again
        Midway,                // part of the job ran, or may have
    };

    struct Job {
        std::function<Loss(DbClient &)> run;                        // worker thread
        std::function<void(const QString &reconnectError)> finish;  // main thread, after any reconnect
        bool repeated = false;
    };

    struct Connected {
        QString error;
        ServerInfo info;
        quint64 threadId = 0;
        QString database;
        Canceller canceller;
    };

    void enqueue(Job job);
    void pump();
    void jobRan(Loss loss);
    void finishFront(const QString &reconnectError);
    void setDatabase(const QString &database);
    void followDatabase(const QString &database, const QString &serverDatabase);
    static void runCanceller(const Canceller &canceller);
    friend class DbTask;
    static void describeLoss(QueryResult &result, const QString &message, const QString &reconnectError);

    using TargetReady = std::function<void(const ConnectTarget &target, const QString &error)>;
    void resolveTarget(bool reuseTunnel, TargetReady ready);
    void connectWorker(const ConnectTarget &target, std::function<void(const Connected &)> done);
    void reconnect(Loss loss, bool reuseTunnel);

    ConnectionConfig m_config;
    ConnectTarget m_target;
    State m_state = State::Closed;
    ServerInfo m_serverInfo;
    QString m_database;
    quint64 m_threadId = 0;
    int m_pending = 0;
    quint64 m_epoch = 0;  // bumped by open() and close(); stale connect results are dropped

    std::deque<Job> m_queue;
    bool m_frontRunning = false;

    QThread m_thread;
    QObject *m_worker = nullptr;  // lives on m_thread; jobs are posted to it
    Canceller m_canceller;                 // stops what the session's connection runs
    std::unique_ptr<DbClient> m_client;    // only touched from m_thread
    QString m_workerDatabase;               // only touched from m_thread: the connection's current database
    SshTunnel *m_tunnel = nullptr;
};
