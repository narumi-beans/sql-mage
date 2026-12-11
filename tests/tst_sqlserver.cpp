// SQL Server end to end: SqlServerClient through DbSession, with the SQL MAGE writes itself.
// MAGE_TEST_SQLSERVER=host:port:user:password[:database] (skipped when unset). The tests work in
// the schemas mage_ms and mage_ms2, which they drop and create.

#include "core/Filter.h"
#include "core/RowFormat.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "core/TableEditModel.h"
#include "db/DataTransfer.h"
#include "db/DbClient.h"
#include "db/DbSession.h"

#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

class TestSqlServer : public QObject {
    Q_OBJECT
private:
    static constexpr DbType kType = DbType::SqlServer;
    ConnectionConfig m_config;
    QTemporaryDir m_dir;

    QString openError(DbSession &session)
    {
        QString error = "pending";
        session.open(this, [&](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&] { return error != "pending"; }, 20000))
            return QStringLiteral("timed out");
        return error;
    }

    QueryResult run(DbSession &session, const QString &sql)
    {
        QueryResult result;
        bool done = false;
        session.exec(sql, this, [&](const QueryResult &r) { result = r; done = true; });
        if (!QTest::qWaitFor([&] { return done; }, 20000))
            result.error = QStringLiteral("timed out");
        return result;
    }

    QList<QueryResult> runBatch(DbSession &session, const QStringList &statements, bool transaction, int rowLimit = 0)
    {
        QList<QueryResult> results;
        bool done = false;
        session.execBatch(statements, transaction, this, [&](const QList<QueryResult> &r) { results = r; done = true; },
                          rowLimit);
        (void)QTest::qWaitFor([&] { return done; }, 20000);
        return results;
    }

    QString runTask(DbSession &session, DbSession::TaskWork work)
    {
        QString error = "pending";
        DbTask *task = session.runTask(std::move(work));
        connect(task, &DbTask::finished, this, [&](const QString &e) { error = e; });
        (void)QTest::qWaitFor([&] { return error != "pending"; }, 30000);
        return error;
    }

    static QStringList column(const QueryResult &r, int c)
    {
        QStringList values;
        for (const Row &row : r.rows)
            values << row.value(c).toString();
        return values;
    }

    static QString cell(const QueryResult &r) { return r.rows.value(0).value(0).toString(); }

    static QStringList teardown()
    {
        return {"DROP VIEW IF EXISTS mage_ms.named;", "DROP FUNCTION IF EXISTS mage_ms.twice;",
                "DROP TABLE IF EXISTS mage_ms.users;", "DROP TABLE IF EXISTS mage_ms.notes;",
                "DROP TABLE IF EXISTS mage_ms.users_copy;", "DROP TABLE IF EXISTS mage_ms.people;",
                "DROP TABLE IF EXISTS mage_ms.new_table;", "DROP VIEW IF EXISTS mage_ms.new_view;",
                "DROP FUNCTION IF EXISTS mage_ms.new_function;", "DROP TABLE IF EXISTS mage_ms2.other;",
                "DROP TABLE IF EXISTS mage_ms2.users;", "DROP SCHEMA IF EXISTS mage_ms;", "DROP SCHEMA IF EXISTS mage_ms2;",
                "DROP SCHEMA IF EXISTS mage_ms3;"};
    }

    // A session with schemas mage_ms and mage_ms2: a keyed table, a keyless one, a view and a function.
    std::unique_ptr<DbSession> openSample()
    {
        auto session = std::make_unique<DbSession>(m_config);
        if (!openError(*session).isEmpty())
            return nullptr;
        for (const QueryResult &r : runBatch(*session, teardown(), false)) {
            if (!r.ok()) {
                qWarning().noquote() << r.sql << r.error;
                return nullptr;
            }
        }
        const QList<QueryResult> results = runBatch(
            *session,
            {"CREATE SCHEMA mage_ms;", "CREATE SCHEMA mage_ms2;",
             "CREATE TABLE mage_ms.users (id int IDENTITY(1,1) PRIMARY KEY, name nvarchar(100) NOT NULL, "
             "email varchar(80), score decimal(6,2) DEFAULT 0, active bit, avatar varbinary(max), "
             "created datetime2(3) DEFAULT SYSDATETIME(), note nvarchar(max));",
             "EXEC sys.sp_addextendedproperty N'MS_Description', N'people', N'SCHEMA', N'mage_ms', N'TABLE', N'users';",
             "CREATE UNIQUE INDEX users_email ON mage_ms.users (email) WHERE email IS NOT NULL;",
             "CREATE INDEX users_name ON mage_ms.users (name DESC);",
             "CREATE TABLE mage_ms.notes (body nvarchar(50));",
             "CREATE VIEW mage_ms.named AS SELECT id, name FROM mage_ms.users;",
             "CREATE FUNCTION mage_ms.twice(@x int) RETURNS int AS BEGIN RETURN @x * 2; END;",
             "CREATE TABLE mage_ms2.other (id int);",
             "INSERT INTO mage_ms.users (name, email, score, active, avatar, created, note) VALUES "
             "(N'Alice', 'alice@example.com', 1.5, 1, 0x00ff, '2026-01-02 03:04:05.678', N'日本語'), "
             "(N'bob', 'bob@example.com', 2, 0, NULL, NULL, N''), (N'Carol', NULL, 3, NULL, NULL, NULL, NULL);",
             "INSERT INTO mage_ms.notes (body) VALUES (N'same'), (N'same');"},
            false);
        for (const QueryResult &r : results) {
            if (!r.ok()) {
                qWarning().noquote() << r.sql << r.error;
                return nullptr;
            }
        }
        return results.size() == 12 ? std::move(session) : nullptr;
    }

