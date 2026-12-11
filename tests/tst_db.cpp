// Integration tests against a real server.
// MAGE_TEST_MYSQL=host:port:user:password (skipped when unset).
#include "core/SqlText.h"
#include "core/StructureEditModel.h"
#include "core/TableStructure.h"
#include "db/DbSession.h"
#include "db/DataTransfer.h"
#include "db/MySqlClient.h"

#include <functional>

#include <QScopeGuard>
#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>

// A throwaway self-signed CA unrelated to any server.
static const char kUnrelatedCa[] = R"(-----BEGIN CERTIFICATE-----
MIICwjCCAaoCCQD+AbcXK1ytRzANBgkqhkiG9w0BAQsFADAiMSAwHgYDVQQDDBdz
aXJlbi10ZXN0LXVucmVsYXRlZC1jYTAgFw0yNjEyMDQwNTM1MThaGA8yMTI2MTEx
MDA1MzUxOFowIjEgMB4GA1UEAwwXc2lyZW4tdGVzdC11bnJlbGF0ZWQtY2EwggEi
MA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQDKBCR3xQP7nprprScpMBHoU39Q
LmQLrTh5JcZKTJ3/MZ5gGK8fTMAdf5vMmpIcgVsaqB9TXcH6SrTVRs88PzEhdcEA
SZ5vu7iU+SubCFvXJMarGoquw00nkokDAx8pklTxHgcMIRikvZ66G+p4qgKdikZ2
ZGsNzP5AjA4vgMSxhB/o1Nhtg0NJDIFBk16yp7yKCCbOYvJVAeWPX4Z/ztc3a4vV
SDdTPbZXk9YhrgN47CbDbYQ7yNf/JozfHoy7Gay3Kq9hsSIaoz9T633QVIoEVJAc
9yBvemVkc9XoD1/v3DtRe2ZVicfCQDtrwaCjU4MwVLdgdaueaJ+JB5BQe2d5AgMB
AAEwDQYJKoZIhvcNAQELBQADggEBAE1HptspeipMByI7sBS4yrBQF7JZptOSbYpg
0ZawPqn8s+cIp4/Ki5A7sa80BXki/1dk/E7rcOdrFWgDrQofkN7SGXqYmFIYj+T4
nXljEDIRzxeMbRt7AiIIJdlQXJbBb9CuffV+dtF1ZJua5ComYvxixY/CKeuUPBUC
fCgCe87A/jkiEW1Wwx8sd6Ae42v1vjOJqN9aXhVrONb6sDZjMlA6zQkYhblK51RF
tExHbhw9VnrB2GiQBJe4yjUGJMPx0Bvv5VTGOogGG3D0DNuBXOaYrls45AY3blQS
05UZrt/oQVzCEFtwukUej5yedKEKCM+yxWfPpG7LC0tokRJ3YeI=
-----END CERTIFICATE-----
)";

// Forwards a local port to the test server and can lose things on purpose.
class Relay : public QObject {
public:
    Relay(const QString &host, int port) : m_host(host), m_port(port)
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *client = m_server.nextPendingConnection())
                attach(client);
        });
        listen();
    }

    int port() const { return m_listenPort; }
    void listen() { m_server.listen(QHostAddress::LocalHost, quint16(m_listenPort)), m_listenPort = m_server.serverPort(); }
    // Refuses new connections and cuts the existing ones.
    void goDown()
    {
        m_server.close();
        for (QTcpSocket *client : findChildren<QTcpSocket *>())
            client->abort();
    }
    // The next reply of the server is thrown away and the client is cut off instead.
    void loseNextReply() { m_loseNextReply = true; }

private:
    void attach(QTcpSocket *client)
    {
        client->setParent(this);
        auto *upstream = new QTcpSocket(client);
        upstream->connectToHost(m_host, quint16(m_port));
        connect(client, &QTcpSocket::readyRead, upstream, [client, upstream] { upstream->write(client->readAll()); });
        connect(upstream, &QTcpSocket::readyRead, client, [this, client, upstream] {
            if (m_loseNextReply) {
                m_loseNextReply = false;
                upstream->readAll();
                client->abort();
                return;
            }
            client->write(upstream->readAll());
        });
        connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        connect(upstream, &QTcpSocket::disconnected, client, [client] { client->disconnectFromHost(); });
    }

    QTcpServer m_server;
    QString m_host;
    int m_port;
    int m_listenPort = 0;
    bool m_loseNextReply = false;
};

class TestDb : public QObject {
    Q_OBJECT
private:
    ConnectionConfig m_config;

    template <typename F>
    void waitFor(F &&done)
    {
        QTRY_VERIFY_WITH_TIMEOUT(done(), 15000);
    }

    QString openError(DbSession &session)
    {
        QString error = "pending";
        session.open(this, [&](const QString &e) { error = e; });
        waitFor([&] { return error != "pending"; });
        return error;
    }

    QString openError(const ConnectionConfig &config, QString *tlsVersion = nullptr)
    {
        DbSession session(config);
        const QString error = openError(session);
        if (tlsVersion)
            *tlsVersion = session.serverInfo().tlsVersion;
        return error;
    }

    static constexpr const char *kNotSent = "サーバーとの接続が切れていたため、この文は実行されていません。";
    static constexpr const char *kUnknown =
        "実行中にサーバーとの接続が切れました。この文が実行されたかどうかは分かりません。";
    static constexpr const char *kRolledBack =
        "サーバーとの接続が切れたため、トランザクションはロールバックされました。変更は適用されていません。";

    QueryResult run(DbSession &session, const QString &sql)
    {
        QueryResult result;
        bool done = false;
        session.exec(sql, this, [&](const QueryResult &r) { result = r; done = true; });
        waitFor([&] { return done; });
        return result;
    }

    QList<QueryResult> runBatch(DbSession &session, const QStringList &statements, bool transaction)
    {
        QList<QueryResult> results;
        bool done = false;
        session.execBatch(statements, transaction, this, [&](const QList<QueryResult> &r) { results = r; done = true; });
        waitFor([&] { return done; });
        return results;
    }

    // Runs the work as a task and returns its error; `started` is called once it is queued.
    QString runTask(DbSession &session, DbSession::TaskWork work, const std::function<void(DbTask *)> &started = {})
    {
        QString error = "pending";
        DbTask *task = session.runTask(std::move(work));
        connect(task, &DbTask::finished, this, [&](const QString &e) { error = e; });
        if (started)
            started(task);
        (void)QTest::qWaitFor([&] { return error != "pending"; }, 120000);
        return error;
    }

    static QByteArray fileBytes(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<cannot open>");
    }

    QString dumpTo(DbSession &session, const QString &database, const QStringList &objects, const QString &path)
    {
        const DataTransfer::DumpRequest request{ConnectTarget::direct(m_config), database, objects, "test server", path};
        return runTask(session, [=](DbClient &, DbTask &task) { return DataTransfer::exportSqlDump(task, request); });
    }

    QString importInto(DbSession &session, const QString &database, const QString &path, qint64 *statements = nullptr)
    {
        auto summary = std::make_shared<DataTransfer::ImportSummary>();
        const DataTransfer::ImportRequest request{ConnectTarget::direct(m_config), database, path};
        const QString error =
            runTask(session, [=](DbClient &, DbTask &task) { return DataTransfer::importSql(task, request, summary.get()); });
        if (statements)
            *statements = summary->statements;
        return error;
    }

