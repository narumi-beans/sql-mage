// SQLite end to end: the bundled engine on a temporary file, driven through DbSession with the
// SQL MAGE writes itself (SqlDialect, FilterSql, TableEditModel). Needs no server.

#include "core/Filter.h"
#include "core/RowFormat.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "core/TableEditModel.h"
#include "db/DataTransfer.h"
#include "db/DbSession.h"

#include <QtTest>
#include <QTemporaryDir>

class TestSqlite : public QObject {
    Q_OBJECT
private:
    static constexpr DbType kType = DbType::Sqlite;
    QTemporaryDir m_dir;

    QString newFile(const QString &name)
    {
        const QString path = m_dir.filePath(name);
        QFile file(path);
        file.open(QIODevice::WriteOnly);
        return path;
    }

    static ConnectionConfig config(const QString &path)
    {
        ConnectionConfig c;
        c.id = QStringLiteral("sqlite-test");
        c.name = QStringLiteral("sqlite");
        c.dbType = kType;
        c.filePath = path;
        return c;
    }

    QString openError(DbSession &session)
    {
        QString error = "pending";
        session.open(this, [&](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&] { return error != "pending"; }, 15000))
            return QStringLiteral("timed out");
        return error;
    }

    QueryResult run(DbSession &session, const QString &sql)
    {
        QueryResult result;
        bool done = false;
        session.exec(sql, this, [&](const QueryResult &r) { result = r; done = true; });
        if (!QTest::qWaitFor([&] { return done; }, 15000))
            result.error = QStringLiteral("timed out");
        return result;
    }

    QList<QueryResult> runBatch(DbSession &session, const QStringList &statements, bool transaction)
    {
        QList<QueryResult> results;
        bool done = false;
        session.execBatch(statements, transaction, this, [&](const QList<QueryResult> &r) { results = r; done = true; });
        (void)QTest::qWaitFor([&] { return done; }, 15000);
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

    // A session on a fresh file with a small schema: a keyed table, a keyless one and a view.
    std::unique_ptr<DbSession> openSample(const QString &name)
    {
        auto session = std::make_unique<DbSession>(config(newFile(name)));
        if (!openError(*session).isEmpty())
            return nullptr;
        const QList<QueryResult> results = runBatch(
            *session,
            {"CREATE TABLE users (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, email VARCHAR(80), "
             "score REAL DEFAULT 0, avatar BLOB);",
             "CREATE UNIQUE INDEX users_email ON users (email DESC);",
             "CREATE TABLE notes (body TEXT);",
             "CREATE VIEW named AS SELECT id, name FROM users;",
             "INSERT INTO users (name, email, score) VALUES ('Alice', 'alice@example.com', 1.5), "
             "('bob', 'bob@example.com', 2), ('Carol', NULL, 3);",
             "INSERT INTO notes (body) VALUES ('same'), ('same');"},
            false);
        for (const QueryResult &r : results)
            if (!r.ok())
                return nullptr;
        return session;
    }

private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    void opensAnExistingFileOnly()
    {
        DbSession missing(config(m_dir.filePath("nope/missing.sqlite")));
        QVERIFY(!openError(missing).isEmpty());

        const QString notDb = m_dir.filePath("text.sqlite");
        QFile file(notDb);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("this is not a database, just some text that is long enough to have a header");
        file.close();
        DbSession garbage(config(notDb));
        QVERIFY(!openError(garbage).isEmpty());

        DbSession session(config(newFile("empty.sqlite")));
        QCOMPARE(openError(session), QString());
        QVERIFY2(session.serverInfo().version.startsWith("SQLite 3."), qPrintable(session.serverInfo().version));
        QCOMPARE(session.database(), QStringLiteral("main"));
    }

    void catalogQueriesDescribeTheSchema()
    {
        auto session = openSample("catalog.sqlite");
        QVERIFY(session);

        QCOMPARE(column(run(*session, SqlDialect::databases(kType)), 0), QStringList{"main"});

        const QueryResult tables = run(*session, SqlDialect::tables(kType, "main"));
        QVERIFY2(tables.ok(), qPrintable(tables.error));
        QCOMPARE(column(tables, 0), (QStringList{"named", "notes", "users"}));  // sqlite_sequence is internal
        QCOMPARE(column(tables, 1), (QStringList{"VIEW", "BASE TABLE", "BASE TABLE"}));

        const QueryResult columns = run(*session, SqlDialect::columns(kType, "main"));
        QVERIFY2(columns.ok(), qPrintable(columns.error));
        QCOMPARE(columns.rows.size(), 2 + 1 + 5);
        QCOMPARE(columns.rows.last().value(0).toString(), QStringLiteral("users"));
        QCOMPARE(columns.rows.last().value(1).toString(), QStringLiteral("avatar"));

        const QueryResult details = run(*session, SqlDialect::columnDetails(kType, "main", "users"));
        QVERIFY2(details.ok(), qPrintable(details.error));
        QCOMPARE(column(details, 0), (QStringList{"id", "name", "email", "score", "avatar"}));
        QCOMPARE(column(details, 4), (QStringList{"YES", "NO", "YES", "YES", "YES"}));
        QCOMPARE(details.rows.at(3).value(5).toString(), QStringLiteral("0"));

        QCOMPARE(column(run(*session, SqlDialect::primaryKey(kType, "main", "users")), 0), QStringList{"id"});
        QVERIFY(run(*session, SqlDialect::primaryKey(kType, "main", "notes")).rows.isEmpty());

        const QueryResult indexes = run(*session, SqlDialect::indexes(kType, "main", "users"));
        QVERIFY2(indexes.ok(), qPrintable(indexes.error));
        QCOMPARE(column(indexes, 0), QStringList{"users_email"});
        QCOMPARE(indexes.rows.first().value(1).toInt(), 1);
        QCOMPARE(indexes.rows.first().value(3).toString(), QStringLiteral("email"));
        QCOMPARE(indexes.rows.first().value(5).toString(), QStringLiteral("1"));  // DESC

        const QueryResult ddl = run(*session, SqlDialect::createTable(kType, "main", "users"));
        QVERIFY2(ddl.ok(), qPrintable(ddl.error));
        const QString text = ddl.rows.value(0).value(1).toString();
        QVERIFY2(text.startsWith("CREATE TABLE users"), qPrintable(text));
        QVERIFY2(text.contains("CREATE UNIQUE INDEX users_email"), qPrintable(text));

        for (const QString &sql : {SqlDialect::tableSummary(kType, "main", "users"), SqlDialect::tableOverview(kType, "main", "users"),
                                   SqlDialect::tableFacts(kType, "main", "users")}) {
            const QueryResult r = run(*session, sql);
            QVERIFY2(r.ok(), qPrintable(r.error + "\n" + sql));
            QCOMPARE(r.rows.size(), 1);
        }
        QCOMPARE(run(*session, SqlDialect::tableSummary(kType, "main", "users")).rows.first().value(2).toInt(), 3);

        const QueryResult text_ = run(*session, SqlDialect::textColumns(kType, "main"));
        QVERIFY2(text_.ok(), qPrintable(text_.error));
        QCOMPARE(column(text_, 1), (QStringList{"body", "name", "email"}));

        QCOMPARE(column(run(*session, SqlDialect::currentDatabase(kType)), 0), QStringList{"main"});
    }

    void resultColumnsCarryKeysAndTypes()
    {
        auto session = openSample("columns.sqlite");
        QVERIFY(session);
        const QueryResult r = run(*session, "SELECT * FROM users ORDER BY id;");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.columnNames(), (QStringList{"id", "name", "email", "score", "avatar"}));
        QVERIFY(r.columns.at(0).primaryKey);
        QVERIFY(r.columns.at(0).autoIncrement);
        QVERIFY(r.columns.at(0).numeric);
        QVERIFY(r.columns.at(1).notNull);
        QVERIFY(!r.columns.at(1).numeric);
        QVERIFY(r.columns.at(3).numeric);
        QVERIFY(r.columns.at(4).binary);
        QCOMPARE(r.sourceTable(), QStringLiteral("users"));
        QCOMPARE(r.rows.size(), 3);
        QVERIFY(r.rows.at(2).value(2).isNull());
    }

    void errorsAreClassified()
    {
        auto session = openSample("errors.sqlite");
        QVERIFY(session);
        const QueryResult unknown = run(*session, "SELECT nosuch FROM users;");
        QVERIFY(!unknown.ok());
        QCOMPARE(unknown.errorKind, ErrorKind::UnknownColumn);
        const QueryResult syntax = run(*session, "SELEC 1;");
        QVERIFY(!syntax.ok());
        QCOMPARE(syntax.errorKind, ErrorKind::Other);
    }

    void filtersRunAsGenerated()
    {
        auto session = openSample("filter.sqlite");
        QVERIFY(session);
        const QStringList all{"id", "name", "email", "score", "avatar"};
        const auto names = [&](const QList<FilterCondition> &conditions) {
            FilterSql::SelectSpec spec;
            spec.database = "main";
            spec.table = "users";
            spec.type = kType;
            spec.where = FilterSql::whereClause(conditions, all, kType);
            spec.orderBy = "id";
            const QueryResult r = run(*session, FilterSql::select(spec));
            return r.ok() ? column(r, 1) : QStringList{"ERROR: " + r.error};
        };
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::Contains, "B"}}), QStringList{"bob"});
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::ContainsCs, "B"}}), QStringList{});
        QCOMPARE(names({{true, FilterTarget::Column, "name", FilterOp::StartsWithCs, "C"}}), QStringList{"Carol"});
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::Contains, "_"}}), QStringList{});  // _ is literal
        QCOMPARE(names({{true, FilterTarget::Column, "email", FilterOp::IsNull, {}}}), QStringList{"Carol"});
        QCOMPARE(names({{true, FilterTarget::Column, "score", FilterOp::Between, "1,2"}}), (QStringList{"Alice", "bob"}));
        QCOMPARE(names({{true, FilterTarget::AnyColumn, {}, FilterOp::Contains, "example"}}), (QStringList{"Alice", "bob"}));

        FilterSql::SelectSpec spec;
        spec.database = "main";
        spec.table = "users";
        spec.type = kType;
        spec.limit = 2;
        spec.offset = 2;
        spec.orderBy = "id";
        QCOMPARE(column(run(*session, FilterSql::select(spec)), 1), QStringList{"Carol"});
        QCOMPARE(run(*session, FilterSql::count(spec)).rows.value(0).value(0).toInt(), 3);
    }

    void gridEditsApply()
    {
        auto session = openSample("edit.sqlite");
        QVERIFY(session);
        const TableRef ref{"main", "users", kType};
        const QueryResult r = run(*session, "SELECT * FROM main.users ORDER BY id;");
        QVERIFY2(r.ok(), qPrintable(r.error));

        TableEditModel model;
        model.setTable(ref, r.columns, r.rows, {"id"}, 0);
        model.setCell(0, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("Al'ice")});
        model.setCell(1, 4, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QByteArray("\x00\xff", 2)});
        model.deleteRows({2});
        model.addRow();
        model.setCell(3, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("Dave")});
        const QStringList statements = model.pendingStatements();
        for (const QueryResult &result : runBatch(*session, statements, true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));

        const QueryResult after = run(*session, "SELECT name, avatar FROM users ORDER BY id;");
        QCOMPARE(column(after, 0), (QStringList{"Al'ice", "bob", "Dave"}));
        QCOMPARE(after.rows.at(1).value(1).toByteArray(), QByteArray("\x00\xff", 2));

        // Without a key, a change touches one of two equal rows only.
        const QueryResult notes = run(*session, "SELECT * FROM notes;");
        TableEditModel keyless;
        keyless.setTable({"main", "notes", kType}, notes.columns, notes.rows, {}, 0);
        keyless.setCell(0, 0, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QStringLiteral("changed")});
        for (const QueryResult &result : runBatch(*session, keyless.pendingStatements(), true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));
        QCOMPARE(column(run(*session, "SELECT body FROM notes ORDER BY body;"), 0), (QStringList{"changed", "same"}));

        // A row of defaults only.
        TableEditModel defaults;
        defaults.setTable({"main", "notes", kType}, notes.columns, {}, {}, 0);
        defaults.addRow();
        for (const QueryResult &result : runBatch(*session, defaults.pendingStatements(), true))
            QVERIFY2(result.ok(), qPrintable(result.sql + "\n" + result.error));
        QCOMPARE(run(*session, "SELECT COUNT(*) FROM notes WHERE body IS NULL;").rows.value(0).value(0).toInt(), 1);
    }

    void tableActionsRun()
    {
        auto session = openSample("actions.sqlite");
        QVERIFY(session);
        for (const QString &sql : SqlDialect::duplicateTable(kType, "users", "users_copy"))
            QVERIFY2(run(*session, sql).ok(), qPrintable(sql));
        QCOMPARE(run(*session, "SELECT COUNT(*) FROM users_copy;").rows.value(0).value(0).toInt(), 3);
        QVERIFY(run(*session, SqlDialect::renameTable(kType, "users_copy", "people")).ok());
        QVERIFY(run(*session, SqlDialect::truncate(kType, "people")).ok());
        QCOMPARE(run(*session, "SELECT COUNT(*) FROM people;").rows.value(0).value(0).toInt(), 0);
        QVERIFY(run(*session, SqlDialect::newTableTemplate(kType)).ok());
        QVERIFY(run(*session, SqlDialect::newViewTemplate(kType)).ok());
        QVERIFY(SqlDialect::use(kType, "main").isEmpty());
        QVERIFY(!SqlDialect::supports(kType, SqlDialect::Feature::StructureEditing));
        QVERIFY(!SqlDialect::supports(kType, SqlDialect::Feature::Routines));
    }

    void exportsAndImports()
    {
        auto session = openSample("transfer.sqlite");
        QVERIFY(session);
        const QString csv = m_dir.filePath("users.csv");
        const QString sql = m_dir.filePath("users.sql");
        ExportOptions options;
        options.table = {"main", "users", kType};
        QCOMPARE(runTask(*session,
                         [=](DbClient &c, DbTask &t) {
                             return DataTransfer::exportRows(c, t, RowFormat::Csv, {{"users", "SELECT id, name FROM users ORDER BY id;", csv}},
                                                             options);
                         }),
                 QString());
        QFile csvFile(csv);
        QVERIFY(csvFile.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(csvFile.readAll()).trimmed().split('\n').size(), 4);

        QCOMPARE(runTask(*session,
                         [=](DbClient &c, DbTask &t) {
                             return DataTransfer::exportRows(c, t, RowFormat::Insert, {{"users", "SELECT * FROM users ORDER BY id;", sql}},
                                                             options);
                         }),
                 QString());

        // The INSERT export loads into another file, along with a trigger whose body has semicolons.
        auto target = std::make_unique<DbSession>(config(newFile("import.sqlite")));
        QCOMPARE(openError(*target), QString());
        QVERIFY(run(*target, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, email TEXT, score REAL, avatar BLOB);").ok());
        QVERIFY(run(*target, "CREATE TABLE log (msg TEXT);").ok());
        const QString script = m_dir.filePath("script.sql");
        QFile scriptFile(script);
        QVERIFY(scriptFile.open(QIODevice::WriteOnly));
        QFile exported(sql);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        scriptFile.write("-- comment; with a semicolon\n"
                         "CREATE TRIGGER users_log AFTER INSERT ON users BEGIN\n"
                         "  INSERT INTO log VALUES ('a;b');\n"
                         "  INSERT INTO log VALUES (CASE WHEN NEW.id > 0 THEN 'x' END);\n"
                         "END;\n");
        scriptFile.write(exported.readAll());
        scriptFile.close();

        auto summary = std::make_shared<DataTransfer::ImportSummary>();
        DataTransfer::ImportRequest request;
        request.database = "main";
        request.path = script;
        QCOMPARE(runTask(*target,
                         [request, summary](DbClient &client, DbTask &t) mutable {
                             request.target = client.target();
                             return DataTransfer::importSql(t, request, summary.get());
                         }),
                 QString());
        QCOMPARE(column(run(*target, "SELECT name FROM users ORDER BY id;"), 0), (QStringList{"Alice", "bob", "Carol"}));
        QCOMPARE(run(*target, "SELECT COUNT(*) FROM log;").rows.value(0).value(0).toInt(), 6);
    }
};

QTEST_GUILESS_MAIN(TestSqlite)
#include "tst_sqlite.moc"