private slots:
    void initTestCase()
    {
        const QStringList server = qEnvironmentVariable("MAGE_TEST_SQLSERVER").split(':');
        if (server.size() < 4)
            QSKIP("MAGE_TEST_SQLSERVER is not set");
        m_config.id = "ms-test";
        m_config.name = "ms";
        m_config.dbType = kType;
        m_config.host = server[0];
        m_config.port = server[1].toInt();
        m_config.user = server[2];
        m_config.password = server[3];
        m_config.database = server.value(4, "master");
        m_config.ssl.mode = SslMode::Preferred;
        QVERIFY(m_dir.isValid());
    }

    void connectsAndReportsTheServer()
    {
        DbSession session(m_config);
        QCOMPARE(openError(session), QString());
        QVERIFY2(session.serverInfo().version.startsWith("SQL Server "), qPrintable(session.serverInfo().version));
        QCOMPARE(session.database(), QString("dbo"));
        QVERIFY(session.connectionId() != 0);
        QCOMPARE(cell(run(session, "SELECT @@SPID;")).toULongLong(), session.connectionId());
        QCOMPARE(cell(run(session, "SELECT DB_NAME();")), m_config.database);
    }

    void refusesWrongCredentialsAndDatabases()
    {
        ConnectionConfig bad = m_config;
        bad.password = "wrong-password";
        DbSession wrong(bad);
        const QString error = openError(wrong);
        QVERIFY2(error.contains("Login failed"), qPrintable(error));

        ConnectionConfig missing = m_config;
        missing.database = "mage_no_such_database";
        DbSession nodb(missing);
        const QString nodbError = openError(nodb);
        QVERIFY2(nodbError.contains("mage_no_such_database"), qPrintable(nodbError));

        ConnectionConfig closed = m_config;
        closed.port = 1;
        DbSession refused(closed);
        QVERIFY(!openError(refused).isEmpty());
    }

    void encryptionFollowsTheSslMode()
    {
        ConnectionConfig plain = m_config;
        plain.ssl.mode = SslMode::Disabled;
        DbSession off(plain);
        QCOMPARE(openError(off), QString());
        QCOMPARE(cell(run(off, "SELECT CAST(encrypt_option AS varchar(8)) FROM sys.dm_exec_connections WHERE session_id = @@SPID")),
                 QString("FALSE"));
        QVERIFY(off.serverInfo().tlsVersion.isEmpty());

        ConnectionConfig required = m_config;
        required.ssl.mode = SslMode::Required;
        DbSession on(required);
        QCOMPARE(openError(on), QString());
        QCOMPARE(cell(run(on, "SELECT CAST(encrypt_option AS varchar(8)) FROM sys.dm_exec_connections WHERE session_id = @@SPID")),
                 QString("TRUE"));
        QVERIFY(!on.serverInfo().tlsVersion.isEmpty());
        // Enough data to cross several TLS records.
        const QueryResult big = run(on, "SELECT REPLICATE(CAST('x' AS varchar(max)), 100000) FROM (VALUES (1),(2),(3)) v(n);");
        QCOMPARE(big.rows.size(), 3);
        QCOMPARE(big.rows.last().value(0).toString().size(), 100000);
    }

    // MAGE_TEST_SQLSERVER_CA=<the server certificate, which names 127.0.0.1 and localhost>; the server in
    // MAGE_TEST_SQLSERVER has TLS on with that certificate.
    void verifyingModesCheckTheCertificate()
    {
        const QString ca = qEnvironmentVariable("MAGE_TEST_SQLSERVER_CA");
        if (ca.isEmpty())
            QSKIP("MAGE_TEST_SQLSERVER_CA is not set");
        for (SslMode mode : {SslMode::VerifyCa, SslMode::VerifyIdentity}) {
            ConnectionConfig c = m_config;
            c.ssl.mode = mode;
            c.ssl.caPath = ca;
            DbSession session(c);
            QCOMPARE(openError(session), QString());
            QVERIFY(!session.serverInfo().tlsVersion.isEmpty());
            QCOMPARE(cell(run(session, "SELECT CAST(encrypt_option AS varchar(8)) FROM sys.dm_exec_connections WHERE session_id = @@SPID")),
                     QString("TRUE"));

            // Without the CA the certificate is not trusted, and nothing is sent in the clear instead.
            ConnectionConfig unknown = m_config;
            unknown.ssl.mode = mode;
            DbSession refused(unknown);
            QVERIFY(!openError(refused).isEmpty());
        }
        // The host name is checked by VERIFY_IDENTITY only.
        ConnectionConfig other = m_config;
        other.host = "localhost";
        other.ssl.mode = SslMode::VerifyIdentity;
        other.ssl.caPath = ca;
        DbSession byName(other);
        QCOMPARE(openError(byName), QString());
        QVERIFY(m_config.host != "localhost");
    }

    void catalogQueriesDescribeTheSchema()
    {
        auto session = openSample();
        QVERIFY(session);

        const QStringList schemas = column(run(*session, SqlDialect::databases(kType)), 0);
        QVERIFY2(schemas.contains("mage_ms") && schemas.contains("dbo") && !schemas.contains("sys") && !schemas.contains("db_owner"),
                 qPrintable(schemas.join(',')));

        const QueryResult tables = run(*session, SqlDialect::tables(kType, "mage_ms"));
        QVERIFY2(tables.ok(), qPrintable(tables.error));
        QCOMPARE(column(tables, 0), (QStringList{"named", "notes", "users"}));
        QCOMPARE(column(tables, 1), (QStringList{"VIEW", "BASE TABLE", "BASE TABLE"}));

        const QueryResult routines = run(*session, SqlDialect::routines(kType, "mage_ms"));
        QVERIFY2(routines.ok(), qPrintable(routines.error));
        QCOMPARE(column(routines, 0), QStringList{"twice"});
        QCOMPARE(column(routines, 1), QStringList{"FUNCTION"});

        const QueryResult columns = run(*session, SqlDialect::columns(kType, "mage_ms"));
        QVERIFY2(columns.ok(), qPrintable(columns.error));
        QCOMPARE(columns.rows.size(), 2 + 1 + 8);

        const QueryResult details = run(*session, SqlDialect::columnDetails(kType, "mage_ms", "users"));
        QVERIFY2(details.ok(), qPrintable(details.error));
        QCOMPARE(column(details, 0), (QStringList{"id", "name", "email", "score", "active", "avatar", "created", "note"}));
        QCOMPARE(details.rows.at(0).value(5).toString(), QString("IDENTITY"));
        QCOMPARE(details.rows.at(1).value(1).toString(), QString("nvarchar(100)"));
        QCOMPARE(details.rows.at(1).value(4).toString(), QString("NO"));
        QCOMPARE(details.rows.at(2).value(1).toString(), QString("varchar(80)"));
        QCOMPARE(details.rows.at(3).value(1).toString(), QString("decimal(6,2)"));
        QCOMPARE(details.rows.at(6).value(1).toString(), QString("datetime2(3)"));
        QCOMPARE(details.rows.at(7).value(1).toString(), QString("nvarchar(max)"));

        QCOMPARE(column(run(*session, SqlDialect::primaryKey(kType, "mage_ms", "users")), 0), QStringList{"id"});
        QVERIFY(run(*session, SqlDialect::primaryKey(kType, "mage_ms", "notes")).rows.isEmpty());

        const QueryResult indexes = run(*session, SqlDialect::indexes(kType, "mage_ms", "users"));
        QVERIFY2(indexes.ok(), qPrintable(indexes.error));
        QCOMPARE(column(indexes, 3), (QStringList{"id", "email", "name"}));
        QCOMPARE(indexes.rows.at(0).value(2).toString(), QString("1"));  // primary
        QCOMPARE(column(indexes, 5), (QStringList{"0", "0", "1"}));  // only users_name is descending

        // The open-database dialog lists the server's databases, and the schemas of the one picked.
        const QueryResult databases = run(*session, SqlDialect::serverDatabases(kType));
        QVERIFY2(databases.ok() && column(databases, 0).contains("master"), qPrintable(databases.error));
        const QString current = run(*session, "SELECT DB_NAME()").rows.value(0).value(0).toString();
        const QueryResult pickedSchemas = run(*session, SqlDialect::schemasIn(kType, current));
        QVERIFY2(pickedSchemas.ok() && column(pickedSchemas, 0).contains("mage_ms"), qPrintable(pickedSchemas.error));
        QVERIFY(!column(pickedSchemas, 0).contains("sys"));

        const QueryResult ddl = run(*session, SqlDialect::createTable(kType, "mage_ms", "users"));
        QVERIFY2(ddl.ok(), qPrintable(ddl.error));
        const QString text = ddl.rows.value(0).value(1).toString();
        QVERIFY2(text.contains("CREATE TABLE [mage_ms].[users]") && text.contains("IDENTITY(1,1)") && text.contains("PRIMARY KEY ([id])"),
                 qPrintable(text));
        const QueryResult viewDdl = run(*session, SqlDialect::createTable(kType, "mage_ms", "named"));
        QVERIFY2(viewDdl.ok() && viewDdl.rows.value(0).value(1).toString().contains("VIEW"), qPrintable(viewDdl.error));

        for (const QString &sql : {SqlDialect::tableSummary(kType, "mage_ms", "users"), SqlDialect::tableOverview(kType, "mage_ms", "users"),
                                   SqlDialect::tableFacts(kType, "mage_ms", "users")}) {
            const QueryResult r = run(*session, sql);
            QVERIFY2(r.ok(), qPrintable(r.error + "\n" + sql));
            QCOMPARE(r.rows.size(), 1);
        }
        const QueryResult summary = run(*session, SqlDialect::tableSummary(kType, "mage_ms", "users"));
        QCOMPARE(summary.rows.first().value(2).toString(), QString("3"));
        QCOMPARE(summary.rows.first().value(3).toString(), QString("people"));
        const QueryResult overview = run(*session, SqlDialect::tableOverview(kType, "mage_ms", "users"));
        QVERIFY(overview.rows.first().value(6).toLongLong() > 1700000000);  // created, as epoch seconds
        QCOMPARE(run(*session, SqlDialect::tableFacts(kType, "mage_ms", "users")).rows.first().value(1).toString(), QString("3"));

        const QueryResult text_ = run(*session, SqlDialect::textColumns(kType, "mage_ms"));
        QVERIFY2(text_.ok(), qPrintable(text_.error));
        QCOMPARE(column(text_, 1), (QStringList{"body", "name", "email", "note"}));

        const QueryResult processes = run(*session, SqlDialect::processList(kType));
        QVERIFY2(processes.ok(), qPrintable(processes.error));
        QVERIFY(column(processes, 0).contains(QString::number(session->connectionId())));
        QCOMPARE(processes.columns.size(), 8);
    }

    void valuesAndColumnsAreTyped()
    {
        auto session = openSample();
        QVERIFY(session);
        const QueryResult r = run(*session, "SELECT * FROM mage_ms.users ORDER BY id;");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.columnNames(), (QStringList{"id", "name", "email", "score", "active", "avatar", "created", "note"}));
        QVERIFY(r.columns.at(0).autoIncrement);
        QVERIFY(r.columns.at(0).numeric);
        QVERIFY(r.columns.at(1).notNull);
        QVERIFY(!r.columns.at(2).notNull);
        QVERIFY(r.columns.at(3).numeric);
        QVERIFY(r.columns.at(5).binary);
        QVERIFY(!r.columns.at(6).numeric);
        QCOMPARE(r.rows.at(0).value(3).toString(), QString("1.50"));
        QCOMPARE(r.rows.at(0).value(4).toString(), QString("1"));
        QCOMPARE(r.rows.at(1).value(4).toString(), QString("0"));
        QVERIFY(r.rows.at(2).value(4).isNull());
        QCOMPARE(r.rows.at(0).value(5).toByteArray(), QByteArray("\x00\xff", 2));
        QCOMPARE(r.rows.at(0).value(6).toString(), QString("2026-01-02 03:04:05.678"));
        QCOMPARE(r.rows.at(0).value(7).toString(), QString("日本語"));
        QVERIFY(r.rows.at(1).value(7).isValid() && !r.rows.at(1).value(7).isNull());  // an empty string is not NULL
        QCOMPARE(r.rows.at(1).value(7).toString(), QString());
        QVERIFY(r.rows.at(2).value(7).isNull());
        QVERIFY(r.rows.at(2).value(2).isNull());

        const QueryResult types = run(*session, "SELECT CAST('2026-03-04' AS date) AS d, CAST('01:02:03.1234567' AS time(7)) AS t, "
                                                "CAST('2026-03-04 05:06:07.1234567 +09:00' AS datetimeoffset(7)) AS o, "
                                                "CAST('2026-03-04 05:06:07' AS datetime) AS dt, CAST('2026-03-04 05:06:00' AS smalldatetime) AS sd, "
                                                "CAST(0.1 AS float) AS f, CAST(123.4500 AS money) AS m, CAST(9223372036854775807 AS bigint) AS b, "
                                                "CAST('6F9619FF-8B86-D011-B42D-00C04FC964FF' AS uniqueidentifier) AS g, "
                                                "CAST(N'日本語' AS nvarchar(10)) AS u, NULL AS n, CAST(1 AS bit) AS bt, "
                                                "CAST('<a>1</a>' AS xml) AS x, CAST(0xDEADBEEF AS binary(4)) AS bin");
        QVERIFY2(types.ok(), qPrintable(types.error));
        const Row v = types.rows.value(0);
        QCOMPARE(v.value(0).toString(), QString("2026-03-04"));
        QCOMPARE(v.value(1).toString(), QString("01:02:03.1234567"));
        QCOMPARE(v.value(2).toString(), QString("2026-03-04 05:06:07.1234567 +09:00"));
        QCOMPARE(v.value(3).toString(), QString("2026-03-04 05:06:07.000"));
        QCOMPARE(v.value(4).toString(), QString("2026-03-04 05:06:00"));
        QCOMPARE(v.value(5).toString(), QString("0.1"));
        QCOMPARE(v.value(6).toString(), QString("123.4500"));
        QCOMPARE(v.value(7).toString(), QString("9223372036854775807"));
        QCOMPARE(v.value(8).toString().toUpper(), QString("6F9619FF-8B86-D011-B42D-00C04FC964FF"));
        QCOMPARE(v.value(9).toString(), QString("日本語"));
        QVERIFY(v.value(10).isNull());
        QCOMPARE(v.value(11).toString(), QString("1"));
        QCOMPARE(v.value(12).toString(), QString("<a>1</a>"));
        QCOMPARE(v.value(13).toByteArray(), QByteArray::fromHex("DEADBEEF"));
        QVERIFY(types.columns.at(7).numeric && types.columns.at(5).numeric && types.columns.at(6).numeric);
        QVERIFY(!types.columns.at(0).numeric && !types.columns.at(8).numeric);
    }

    void statementsAndErrors()
    {
        auto session = openSample();
        QVERIFY(session);
        const QueryResult unknown = run(*session, "SELECT nosuch FROM mage_ms.users;");
        QVERIFY(!unknown.ok());
        QCOMPARE(unknown.errorCode, 207u);
        QCOMPARE(unknown.errorKind, ErrorKind::UnknownColumn);
        QCOMPARE(unknown.errorLabel(), QString("ERROR 207"));
        QVERIFY2(unknown.error.contains("nosuch"), qPrintable(unknown.error));

        // The session is still usable after an error, inside and outside a transaction.
        QCOMPARE(cell(run(*session, "SELECT 1;")), QString("1"));
        const QList<QueryResult> failed = runBatch(*session, {"INSERT INTO mage_ms.notes VALUES (N't');", "SELECT 1/0;"}, true);
        // BEGIN, INSERT, the failing SELECT, ROLLBACK.
        QCOMPARE(failed.size(), 4);
        QVERIFY(!failed.at(2).ok());
        QCOMPARE(failed.at(2).errorCode, 8134u);
        QVERIFY(failed.at(3).ok());
        QCOMPARE(cell(run(*session, "SELECT COUNT(*) FROM mage_ms.notes;")), QString("2"));  // rolled back

        const QueryResult update = run(*session, "UPDATE mage_ms.users SET score = score + 1 WHERE score > 1;");
        QVERIFY2(update.ok(), qPrintable(update.error));
        QCOMPARE(update.affectedRows, quint64(3));
        QVERIFY(!update.hasResultSet);

        // Several statements in one text: the first result set is the one returned.
        const QueryResult several = run(*session, "SELECT 1 AS a; SELECT 2 AS b;");
        QVERIFY2(several.ok(), qPrintable(several.error));
        QCOMPARE(several.columnNames(), QStringList{"a"});
        QCOMPARE(cell(run(*session, "SELECT mage_ms.twice(21);")), QString("42"));

        // Unicode goes in as well as out.
        QVERIFY(run(*session, "INSERT INTO mage_ms.notes VALUES (N'日本語 ''quoted'' [brackets]');").ok());
        QCOMPARE(cell(run(*session, "SELECT TOP 1 body FROM mage_ms.notes WHERE body LIKE N'日本語%' ORDER BY body;")),
                 QString("日本語 'quoted' [brackets]"));

        // Row limits mark the result as truncated and leave the connection ready.
        const QList<QueryResult> limited = runBatch(*session, {"SELECT TOP 5000 a.object_id FROM sys.all_columns a CROSS JOIN sys.all_columns b;"}, false, 100);
        QCOMPARE(limited.value(0).rows.size(), 100);
        QVERIFY(limited.value(0).truncated);
        QCOMPARE(cell(run(*session, "SELECT 7;")), QString("7"));
    }

    void cancelStopsALongQuery()
    {
        auto session = openSample();
        QVERIFY(session);
        QueryResult result;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        session->exec("WAITFOR DELAY '00:00:30'; SELECT 1;", this, [&](const QueryResult &r) { result = r; done = true; });
        QTest::qWait(700);
        session->cancel();
        QVERIFY(QTest::qWaitFor([&] { return done; }, 15000));
        QVERIFY(timer.elapsed() < 15000);
        QVERIFY(!result.ok());
        // The statement is gone and the session carries on, on a connection of its own kind.
        const QueryResult after = run(*session, "SELECT 1;");
        QVERIFY2(after.ok(), qPrintable(after.error));
        QCOMPARE(cell(after), QString("1"));
    }

    void aKilledConnectionIsReplacedAndTheStatementRuns()
    {
        auto session = openSample();
        QVERIFY(session);
        DbSession other(m_config);
        QCOMPARE(openError(other), QString());
        const quint64 victim = session->connectionId();
        QVERIFY(run(other, SqlDialect::killProcess(kType, victim)).ok());
        QTest::qWait(300);
        QSignalSpy reconnected(session.get(), &DbSession::reconnected);
        // The connection sat idle long enough to be probed, so the statement is not lost.
        QTest::qWait(5200);
        const QueryResult r = run(*session, "SELECT COUNT(*) FROM mage_ms.users;");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(cell(r), QString("3"));
                // The server may hand the new connection the id of the killed one.
        QCOMPARE(reconnected.count(), 1);
    }

    void filtersRunAsGenerated()
    {
        auto session = openSample();
        QVERIFY(session);
        const QStringList all{"id", "name", "email", "score", "active", "avatar", "created", "note"};
        const auto names = [&](const QList<FilterCondition> &conditions, int limit = 300, int offset = 0) {
            FilterSql::SelectSpec spec;
            spec.database = "mage_ms";
            spec.table = "users";
            spec.type = kType;
            spec.where = FilterSql::whereClause(conditions, all, kType);
            spec.orderBy = "id";
            spec.limit = limit;
            spec.offset = offset;
            const QueryResult r = run(*session, FilterSql::select(spec));
            return r.ok() ? column(r, 1) : QStringList{"ERROR: " + r.error};
        };
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::Contains, "B"}}), QStringList{"bob"});
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::ContainsCs, "B"}}), QStringList{});
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::ContainsCs, "b"}}), QStringList{"bob"});
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::Contains, "_"}}), QStringList{});
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::Contains, "["}}), QStringList{});
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::Contains, "a\\l"}}), QStringList{});
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::IsNull, {}}}), QStringList{"Carol"});
        QCOMPARE(names({{true, FilterTarget::Column, "score", FilterOp::Between, "1,2"}}), (QStringList{"Alice", "bob"}));
        QCOMPARE(names({{true, FilterTarget::Column, "id", FilterOp::In, "1,3"}}), (QStringList{"Alice", "Carol"}));
        QCOMPARE(names({{true, FilterTarget::Column, "score", FilterOp::Gt, "1.5"}}), (QStringList{"bob", "Carol"}));
        QCOMPARE(names({{true, FilterTarget::Column, "note", FilterOp::Contains, "日本"}}), QStringList{"Alice"});
        QCOMPARE(names({{true, FilterTarget::AnyColumn, {}, FilterOp::Contains, "EXAMPLE"}}), (QStringList{"Alice", "bob"}));
        QCOMPARE(names({{true, FilterTarget::AnyColumn, {}, FilterOp::Eq, "3"}}), QStringList{"Carol"});
        QCOMPARE(names({}, 2, 0), (QStringList{"Alice", "bob"}));
        QCOMPARE(names({}, 2, 2), QStringList{"Carol"});

        // Without an order the paging still works.
        FilterSql::SelectSpec keyless;
        keyless.database = "mage_ms";
        keyless.table = "notes";
        keyless.type = kType;
        keyless.limit = 1;
        QCOMPARE(run(*session, FilterSql::select(keyless)).rows.size(), 1);
        keyless.limit = 0;
        QCOMPARE(run(*session, FilterSql::select(keyless)).rows.size(), 2);
        QCOMPARE(cell(run(*session, FilterSql::count(keyless))), QString("2"));
        QCOMPARE(cell(run(*session, SqlDialect::hitCount(kType, SqlDialect::qualified(kType, "mage_ms", "users"), "[score] > 1", 1))), QString("1"));
    }

    void gridEditsApply()
    {
        auto session = openSample();
        QVERIFY(session);
        const TableRef ref{"mage_ms", "users", kType};
        const QueryResult r = run(*session, "SELECT * FROM mage_ms.users ORDER BY id;");
        QVERIFY2(r.ok(), qPrintable(r.error));

        TableEditModel model;
        model.setTable(ref, r.columns, r.rows, {"id"}, 0);
        model.setCell(0, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("Al'i\\ce [x]")});
        model.setCell(1, 5, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QByteArray("\x01\x02", 2)});
        model.setCell(1, 4, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("1")});
        model.deleteRows({2});
        const int added = model.addRow();
        model.setCell(added, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("Dave")});
        for (const QueryResult &result : runBatch(*session, model.pendingStatements(), true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));

        const QueryResult after = run(*session, "SELECT name, avatar, active, score FROM mage_ms.users ORDER BY id;");
        QCOMPARE(column(after, 0), (QStringList{"Al'i\\ce [x]", "bob", "Dave"}));
        QCOMPARE(after.rows.at(1).value(1).toByteArray(), QByteArray("\x01\x02", 2));
        QCOMPARE(after.rows.at(1).value(2).toString(), QString("1"));
        QCOMPARE(after.rows.at(2).value(3).toString(), QString("0.00"));  // DEFAULT

        // Without a key, a change touches one of two equal rows only (%%physloc%%).
        const QueryResult notes = run(*session, "SELECT * FROM mage_ms.notes;");
        TableEditModel keyless;
        keyless.setTable({"mage_ms", "notes", kType}, notes.columns, notes.rows, {}, 0);
        keyless.setCell(0, 0, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("changed")});
        keyless.deleteRows({1});
        for (const QueryResult &result : runBatch(*session, keyless.pendingStatements(), true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));
        QCOMPARE(column(run(*session, "SELECT body FROM mage_ms.notes ORDER BY body;"), 0), QStringList{"changed"});

        TableEditModel defaults;
        defaults.setTable({"mage_ms", "notes", kType}, notes.columns, {}, {}, 0);
        defaults.addRow();
        for (const QueryResult &result : runBatch(*session, defaults.pendingStatements(), true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));
        QCOMPARE(cell(run(*session, "SELECT COUNT(*) FROM mage_ms.notes WHERE body IS NULL;")), QString("1"));
    }

    void tableActionsRun()
    {
        auto session = openSample();
        QVERIFY(session);
        for (const QString &sql : SqlDialect::duplicateTable(kType, "users", "users_copy", "mage_ms")) {
            const QueryResult r = run(*session, sql);
            QVERIFY2(r.ok(), qPrintable(sql + "\n" + r.error));
        }
        QCOMPARE(cell(run(*session, "SELECT COUNT(*) FROM mage_ms.users_copy;")), QString("3"));
        QVERIFY2(run(*session, SqlDialect::renameTable(kType, "users_copy", "people", "mage_ms")).ok(), "rename");
        QCOMPARE(column(run(*session, SqlDialect::tables(kType, "mage_ms")), 0), (QStringList{"named", "notes", "people", "users"}));
        QVERIFY(run(*session, SqlDialect::truncate(kType, "people", "mage_ms")).ok());
        QCOMPARE(cell(run(*session, "SELECT COUNT(*) FROM mage_ms.people;")), QString("0"));
        QCOMPARE(cell(run(*session, "SELECT COUNT(*) FROM mage_ms.users;")), QString("3"));  // not the other table of that name

        // The templates run in the schema the login's default is, and clean up after themselves in teardown().
        QVERIFY2(run(*session, SqlDialect::newTableTemplate(kType).replace("[new_table]", "[mage_ms].[new_table]")).ok(), "table template");
        QVERIFY2(run(*session, SqlDialect::newViewTemplate(kType).replace("[new_view]", "[mage_ms].[new_view]")).ok(), "view template");
        QVERIFY2(run(*session, SqlDialect::newFunctionTemplate(kType).replace("[new_function]", "[mage_ms].[new_function]")).ok(), "function template");
        QVERIFY(run(*session, SqlDialect::createDatabase(kType, "mage_ms3")).ok());
        QVERIFY(column(run(*session, SqlDialect::databases(kType)), 0).contains("mage_ms3"));

        const QueryResult first = run(*session, SqlDialect::selectFirst(kType, "[mage_ms].[users]", 2));
        QCOMPARE(first.rows.size(), 2);
        QCOMPARE(run(*session, SqlDialect::selectFirst(kType, "[mage_ms].[users]", 0)).columns.size(), 8);

        // Killing another session.
        DbSession other(m_config);
        QCOMPARE(openError(other), QString());
        QVERIFY2(run(*session, SqlDialect::killProcess(kType, other.connectionId())).ok(), "kill");
    }

    void exportsAndImports()
    {
        auto session = openSample();
        QVERIFY(session);
        const QString csv = m_dir.filePath("users.csv");
        const QString sql = m_dir.filePath("users.sql");
        ExportOptions options;
        options.table = {"mage_ms2", "users", kType};
        QCOMPARE(runTask(*session,
                         [=](DbClient &c, DbTask &t) {
                             return DataTransfer::exportRows(c, t, RowFormat::Csv,
                                                             {{"users", "SELECT id, name FROM mage_ms.users ORDER BY id;", csv}}, options);
                         }),
                 QString());
        QFile csvFile(csv);
        QVERIFY(csvFile.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(csvFile.readAll()).trimmed().split('\n').size(), 4);

        const QString big = m_dir.filePath("big.csv");
        QCOMPARE(runTask(*session,
                         [=](DbClient &c, DbTask &t) {
                             return DataTransfer::exportRows(c, t, RowFormat::Csv,
                                                             {{"big", "SELECT TOP 2500 a.object_id FROM sys.all_columns a CROSS JOIN sys.all_columns b;", big}});
                         }),
                 QString());
        QFile bigFile(big);
        QVERIFY(bigFile.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(bigFile.readAll()).trimmed().split('\n').size(), 2501);

        QCOMPARE(runTask(*session,
                         [=](DbClient &c, DbTask &t) {
                             return DataTransfer::exportRows(c, t, RowFormat::Insert,
                                                             {{"users", "SELECT id, name, email, score, active, avatar, note FROM mage_ms.users ORDER BY id;", sql}},
                                                             options);
                         }),
                 QString());

        // The INSERT export loads into mage_ms2 through the import.
        const QString script = m_dir.filePath("script.sql");
        QFile scriptFile(script);
        QVERIFY(scriptFile.open(QIODevice::WriteOnly));
        QFile exported(sql);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        scriptFile.write("-- comment; with a semicolon\n"
                         "CREATE TABLE mage_ms2.users (id int PRIMARY KEY, name nvarchar(100), email varchar(80), score decimal(6,2), "
                         "active bit, avatar varbinary(max), note nvarchar(max));\n");
        scriptFile.write(exported.readAll());
        scriptFile.close();

        auto summary = std::make_shared<DataTransfer::ImportSummary>();
        DataTransfer::ImportRequest request;
        request.database = "mage_ms2";
        request.path = script;
        QCOMPARE(runTask(*session,
                         [request, summary](DbClient &client, DbTask &t) mutable {
                             request.target = client.target();
                             return DataTransfer::importSql(t, request, summary.get());
                         }),
                 QString());
        QCOMPARE(summary->statements, 1 + 3);
        const QueryResult imported = run(*session, "SELECT name, avatar, note FROM mage_ms2.users ORDER BY id;");
        QCOMPARE(column(imported, 0), (QStringList{"Alice", "bob", "Carol"}));
        QCOMPARE(imported.rows.at(0).value(1).toByteArray(), QByteArray("\x00\xff", 2));
        QCOMPARE(imported.rows.at(0).value(2).toString(), QString("日本語"));
    }

    void cleanupTestCase()
    {
        if (m_config.host.isEmpty())
            return;
        DbSession session(m_config);
        if (openError(session).isEmpty())
            (void)runBatch(session, teardown(), false);
    }
};

QTEST_MAIN(TestSqlServer)
#include "tst_sqlserver.moc"