    // Every row of the table with each value in a form that shows any difference.
    QStringList fingerprint(DbSession &session, const QString &database)
    {
        const QueryResult r = run(session,
                                  QStringLiteral("SELECT id, HEX(txt), HEX(bin), HEX(bits), CAST(js AS CHAR), dec_v, d, dt, ts, f, "
                                                 "gen_v, gen_s, parent_id FROM `%1`.nasty ORDER BY id")
                                      .arg(database));
        QStringList rows;
        if (!r.ok())
            rows << "ERROR: " + r.error;
        for (const Row &row : r.rows) {
            QStringList cells;
            for (const QVariant &cell : row)
                cells << (cell.isValid() ? cell.toString() : QStringLiteral("NULL"));
            rows << cells.join('|');
        }
        return rows;
    }

    void verifyDumpedObjects(DbSession &session, const QString &database)
    {
        QCOMPARE(scalar(session, QStringLiteral("SELECT COUNT(*) FROM `%1`.nasty").arg(database)), QString("4"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT GROUP_CONCAT(id ORDER BY id) FROM `%1`.zz_parent").arg(database)), QString("1,2"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT GROUP_CONCAT(id ORDER BY id) FROM `%1`.v_a").arg(database)), QString("0,1,2,3"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT GROUP_CONCAT(TABLE_NAME ORDER BY TABLE_NAME) FROM information_schema.VIEWS "
                                                "WHERE TABLE_SCHEMA = '%1'")
                                     .arg(database)),
                 QString("v_a,v_b"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT GROUP_CONCAT(TRIGGER_NAME) FROM information_schema.TRIGGERS "
                                                "WHERE TRIGGER_SCHEMA = '%1'")
                                     .arg(database)),
                 QString("nasty_touch"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT GROUP_CONCAT(CONCAT(ROUTINE_TYPE, ' ', ROUTINE_NAME) ORDER BY ROUTINE_NAME) "
                                                "FROM information_schema.ROUTINES WHERE ROUTINE_SCHEMA = '%1'")
                                     .arg(database)),
                 QString("FUNCTION f_twice,PROCEDURE p_count"));
        QCOMPARE(scalar(session, QStringLiteral("SELECT `%1`.f_twice(21)").arg(database)), QString("42"));
        QCOMPARE(scalar(session, QStringLiteral("CALL `%1`.p_count()").arg(database)), QString("4"));
        // The trigger works in its new home: it stamps dt on update.
        QVERIFY(run(session, QStringLiteral("UPDATE `%1`.nasty SET f = 2 WHERE id = 3").arg(database)).ok());
        QCOMPARE(scalar(session, QStringLiteral("SELECT dt FROM `%1`.nasty WHERE id = 3").arg(database)), QString("2001-02-03 04:05:06"));
    }

    QString scalar(DbSession &session, const QString &sql)
    {
        const QueryResult r = run(session, sql);
        return r.ok() && !r.rows.isEmpty() ? r.rows[0][0].toString() : QStringLiteral("ERROR: ") + r.error;
    }

    // Kills the session's connection from `side` and waits until the server has let go of it.
    void kill(DbSession &side, quint64 connectionId)
    {
        const QueryResult r = run(side, QStringLiteral("KILL %1").arg(connectionId));
        QVERIFY2(r.ok(), qPrintable(r.error));
        QTRY_COMPARE(scalar(side, QStringLiteral("SELECT COUNT(*) FROM information_schema.PROCESSLIST WHERE ID = %1")
                                      .arg(connectionId)),
                     QString("0"));
    }

    void resetTable(DbSession &side)
    {
        for (const QueryResult &r : runBatch(side,
                                             {"CREATE DATABASE IF NOT EXISTS mage_test;", "DROP TABLE IF EXISTS mage_test.r;",
                                              "CREATE TABLE mage_test.r (id INT AUTO_INCREMENT PRIMARY KEY, v INT);"},
                                             false))
            QVERIFY2(r.ok(), qPrintable(r.error));
    }

    bool serverIsLocal() const
    {
        return m_config.host == QLatin1String("127.0.0.1") || m_config.host == QLatin1String("localhost");
    }

    ConnectionConfig withSsl(SslMode mode, const QString &host = {}, const QString &ca = {}) const
    {
        ConnectionConfig c = m_config;
        c.ssl.mode = mode;
        c.ssl.caPath = ca;
        if (!host.isEmpty())
            c.host = host;
        return c;
    }

private slots:
    void initTestCase()
    {
        const QStringList parts = qEnvironmentVariable("MAGE_TEST_MYSQL").split(':');
        if (parts.size() < 4)
            QSKIP("MAGE_TEST_MYSQL is not set");
        m_config.id = "test";
        m_config.name = "test";
        m_config.host = parts[0];
        m_config.port = parts[1].toInt();
        m_config.user = parts[2];
        m_config.password = parts.mid(3).join(':');
    }

    void openQueryAndCommit()
    {
        DbSession session(m_config);
        QString openError = "pending";
        session.open(this, [&](const QString &e) { openError = e; });
        waitFor([&] { return openError != "pending"; });
        QVERIFY2(openError.isEmpty(), qPrintable(openError));
        QVERIFY(session.serverInfo().version.startsWith("MySQL ") || session.serverInfo().version.startsWith("MariaDB "));

        QList<QueryResult> setup;
        session.execBatch({"CREATE DATABASE IF NOT EXISTS mage_test;",
                           "DROP TABLE IF EXISTS mage_test.t;",
                           "CREATE TABLE mage_test.t (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(20), b VARBINARY(4));",
                           "INSERT INTO mage_test.t (name, b) VALUES ('日本語', X'00ff'), (NULL, NULL);"},
                          false, this, [&](const QList<QueryResult> &r) { setup = r; });
        waitFor([&] { return !setup.isEmpty(); });
        for (const auto &r : setup)
            QVERIFY2(r.ok(), qPrintable(r.error));

        QueryResult select;
        session.exec("SELECT id, name, b FROM mage_test.t ORDER BY id", this, [&](const QueryResult &r) { select = r; });
        waitFor([&] { return select.hasResultSet || !select.ok(); });
        QVERIFY2(select.ok(), qPrintable(select.error));
        QCOMPARE(select.columnNames(), QStringList({"id", "name", "b"}));
        QVERIFY(select.columns[0].primaryKey);
        QVERIFY(select.columns[0].numeric);
        QVERIFY(select.columns[2].binary);
        QCOMPARE(select.rows.size(), 2);
        QCOMPARE(select.rows[0][1].toString(), QString("日本語"));
        QCOMPARE(select.rows[0][2].toByteArray(), QByteArray("\x00\xff", 2));
        QVERIFY(!select.rows[1][1].isValid());

        QList<QueryResult> failing;
        session.execBatch({"UPDATE mage_test.t SET name = 'x' WHERE id = 1;", "INSERT INTO nope VALUES (1);"}, true, this,
                          [&](const QList<QueryResult> &r) { failing = r; });
        waitFor([&] { return !failing.isEmpty(); });
        QCOMPARE(failing.last().sql, QString("ROLLBACK;"));

        QueryResult after;
        session.exec("SELECT name FROM mage_test.t WHERE id = 1", this, [&](const QueryResult &r) { after = r; });
        waitFor([&] { return after.hasResultSet; });
        QCOMPARE(after.rows[0][0].toString(), QString("日本語"));
    }

    void useStatementUpdatesDatabase()
    {
        DbSession session(m_config);
        QString openError = "pending";
        session.open(this, [&](const QString &e) { openError = e; });
        waitFor([&] { return openError != "pending"; });
        QVERIFY(openError.isEmpty());

        QSignalSpy changed(&session, &DbSession::databaseChanged);
        bool done = false;
        session.exec("  use `mysql` ", this, [&](const QueryResult &) { done = true; });
        waitFor([&] { return done; });
        QCOMPARE(session.database(), QString("mysql"));
        QCOMPARE(changed.count(), 1);

        QList<QueryResult> batch;
        session.execBatch({"SELECT 1;", "USE information_schema;"}, false, this,
                          [&](const QList<QueryResult> &r) { batch = r; });
        waitFor([&] { return !batch.isEmpty(); });
        QCOMPARE(session.database(), QString("information_schema"));
        QCOMPARE(changed.count(), 2);
    }

    void cancelRunningQuery()
    {
        DbSession session(m_config);
        QString openError = "pending";
        session.open(this, [&](const QString &e) { openError = e; });
        waitFor([&] { return openError != "pending"; });
        QVERIFY(openError.isEmpty());

        QueryResult sleep;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        session.exec("SELECT SLEEP(20)", this, [&](const QueryResult &r) { sleep = r; done = true; });
        QTest::qWait(500);
        QVERIFY(session.isBusy());
        session.cancel();
        waitFor([&] { return done; });
        QVERIFY(timer.elapsed() < 10000);
        QVERIFY(!session.isBusy());
    }

    void badPasswordReportsError()
    {
        ConnectionConfig c = m_config;
        c.password = "definitely-wrong";
        DbSession session(c);
        QString openError = "pending";
        session.open(this, [&](const QString &e) { openError = e; });
        waitFor([&] { return openError != "pending"; });
        QVERIFY(openError.contains("Access denied"));
        QCOMPARE(session.state(), DbSession::State::Closed);
    }

    // Every ALTER TABLE the structure editor generates is run against the server, and the
    // structure read back must be the staged one: SQL that only looks right fails here.
    void structureEditsRoundTrip()
    {
        DbSession session(m_config);
        QString openError = "pending";
        session.open(this, [&](const QString &e) { openError = e; });
        waitFor([&] { return openError != "pending"; });
        QVERIFY2(openError.isEmpty(), qPrintable(openError));

        const auto run = [&](const QString &sql) {
            QueryResult out;
            bool done = false;
            session.exec(sql, this, [&](const QueryResult &r) {
                out = r;
                done = true;
            });
            if (!QTest::qWaitFor([&] { return done; }, 15000))
                out.error = "timeout";
            return out;
        };
        const auto readStructure = [&] {
            TableStructure s;
            const QueryResult ddl = run("SHOW CREATE TABLE mage_test.s1");
            if (ddl.ok() && TableStructureSql::parseCreateTable(ddl.rows.value(0).value(1).toString(), &s))
                TableStructureSql::applyColumnCharsets(&s, run(TableStructureSql::columnCharsetsQuery("mage_test", "s1")).rows);
            return s;
        };
        const auto describe = [](const TableStructure &s) {
            QStringList lines;
            for (const ColumnDef &c : s.columns)
                lines << TableStructureSql::columnDefinition(c);
            QList<IndexDef> indexes = s.indexes;
            std::sort(indexes.begin(), indexes.end(), [](const IndexDef &a, const IndexDef &b) { return a.name < b.name; });
            for (const IndexDef &i : indexes)
                lines << TableStructureSql::indexDefinition(i);
            return lines.join('\n');
        };

        QVERIFY(run("CREATE DATABASE IF NOT EXISTS mage_test").ok());
        QVERIFY(run("DROP TABLE IF EXISTS mage_test.s1").ok());
        const QueryResult created = run(
            "CREATE TABLE mage_test.s1 ("
            " id INT UNSIGNED NOT NULL AUTO_INCREMENT,"
            " name VARCHAR(50) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL DEFAULT 'it''s',"
            " email VARCHAR(100) DEFAULT NULL,"
            " n INT DEFAULT 5 INVISIBLE,"
            " g INT GENERATED ALWAYS AS (n * 2) VIRTUAL COMMENT 'gen',"
            " e VARCHAR(40) DEFAULT (concat('a','b')),"
            " created DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),"
            " pt POINT NOT NULL SRID 4326,"
            " note TEXT,"
            " PRIMARY KEY (id), UNIQUE KEY uq_email (email(20) DESC, name),"
            " KEY idx_name (name) COMMENT 'ic' INVISIBLE, FULLTEXT KEY ft (note))");
        QVERIFY2(created.ok(), qPrintable(created.error));

        StructureEditModel model;
        const auto row = [&](const QString &name) {
            for (int i = 0; i < model.staged().columns.size(); ++i)
                if (model.staged().columns.at(i).def.name == name)
                    return i;
            return -1;
        };
        const auto edit = [&](const QString &name, const std::function<void(ColumnDef &)> &change) {
            ColumnDef def = model.staged().columns.at(row(name)).def;
            change(def);
            model.setColumn(row(name), def);
        };
        const auto indexRow = [&](const QString &name) {
            for (int i = 0; i < model.staged().indexes.size(); ++i)
                if (model.staged().indexes.at(i).def.name == name)
                    return i;
            return -1;
        };

        struct Step {
            const char *name;
            std::function<void()> stage;
        };
        const QList<Step> steps = {
            {"rewrite every column without losing attributes", [&] {
                 for (const QString &name : model.columnNames())
                     edit(name, [](ColumnDef &c) { c.comment = "c"; });
             }},
            {"rename a column that indexes use", [&] { edit("email", [](ColumnDef &c) { c.name = "mail"; }); }},
            {"rename and retype", [&] {
                 edit("note", [](ColumnDef &c) {
                     c.name = "memo";
                     c.type = "mediumtext";
                 });
             }},
            {"null and default kinds", [&] {
                 edit("mail", [](ColumnDef &c) {
                     c.nullable = false;
                     c.defaultValue = ColumnDefault::fromUserText("x");
                 });
                 edit("name", [](ColumnDef &c) { c.defaultValue = ColumnDefault::fromUserText(""); });
                 edit("n", [](ColumnDef &c) { c.defaultValue = ColumnDefault::fromUserText("NULL"); });
                 edit("e", [](ColumnDef &c) { c.defaultValue = ColumnDefault::fromUserText("''"); });
                 edit("memo", [](ColumnDef &c) { c.nullable = false; });
                 edit("created", [](ColumnDef &c) {
                     c.defaultValue = ColumnDefault::fromUserText("CURRENT_TIMESTAMP(3)");
                     c.setExtraText("");
                 });
             }},
            {"expression default and on update", [&] {
                 edit("e", [](ColumnDef &c) { c.defaultValue = ColumnDefault::fromUserText("(uuid())"); });
                 edit("created", [](ColumnDef &c) { c.setExtraText("on update CURRENT_TIMESTAMP(3)"); });
             }},
            {"add first, after and last", [&] {
                 const int first = model.addColumn();
                 edit("new_column", [](ColumnDef &c) {
                     c.name = "a_first";
                     c.type = "bigint";
                 });
                 for (int at = first; at > 0;)
                     at = model.moveColumn(at, -1);
                 model.addColumn(row("name"));
                 edit("new_column", [](ColumnDef &c) {
                     c.name = "a_after";
                     c.type = "decimal(10,2) unsigned";
                     c.nullable = false;
                     c.defaultValue = ColumnDefault::fromUserText("1.50");
                 });
                 model.addColumn();
                 edit("new_column", [](ColumnDef &c) { c.name = "a_last"; });
             }},
            {"reorder", [&] {
                 model.moveColumn(row("id"), 3);
                 model.moveColumn(row("memo"), -4);
                 model.moveColumn(row("a_first"), 1);
             }},
            {"change, add and rename indexes", [&] {
                 IndexDef byName = model.staged().indexes.at(indexRow("idx_name")).def;
                 byName.columns << IndexColumn{"mail", 10, false, {}};
                 model.setIndex(indexRow("idx_name"), byName);
                 IndexDef unique;
                 unique.name = "uq_after";
                 unique.kind = IndexDef::Kind::Unique;
                 unique.columns = {IndexColumn{"a_after", 0, false, {}}, IndexColumn{"a_first", 0, true, {}}};
                 model.addIndex(unique);
                 IndexDef fulltext = model.staged().indexes.at(indexRow("ft")).def;
                 fulltext.name = "ft_memo";
                 model.setIndex(indexRow("ft"), fulltext);
             }},
            {"change the primary key", [&] {
                 IndexDef primary = model.staged().indexes.at(indexRow("PRIMARY")).def;
                 primary.columns << IndexColumn{"mail", 0, false, {}};
                 model.setIndex(indexRow("PRIMARY"), primary);
             }},
            {"drop an indexed column and an index", [&] {
                 model.setColumnsDropped({row("name")}, true);
                 model.setIndexesDropped({indexRow("ft_memo")}, true);
             }},
            {"names and comments that need escaping", [&] {
                 model.addColumn();
                 edit("new_column", [](ColumnDef &c) {
                     c.name = "we`ird \"col\"";
                     c.type = "enum('A','it''s')";
                     c.defaultValue = ColumnDefault::fromUserText("it's");
                     c.comment = "it's a \\ \"q\"\nline";
                 });
                 IndexDef odd;
                 odd.name = "idx`odd";
                 odd.columns = {IndexColumn{"we`ird \"col\"", 0, false, {}}};
                 model.addIndex(odd);
             }},
        };

        for (const Step &step : steps) {
            model.setStructure({"mage_test", "s1"}, readStructure());
            QVERIFY2(!model.original().columns.isEmpty(), step.name);
            step.stage();
            const QString sql = model.alterSql();
            QVERIFY2(!sql.isEmpty(), step.name);
            const QueryResult altered = run(sql);
            QVERIFY2(altered.ok(), qPrintable(QString("%1: %2\n%3").arg(step.name, altered.error, sql)));

            TableStructure expected = model.staged().result();
            const TableStructure actual = readStructure();
            // A column that states no character set gets the table's; that is the server's choice.
            for (int i = 0; i < expected.columns.size() && i < actual.columns.size(); ++i) {
                if (expected.columns[i].charset.isEmpty())
                    expected.columns[i].charset = actual.columns[i].charset;
                if (expected.columns[i].collation.isEmpty())
                    expected.columns[i].collation = actual.columns[i].collation;
            }
            if (describe(actual) != describe(expected))
                qWarning().noquote() << step.name << "ran\n" << sql;
            QCOMPARE(describe(actual), describe(expected));
            QCOMPARE(actual.columns, expected.columns);

            // What was just applied is the table now: nothing is left to do.
            model.setStructure({"mage_test", "s1"}, actual);
            QCOMPARE(model.alterSql(), QString());
        }
        QVERIFY(run("DROP TABLE mage_test.s1").ok());
    }

    void backslashEscapesSurviveAServerWithNoBackslashEscapes()
    {
        DbSession admin(m_config);
        QCOMPARE(openError(admin), QString());
        const QString saved = scalar(admin, "SELECT @@GLOBAL.sql_mode");
        QVERIFY(run(admin, "SET GLOBAL sql_mode = CONCAT_WS(',', NULLIF(@@GLOBAL.sql_mode, ''), 'NO_BACKSLASH_ESCAPES')").ok());
        const auto restore = qScopeGuard([&] { run(admin, "SET GLOBAL sql_mode = " + SqlText::literal(saved)); });
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        QVERIFY(!scalar(session, "SELECT @@SESSION.sql_mode").contains("NO_BACKSLASH_ESCAPES"));
        const QString value = QStringLiteral("a\\' OR '1'='1");
        QCOMPARE(scalar(session, "SELECT " + SqlText::literal(value)), value);
    }

    void killedIdleConnectionIsReplacedAndTheStatementRuns()
    {
        DbSession side(m_config), session(m_config);
        QCOMPARE(openError(side), QString());
        resetTable(side);
        QCOMPARE(openError(session), QString());
        QVERIFY(run(session, "USE mage_test").ok());
        QVERIFY(run(session, "SET @v = 7").ok());
        QCOMPARE(scalar(session, "SELECT @v"), QString("7"));
        const quint64 oldId = session.connectionId();
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        kill(side, oldId);
        const QueryResult insert = run(session, "INSERT INTO r (v) VALUES (1)");
        QVERIFY2(insert.ok(), qPrintable(insert.error));
        QCOMPARE(reconnected.count(), 1);
        QCOMPARE(session.state(), DbSession::State::Open);
        QVERIFY(session.connectionId() != oldId);
        QCOMPARE(session.database(), QString("mage_test"));
        QCOMPARE(scalar(session, "SELECT DATABASE()"), QString("mage_test"));
        QCOMPARE(scalar(session, "SELECT COUNT(*) FROM r"), QString("1"));
        // The user variable lived in the old connection.
        const QueryResult variable = run(session, "SELECT @v");
        QVERIFY(variable.ok());
        QVERIFY(!variable.rows[0][0].isValid());
        QCOMPARE(reconnected.count(), 1);
    }

    void killedWhileRunningIsNotRepeated()
    {
        DbSession side(m_config), session(m_config);
        QCOMPARE(openError(side), QString());
        QCOMPARE(openError(session), QString());
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        QueryResult result;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        session.exec("SELECT SLEEP(20)", this, [&](const QueryResult &r) { result = r; done = true; });
        QTest::qWait(400);
        QVERIFY(run(side, QStringLiteral("KILL %1").arg(session.connectionId())).ok());
        waitFor([&] { return done; });
        QVERIFY(timer.elapsed() < 10000);
        QCOMPARE(result.error, QString(kUnknown));
        QCOMPARE(result.errorCode, 2013u);
        QCOMPARE(reconnected.count(), 1);
        QCOMPARE(scalar(session, "SELECT 1"), QString("1"));
    }

    // Why a statement whose reply is lost must not be repeated: the server ran it.
    void lostReplyMeansTheStatementMayHaveRun()
    {
        DbSession side(m_config);
        QCOMPARE(openError(side), QString());
        resetTable(side);

        Relay relay(m_config.host, m_config.port);
        ConnectionConfig config = m_config;
        config.host = "127.0.0.1";
        config.port = relay.port();
        DbSession session(config);
        QCOMPARE(openError(session), QString());
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        relay.loseNextReply();
        const QueryResult insert = run(session, "INSERT INTO mage_test.r (v) VALUES (1)");
        QCOMPARE(insert.error, QString(kUnknown));
        QCOMPARE(insert.errorCode, 2013u);
        QCOMPARE(scalar(side, "SELECT COUNT(*) FROM mage_test.r"), QString("1"));
        QCOMPARE(reconnected.count(), 1);
        QCOMPARE(scalar(session, "SELECT COUNT(*) FROM mage_test.r"), QString("1"));
    }

    void transactionBatchThatLosesItsConnectionIsRolledBack()
    {
        DbSession side(m_config), session(m_config);
        QCOMPARE(openError(side), QString());
        resetTable(side);
        QCOMPARE(openError(session), QString());
        QVERIFY(run(session, "USE mage_test").ok());
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        QList<QueryResult> results;
        session.execBatch({"INSERT INTO r (v) VALUES (1);", "DO SLEEP(20);", "INSERT INTO r (v) VALUES (2);"}, true, this,
                          [&](const QList<QueryResult> &r) { results = r; });
        QTest::qWait(400);
        QVERIFY(run(side, QStringLiteral("KILL %1").arg(session.connectionId())).ok());
        waitFor([&] { return !results.isEmpty(); });

        QCOMPARE(results.size(), 3);
        QCOMPARE(results[0].sql, QString("START TRANSACTION;"));
        QVERIFY(results[1].ok());
        QCOMPARE(results[2].sql, QString("DO SLEEP(20);"));
        QCOMPARE(results[2].error, QString(kRolledBack));
        QCOMPARE(reconnected.count(), 1);
        QCOMPARE(session.state(), DbSession::State::Open);
        QCOMPARE(scalar(session, "SELECT COUNT(*) FROM r"), QString("0"));
        QCOMPARE(scalar(session, "SELECT DATABASE()"), QString("mage_test"));

        // Killed while idle: nothing of the batch was sent, so all of it runs on the new connection.
        kill(side, session.connectionId());
        const QList<QueryResult> again = runBatch(session, {"INSERT INTO r (v) VALUES (3);"}, true);
        QCOMPARE(again.size(), 3);
        QCOMPARE(again.last().sql, QString("COMMIT;"));
        QVERIFY2(again.last().ok(), qPrintable(again.last().error));
        QCOMPARE(scalar(session, "SELECT GROUP_CONCAT(v) FROM r"), QString("3"));
    }

    void plainBatchStopsAtTheStatementThatLostTheConnection()
    {
        DbSession side(m_config), session(m_config);
        QCOMPARE(openError(side), QString());
        resetTable(side);
        QCOMPARE(openError(session), QString());

        QList<QueryResult> results;
        session.execBatch({"INSERT INTO mage_test.r (v) VALUES (1);", "DO SLEEP(20);", "INSERT INTO mage_test.r (v) VALUES (2);"},
                          false, this, [&](const QList<QueryResult> &r) { results = r; });
        QTest::qWait(400);
        QVERIFY(run(side, QStringLiteral("KILL %1").arg(session.connectionId())).ok());
        waitFor([&] { return !results.isEmpty(); });
        QCOMPARE(results.size(), 2);
        QCOMPARE(results[1].error, QString("実行中にサーバーとの接続が切れました。この文が実行されたかどうかは分かりません。"
                                           "これ以降の文は実行されていません。"));
        QCOMPARE(scalar(session, "SELECT GROUP_CONCAT(v) FROM mage_test.r"), QString("1"));
    }

    void reconnectWithoutTheDroppedDatabase()
    {
        DbSession side(m_config), session(m_config);
        QCOMPARE(openError(side), QString());
        QVERIFY(run(side, "CREATE DATABASE IF NOT EXISTS mage_gone").ok());
        QCOMPARE(openError(session), QString());
        QVERIFY(run(session, "USE mage_gone").ok());
        QCOMPARE(session.database(), QString("mage_gone"));

        QVERIFY(run(side, "DROP DATABASE mage_gone").ok());
        kill(side, session.connectionId());
        const QueryResult r = run(session, "SELECT DATABASE()");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QVERIFY(!r.rows[0][0].isValid());
        QCOMPARE(session.database(), QString());
    }

    void unreachableServerLeavesTheSessionDisconnectedUntilItIsBack()
    {
        Relay relay(m_config.host, m_config.port);
        ConnectionConfig config = m_config;
        config.host = "127.0.0.1";
        config.port = relay.port();
        DbSession session(config);
        QCOMPARE(openError(session), QString());
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        relay.goDown();
        const QueryResult down = run(session, "SELECT 1");
        QVERIFY2(down.error.startsWith(QString(kNotSent) + "\n再接続できませんでした: "), qPrintable(down.error));
        QCOMPARE(session.state(), DbSession::State::Disconnected);
        QCOMPARE(reconnected.count(), 0);

        relay.listen();
        QCOMPARE(scalar(session, "SELECT 1"), QString("1"));
        QCOMPARE(session.state(), DbSession::State::Open);
        QCOMPARE(reconnected.count(), 1);
    }

    void closedSessionDoesNotReconnect()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        session.close();
        const QueryResult r = run(session, "SELECT 1");
        QCOMPARE(r.error, QString(kNotSent) + "\n再接続できませんでした: 接続は閉じられています。");
        QCOMPARE(session.state(), DbSession::State::Closed);
    }

    void rowLimitKeepsTheFirstRowsAndTheConnection()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        QStringList setup{"CREATE DATABASE IF NOT EXISTS mage_test;", "DROP TABLE IF EXISTS mage_test.n;",
                          "CREATE TABLE mage_test.n (id INT PRIMARY KEY);"};
        QStringList values;
        for (int i = 1; i <= 25; ++i)
            values << QStringLiteral("(%1)").arg(i);
        setup << "INSERT INTO mage_test.n VALUES " + values.join(',') + ";";
        for (const QueryResult &r : runBatch(session, setup, false))
            QVERIFY2(r.ok(), qPrintable(r.error));

        auto limited = [&](const QString &sql, int limit) {
            QList<QueryResult> results;
            bool done = false;
            session.execBatch({sql}, false, this, [&](const QList<QueryResult> &r) { results = r; done = true; }, limit);
            waitFor([&] { return done; });
            return results.value(0);
        };

        const QueryResult cut = limited("SELECT id FROM mage_test.n ORDER BY id", 10);
        QVERIFY2(cut.ok(), qPrintable(cut.error));
        QVERIFY(cut.truncated);
        QCOMPARE(cut.rows.size(), 10);
        QCOMPARE(cut.rows.first()[0].toString(), QString("1"));
        QCOMPARE(cut.rows.last()[0].toString(), QString("10"));
        QCOMPARE(scalar(session, "SELECT COUNT(*) FROM mage_test.n"), QString("25"));

        const QueryResult exact = limited("SELECT id FROM mage_test.n ORDER BY id", 25);
        QVERIFY(!exact.truncated);
        QCOMPARE(exact.rows.size(), 25);
        QVERIFY(!limited("SELECT id FROM mage_test.n", 26).truncated);
        QCOMPARE(run(session, "SELECT id FROM mage_test.n").rows.size(), 25);

        // 390,625 rows: too many to read out, so the statement is killed from a second
        // connection. The kill must never reach the statement that follows.
        for (int i = 0; i < 20; ++i) {
            QElapsedTimer timer;
            timer.start();
            const QueryResult big =
                limited("SELECT a.id FROM mage_test.n a, mage_test.n b, mage_test.n c, mage_test.n d", 10);
            QVERIFY2(big.ok(), qPrintable(big.error));
            QVERIFY(big.truncated);
            QCOMPARE(big.rows.size(), 10);
            QCOMPARE(scalar(session, QStringLiteral("SELECT %1").arg(i)), QString::number(i));
            QVERIFY(timer.elapsed() < 2000);
        }
    }

    void exportWritesRowsAsTheyArrive()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        for (const QueryResult &r :
             runBatch(session,
                      {"CREATE DATABASE IF NOT EXISTS mage_test;", "DROP TABLE IF EXISTS mage_test.e;",
                       "CREATE TABLE mage_test.e (id INT PRIMARY KEY, name VARCHAR(20), b VARBINARY(4));",
                       "INSERT INTO mage_test.e VALUES (1, 'a,\"b\"', X'00ff'), (2, NULL, NULL);",
                       "DROP TABLE IF EXISTS mage_test.empty_e;", "CREATE TABLE mage_test.empty_e (id INT, v TEXT);"},
                      false))
            QVERIFY2(r.ok(), qPrintable(r.error));

        QTemporaryDir dir;
        const QList<DataTransfer::RowExport> csv{{"e", "SELECT * FROM mage_test.e ORDER BY id", dir.filePath("e.csv")},
                                                 {"empty_e", "SELECT * FROM mage_test.empty_e", dir.filePath("empty.csv")}};
        QCOMPARE(runTask(session, [=](DbClient &c, DbTask &t) { return DataTransfer::exportRows(c, t, RowFormat::Csv, csv); }),
                 QString());
        QCOMPARE(fileBytes(dir.filePath("e.csv")), QByteArray("id,name,b\n1,\"a,\"\"b\"\"\",0x00FF\n2,,\n"));
        QCOMPARE(fileBytes(dir.filePath("empty.csv")), QByteArray("id,v\n"));

        const QList<DataTransfer::RowExport> json{{"e", "SELECT * FROM mage_test.e ORDER BY id", dir.filePath("e.json")},
                                                  {"missing", "SELECT * FROM mage_test.no_such_table", dir.filePath("no.json")},
                                                  {"empty_e", "SELECT * FROM mage_test.empty_e", dir.filePath("empty.json")}};
        QCOMPARE(runTask(session, [=](DbClient &c, DbTask &t) { return DataTransfer::exportRows(c, t, RowFormat::Json, json); }),
                 QString("missing: Table 'mage_test.no_such_table' doesn't exist"));
        QCOMPARE(fileBytes(dir.filePath("e.json")),
                 QByteArray("[\n    {\n        \"id\": 1,\n        \"name\": \"a,\\\"b\\\"\",\n        \"b\": \"0x00FF\"\n    },\n"
                            "    {\n        \"id\": 2,\n        \"name\": null,\n        \"b\": null\n    }\n]\n"));
        QVERIFY(!QFile::exists(dir.filePath("no.json")));
        QCOMPARE(fileBytes(dir.filePath("empty.json")), QByteArray("[\n]\n"));
    }

    void cancelledExportLeavesNoFileAndAUsableSession()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        QVERIFY(run(session, "CREATE DATABASE IF NOT EXISTS mage_test").ok());
        // 100 million rows if nobody stops it.
        const QString sql = "WITH d AS (SELECT 0 n UNION ALL SELECT 1 UNION ALL SELECT 2 UNION ALL SELECT 3 UNION ALL SELECT 4 "
                            "UNION ALL SELECT 5 UNION ALL SELECT 6 UNION ALL SELECT 7 UNION ALL SELECT 8 UNION ALL SELECT 9) "
                            "SELECT a.n FROM d a, d b, d c, d e, d f, d g, d h, d i";
        QTemporaryDir dir;
        const QString path = dir.filePath("big.csv");
        qint64 reportedRows = 0;
        bool cancelled = false;
        QElapsedTimer timer;
        timer.start();
        const QString error = runTask(
            session, [=](DbClient &c, DbTask &t) { return DataTransfer::exportRows(c, t, RowFormat::Csv, {{"big", sql, path}}); },
            [&](DbTask *task) {
                connect(task, &DbTask::progress, this, [&, task](qint64 done, qint64, const QString &) {
                    reportedRows = done;
                    task->cancel();
                });
                connect(task, &DbTask::finished, this, [&, task] { cancelled = task->isCancelled(); });
            });
        QCOMPARE(error, QString());
        QVERIFY(cancelled);
        QVERIFY(reportedRows > 0);
        QVERIFY(timer.elapsed() < 10000);
        QVERIFY(!QFile::exists(path));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList());
        QCOMPARE(scalar(session, "SELECT 5"), QString("5"));
    }

    void sqlDumpRoundTrip()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        const QStringList setup{
            "DROP DATABASE IF EXISTS mage_dump_src;",
            "CREATE DATABASE mage_dump_src CHARACTER SET utf8mb4;",
            "USE mage_dump_src;",
            "SET SESSION sql_mode = 'NO_AUTO_VALUE_ON_ZERO';",
            "SET FOREIGN_KEY_CHECKS = 0;",
            "CREATE TABLE nasty (id INT AUTO_INCREMENT PRIMARY KEY, txt TEXT, bin VARBINARY(16), bits BIT(10), js JSON, "
            "dec_v DECIMAL(20,6), d DATE NOT NULL DEFAULT '0000-00-00', dt DATETIME, ts TIMESTAMP NULL, f DOUBLE, "
            "gen_v INT GENERATED ALWAYS AS (parent_id * 2) VIRTUAL, gen_s VARCHAR(40) GENERATED ALWAYS AS (CONCAT('g', parent_id)) STORED, "
            "parent_id INT, CONSTRAINT nasty_parent FOREIGN KEY (parent_id) REFERENCES zz_parent (id));",
            "CREATE TABLE zz_parent (id INT PRIMARY KEY);",
            "SET FOREIGN_KEY_CHECKS = 1;",
            "INSERT INTO zz_parent VALUES (1), (2);",
            "INSERT INTO nasty (id, txt, bin, bits, js, dec_v, d, dt, ts, f, parent_id) VALUES "
            "(0, CONCAT('it''s \"q\" \\\\ back', CHAR(10), 'line', CHAR(13), CHAR(9), CHAR(0), CHAR(26), '日本語\U0001F600;'), "
            "X'00FF27225C0A1A', b'1000000001', '{\"a\": [1, \"x\\\\\"y\"], \"k\": \"日本\U0001F600\"}', 12345678901234.123456, "
            "'0000-00-00', '2024-02-29 23:59:59', '2024-01-01 00:00:01', 1.5e-10, 1),"
            "(1, NULL, NULL, NULL, NULL, NULL, '2024-01-02', NULL, NULL, NULL, NULL),"
            "(2, '', X'', b'0', '[]', -0.000001, '9999-12-31', '1000-01-01 00:00:00', '2038-01-19 03:14:07', -1e308, 2),"
            "(3, '-- not a comment; /* nor this */ # or this', X'2D2D203B', b'1111111111', 'null', 0, '2024-01-03', NULL, NULL, 0, NULL);",
            "CREATE TRIGGER nasty_touch BEFORE UPDATE ON nasty FOR EACH ROW BEGIN SET NEW.dt = '2001-02-03 04:05:06'; END;",
            "CREATE VIEW v_b AS SELECT id, txt FROM nasty;",
            "CREATE VIEW v_a AS SELECT id FROM v_b;",
            "CREATE FUNCTION f_twice(x INT) RETURNS INT DETERMINISTIC RETURN x * 2;",
            "CREATE PROCEDURE p_count() BEGIN SELECT COUNT(*) FROM nasty; END;",
            "DROP DATABASE IF EXISTS mage_dump_dst;",
            "CREATE DATABASE mage_dump_dst CHARACTER SET utf8mb4;",
        };
        for (const QueryResult &r : runBatch(session, setup, false))
            QVERIFY2(r.ok(), qPrintable(r.sql + ": " + r.error));
        QVERIFY(run(session, "SET SESSION sql_mode = DEFAULT").ok());
        const QStringList source = fingerprint(session, "mage_dump_src");
        QCOMPARE(source.size(), 4);
        QCOMPARE(source[1], QString("1|NULL|NULL|NULL|NULL|NULL|2024-01-02|NULL|NULL|NULL|NULL|NULL|NULL"));
        QCOMPARE(source[2], QString("2|||0|[]|-0.000001|9999-12-31|1000-01-01 00:00:00|2038-01-19 03:14:07|-1e308|4|g2|2"));
        QVERIFY2(source[0].startsWith("0|6974277320227122205C206261636B0A6C696E650D09001AE697A5E69CACE8AA9EF09F98803B|00FF27225C0A1A|201|"),
                 qPrintable(source[0]));
        QVERIFY2(source[0].endsWith("|12345678901234.123456|0000-00-00|2024-02-29 23:59:59|2024-01-01 00:00:01|0.00000000015|2|g1|1"),
                 qPrintable(source[0]));

        QTemporaryDir dir;
        const QString path = dir.filePath("dump.sql");
        QCOMPARE(dumpTo(session, "mage_dump_src", {}, path), QString());
        const QByteArray dump = fileBytes(path);
        QVERIFY(dump.startsWith("-- MAGE SQL dump\n-- Database: mage_dump_src\n-- Server: test server\n"));
        QVERIFY(dump.contains("\nDROP TABLE IF EXISTS `nasty`;\nCREATE TABLE `nasty` (\n"));
        // Generated columns are not in the INSERT.
        QVERIFY(dump.contains("\nINSERT INTO `nasty` (`id`, `txt`, `bin`, `bits`, `js`, `dec_v`, `d`, `dt`, `ts`, `f`, `parent_id`) VALUES\n(0,'it\\'s \"q\" \\\\ back\\nline\\r\t\\0\\Z日本語\U0001F600;',0x00FF27225C0A1A,0x0201,"));
        QVERIFY(dump.contains("\n(1,NULL,NULL,NULL,NULL,NULL,'2024-01-02',NULL,NULL,NULL,NULL),\n(2,'','',0x0000,'[]',-0.000001,'9999-12-31',"));
        QVERIFY(dump.contains("\nDROP TRIGGER IF EXISTS `nasty_touch`;\nDELIMITER ;;\nCREATE "));
        QVERIFY(dump.contains("\nDROP PROCEDURE IF EXISTS `p_count`;\nDELIMITER ;;\nCREATE "));
        QVERIFY(dump.contains("\nCREATE VIEW `v_a` AS SELECT 1 AS `id`;\n"));
        QVERIFY(dump.endsWith("SET TIME_ZONE = @OLD_TIME_ZONE;\n"));
        QVERIFY(dump.indexOf("-- Table `zz_parent`") < dump.indexOf("-- Routines"));
        QVERIFY(dump.indexOf("-- Routines") < dump.indexOf("-- Views"));

        qint64 statements = 0;
        QCOMPARE(importInto(session, "mage_dump_dst", path, &statements), QString());
        QVERIFY(statements > 20);
        QCOMPARE(fingerprint(session, "mage_dump_dst"), source);
        const QueryResult checksums = run(session, "CHECKSUM TABLE mage_dump_src.nasty, mage_dump_dst.nasty, "
                                                   "mage_dump_src.zz_parent, mage_dump_dst.zz_parent");
        QCOMPARE(checksums.rows.size(), 4);
        QCOMPARE(checksums.rows[0][1].toString(), checksums.rows[1][1].toString());
        QCOMPARE(checksums.rows[2][1].toString(), checksums.rows[3][1].toString());
        verifyDumpedObjects(session, "mage_dump_dst");
        // The import ran on a connection of its own: this session kept its settings.
        QCOMPARE(scalar(session, "SELECT @@FOREIGN_KEY_CHECKS"), QString("1"));
        QCOMPARE(scalar(session, "SELECT DATABASE()"), QString("mage_dump_src"));

        // Importing the same file again replaces everything instead of failing.
        QCOMPARE(importInto(session, "mage_dump_dst", path), QString());
        QCOMPARE(scalar(session, "SELECT COUNT(*) FROM mage_dump_dst.nasty"), QString("4"));

        // Chosen objects only: no routines, nothing of the other table.
        const QString partial = dir.filePath("partial.sql");
        QCOMPARE(dumpTo(session, "mage_dump_src", {"zz_parent", "v_b"}, partial), QString());
        const QByteArray partialDump = fileBytes(partial);
        QVERIFY(partialDump.contains("INSERT INTO `zz_parent` (`id`) VALUES\n(1),\n(2);\n"));
        QVERIFY(partialDump.contains("DROP VIEW IF EXISTS `v_b`;"));
        QVERIFY(!partialDump.contains("`nasty` ("));
        QVERIFY(!partialDump.contains("PROCEDURE"));
        QCOMPARE(dumpTo(session, "mage_dump_src", {"no_such"}, dir.filePath("none.sql")), QString("no_such が見つかりません。"));
        QVERIFY(!QFile::exists(dir.filePath("none.sql")));
    }

    void sqlImportStopsAtTheFailingStatement()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        for (const QueryResult &r : runBatch(session, {"DROP DATABASE IF EXISTS mage_imp;", "CREATE DATABASE mage_imp;"}, false))
            QVERIFY2(r.ok(), qPrintable(r.error));
        QTemporaryDir dir;
        const QString path = dir.filePath("bad.sql");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("\xEF\xBB\xBF-- a script with a byte order mark\n"
                   "CREATE TABLE a (id INT);\n"
                   "INSERT INTO a VALUES (1);\n"
                   "\n"
                   "INSERT INTO\n  missing_table VALUES (2);\n"
                   "INSERT INTO a VALUES (3);\n");
        file.close();
        qint64 statements = 0;
        QCOMPARE(importInto(session, "mage_imp", path, &statements),
                 QString("3 番目の文（5 行目）でエラーが発生しました。それより前の 2 文は実行済みです。\n\n"
                         "ERROR 1146: Table 'mage_imp.missing_table' doesn't exist\n\n"
                         "INSERT INTO\n  missing_table VALUES (2)"));
        QCOMPARE(statements, qint64(2));
        QCOMPARE(scalar(session, "SELECT GROUP_CONCAT(id) FROM mage_imp.a"), QString("1"));
        QVERIFY(importInto(session, "mage_imp", dir.filePath("absent.sql")).endsWith("No such file or directory"));
    }

    // tests/data/mysqldump-8.4.sql is the output of the real tool for the database
    // sqlDumpRoundTrip creates:
    //   mysqldump --routines --triggers mage_dump_src
    // Binary columns are raw bytes in it, routines sit between DELIMITER lines and
    // everything is wrapped in /*!NNNNN ... */.
    void importsARealMysqldumpFile()
    {
        const QString path = QFINDTESTDATA("data/mysqldump-8.4.sql");
        QVERIFY2(!path.isEmpty(), "tests/data/mysqldump-8.4.sql not found");
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        for (const QueryResult &r : runBatch(session, {"DROP DATABASE IF EXISTS mage_dump_md;", "CREATE DATABASE mage_dump_md;"}, false))
            QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(importInto(session, "mage_dump_md", path), QString());
        const QStringList rows = fingerprint(session, "mage_dump_md");
        QCOMPARE(rows.size(), 4);
        QVERIFY2(rows[0].startsWith("0|6974277320227122205C206261636B0A6C696E650D09001AE697A5E69CACE8AA9EF09F98803B|00FF27225C0A1A|201|"),
                 qPrintable(rows[0]));
        QCOMPARE(rows[2], QString("2|||0|[]|-0.000001|9999-12-31|1000-01-01 00:00:00|2038-01-19 03:14:07|-1e308|4|g2|2"));
        verifyDumpedObjects(session, "mage_dump_md");
    }

    // MAGE_BENCH_EXPORT=streamed|in-memory with MAGE_BENCH_BIG: exports that table as CSV
    // either through DataTransfer or the way exports worked before it (whole result in
    // memory, then one string). Run under /usr/bin/time -l for the peak memory.
    void benchExport()
    {
        const QString table = qEnvironmentVariable("MAGE_BENCH_BIG");
        const QString mode = qEnvironmentVariable("MAGE_BENCH_EXPORT");
        if (table.isEmpty() || mode.isEmpty())
            return;
        QTemporaryDir dir;
        const QString path = dir.filePath("big.csv");
        const QString sql = "SELECT * FROM " + table;
        QElapsedTimer timer;
        timer.start();
        if (mode == "streamed") {
            DbSession session(m_config);
            QCOMPARE(openError(session), QString());
            QCOMPARE(runTask(session,
                             [=](DbClient &c, DbTask &t) {
                                 return DataTransfer::exportRows(c, t, RowFormat::Csv, {{"big", sql, path}});
                             }),
                     QString());
        } else {
            MySqlClient client;
            QString error;
            QVERIFY2(client.connect(ConnectTarget::direct(m_config), &error), qPrintable(error));
            const QueryResult r = client.query(sql);
            QVERIFY2(r.ok(), qPrintable(r.error));
            const QString content = RowFormatter::format(RowFormat::Csv, r.columnNames(), r.rows);
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(content.toUtf8() + '\n');
        }
        qInfo().noquote() << mode << "export:" << timer.elapsed() << "ms," << QFileInfo(path).size() << "bytes";
    }

    // MAGE_BENCH_BIG=<db.table with about two million rows>: prints how long it takes to
    // stop reading that table after 10,000 rows and to get the connection back.
    void benchStopReadingEarly()
    {
        // Not a skip: a measurement nobody asked for is not a test that did not run.
        const QString table = qEnvironmentVariable("MAGE_BENCH_BIG");
        if (table.isEmpty())
            return;
        MySqlClient client;
        QString error;
        QVERIFY2(client.connect(ConnectTarget::direct(m_config), &error), qPrintable(error));
        QElapsedTimer timer;
        timer.start();
        Fetch limited;
        limited.rowLimit = 10000;
        const QueryResult r = client.query("SELECT * FROM " + table, limited);
        const qint64 stopped = timer.restart();
        const QueryResult next = client.query("SELECT 42");
        const qint64 nextMs = timer.restart();
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.rows.size(), 10000);
        QVERIFY(r.truncated);
        QCOMPARE(next.rows.value(0).value(0).toString(), QString("42"));
        qInfo() << "stop after 10000 rows:" << stopped << "ms, next statement:" << nextMs << "ms";

        qint64 rows = 0;
        Fetch all;
        all.sink = [&](const QueryResult &, const Row &) { return ++rows > 0; };
        timer.restart();
        const QueryResult full = client.query("SELECT * FROM " + table, all);
        qInfo() << "read all" << rows << "rows:" << timer.elapsed() << "ms";
        QVERIFY2(full.ok(), qPrintable(full.error));
    }

    void sslModesAgainstSelfSignedServer_data()
    {
        QTest::addColumn<SslMode>("mode");
        QTest::addColumn<QString>("host");
        QTest::addColumn<bool>("encrypted");
        QTest::addColumn<QString>("error");

        QTest::newRow("disabled") << SslMode::Disabled << "127.0.0.1" << false << "";
        QTest::newRow("preferred") << SslMode::Preferred << "127.0.0.1" << true << "";
        QTest::newRow("required") << SslMode::Required << "127.0.0.1" << true << "";
        QTest::newRow("preferred by name") << SslMode::Preferred << "localhost" << true << "";
        QTest::newRow("required by name") << SslMode::Required << "localhost" << true << "";
        QTest::newRow("verify-ca by name, system trust")
            << SslMode::VerifyCa << "localhost" << false << "TLS/SSL error: self-signed certificate in certificate chain";
        QTest::newRow("verify-identity by name, system trust")
            << SslMode::VerifyIdentity << "localhost" << false
            << "TLS/SSL error: self-signed certificate in certificate chain";
        QTest::newRow("verify-ca on loopback without a CA")
            << SslMode::VerifyCa << "127.0.0.1" << false
            << QString("127.0.0.1 や SSH トンネル経由の接続で VERIFY_CA を使うには CA 証明書の指定が必要です。");
        QTest::newRow("verify-identity on loopback")
            << SslMode::VerifyIdentity << "127.0.0.1" << false
            << QString("VERIFY_IDENTITY は 127.0.0.1 や SSH トンネル経由の接続ではホスト名を照合できません。"
                       "VERIFY_CA と CA 証明書を指定してください。");
    }

    void sslModesAgainstSelfSignedServer()
    {
        QFETCH(SslMode, mode);
        QFETCH(QString, host);
        QFETCH(bool, encrypted);
        QFETCH(QString, error);
        if (!serverIsLocal())
            QSKIP("These cases connect to 127.0.0.1 and localhost, which only reach a server on this machine");
        QString tls;
        QCOMPARE(openError(withSsl(mode, host), &tls), error);
        QCOMPARE(tls.startsWith("TLSv1."), encrypted);
    }

    // MAGE_TEST_MYSQL_CA: the server's ca.pem (docker exec <container> cat /var/lib/mysql/ca.pem).
    void sslVerifiesAgainstTheGivenCa()
    {
        if (!serverIsLocal())
            QSKIP("This case connects to 127.0.0.1, which only reaches a server on this machine");
        const QString ca = qEnvironmentVariable("MAGE_TEST_MYSQL_CA");
        if (ca.isEmpty())
            QSKIP("MAGE_TEST_MYSQL_CA is not set");
        QString tls;
        QCOMPARE(openError(withSsl(SslMode::VerifyCa, "127.0.0.1", ca), &tls), QString());
        QVERIFY2(tls.startsWith("TLSv1."), qPrintable(tls));

        // The auto-generated server certificate is not issued for "localhost".
        QCOMPARE(openError(withSsl(SslMode::VerifyCa, "localhost", ca)), QString("TLS/SSL error: Hostname verification failed"));
        QCOMPARE(openError(withSsl(SslMode::VerifyIdentity, "localhost", ca)),
                 QString("TLS/SSL error: Hostname verification failed"));

        QTemporaryFile otherCa;
        QVERIFY(otherCa.open());
        otherCa.write(kUnrelatedCa);
        otherCa.close();
        const QString error = openError(withSsl(SslMode::VerifyCa, "127.0.0.1", otherCa.fileName()));
        QVERIFY2(error.startsWith("TLS/SSL error:"), qPrintable(error));
    }

    // A server that does not offer TLS: Required must give up before it answers the
    // handshake, Preferred goes on in plaintext.
    void sslRequiredSendsNothingToAServerWithoutTls_data()
    {
        QTest::addColumn<SslMode>("mode");
        QTest::addColumn<bool>("clientAnswered");
        QTest::addColumn<QString>("error");
        QTest::newRow("required") << SslMode::Required << false
                                  << "TLS/SSL error: SSL is required, but the server does not support it";
        QTest::newRow("verify-ca") << SslMode::VerifyCa << false
                                   << "TLS/SSL error: SSL is required, but the server does not support it";
        QTest::newRow("preferred") << SslMode::Preferred << true << "";
    }

    void sslRequiredSendsNothingToAServerWithoutTls()
    {
        QFETCH(SslMode, mode);
        QFETCH(bool, clientAnswered);
        QFETCH(QString, error);

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QByteArray received;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            // Protocol 10 greeting with CLIENT_PROTOCOL_41 | SECURE_CONNECTION | PLUGIN_AUTH and no CLIENT_SSL.
            const QByteArray greeting = QByteArray("\x0a", 1) + QByteArray("8.0.0\0", 6) + QByteArray("\x01\0\0\0", 4)
                                        + QByteArray("abcdefgh\0", 9) + QByteArray("\x09\x82", 2) + QByteArray("\xff", 1)
                                        + QByteArray("\x02\0", 2) + QByteArray("\x08\0", 2) + QByteArray("\x15", 1)
                                        + QByteArray(10, '\0') + QByteArray("ijklmnopqrst\0", 13)
                                        + QByteArray("mysql_native_password\0", 22);
            QByteArray packet;
            packet.append(char(greeting.size())).append(3, '\0').append(greeting);
            socket->write(packet);
            connect(socket, &QTcpSocket::readyRead, socket, [&received, socket] {
                received += socket->readAll();
                socket->disconnectFromHost();
            });
        });

        ConnectionConfig c = withSsl(mode, "localhost");
        c.port = server.serverPort();
        const QString openResult = openError(c);
        if (!error.isEmpty())
            QCOMPARE(openResult, error);
        QCOMPARE(!received.isEmpty(), clientAnswered);
    }
};

QTEST_GUILESS_MAIN(TestDb)
#include "tst_db.moc"
