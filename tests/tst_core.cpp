#include "core/ConnectionStore.h"
#include "core/Filter.h"
#include "core/RowFormat.h"
#include "core/SqlCompletion.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "core/StructureEditModel.h"
#include "core/TableEditModel.h"
#include "core/TableStructure.h"
#include "core/TextSearch.h"
#include "core/SqlDump.h"
#include "db/PgClient.h"

#include <QElapsedTimer>
#include <QFile>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <QBuffer>

namespace {

SqlCompletion::SchemaSnapshot shopSchema()
{
    using SqlCompletion::Table;
    SqlCompletion::SchemaSnapshot s;
    s.databases = {"information_schema", "shop", "stats"};
    s.tables["shop"] = {
        Table{"items", false, {{"id", "int"}, {"name", "varchar(20)"}, {"order", "int"}}},
        Table{"order items", false, {{"item_id", "int"}, {"qty", "int"}}},
        Table{"orders", false, {{"id", "bigint"}, {"user_id", "int"}, {"total", "decimal(10,2)"}}},
        Table{"users", false, {{"id", "int"}, {"name", "varchar(50)"}, {"email", "varchar(255)"}}},
        Table{"v_sales", true, {{"day", "date"}, {"amount", "decimal(12,2)"}}},
    };
    s.tables["stats"] = {Table{"daily", false, {{"day", "date"}, {"hits", "int"}}}};
    return s;
}

// '|' in sql marks the cursor.
SqlCompletion::Completion completeAt(QString sql, const SqlCompletion::SchemaSnapshot &schema,
                                     SqlCompletion::Trigger trigger = SqlCompletion::Trigger::Typing)
{
    const int cursor = int(sql.indexOf('|'));
    sql.remove(cursor, 1);
    return SqlCompletion::complete(sql, cursor, schema, "shop", trigger);
}

// Each candidate as "kind text" (plus the column type), in the order offered.
QStringList offered(const QString &sql, SqlCompletion::Trigger trigger = SqlCompletion::Trigger::Typing,
                    const SqlCompletion::SchemaSnapshot &schema = shopSchema())
{
    static const char *kinds[] = {"column", "table", "view", "database", "keyword", "function"};
    QStringList out;
    for (const SqlCompletion::Candidate &c : completeAt(sql, schema, trigger).candidates) {
        QString line = QString::fromLatin1(kinds[int(c.kind)]) + ' ' + c.text;
        if (!c.detail.isEmpty())
            line += ' ' + c.detail;
        out << line;
    }
    return out;
}

// The text after choosing the candidate listed as `pick`.
QString accepted(QString sql, const QString &pick, const SqlCompletion::SchemaSnapshot &schema = shopSchema())
{
    const SqlCompletion::Completion c = completeAt(sql, schema, SqlCompletion::Trigger::Manual);
    sql.remove(sql.indexOf('|'), 1);
    for (const SqlCompletion::Candidate &candidate : c.candidates)
        if (candidate.text == pick)
            return sql.replace(c.replaceStart, c.replaceEnd - c.replaceStart, candidate.insertText);
    return QStringLiteral("<not offered>");
}

QList<QPair<int, int>> found(const QString &text, const QString &pattern, TextSearch::Options options = {})
{
    QList<QPair<int, int>> out;
    for (const TextSearch::Range &r : TextSearch::Query(pattern, options).findAll(text))
        out << qMakePair(r.start, r.length);
    return out;
}

} // namespace

namespace {

TableStructure usersStructure()
{
    TableStructure s;
    const bool ok = TableStructureSql::parseCreateTable(
        "CREATE TABLE `users` (\n"
        "  `id` bigint unsigned NOT NULL AUTO_INCREMENT,\n"
        "  `name` varchar(50) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL DEFAULT 'it''s',\n"
        "  `email` varchar(100) DEFAULT NULL,\n"
        "  `created` datetime(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),\n"
        "  `score` int GENERATED ALWAYS AS ((`id` * 2)) VIRTUAL /*!80023 INVISIBLE */ COMMENT 'gen',\n"
        "  `note` text,\n"
        "  PRIMARY KEY (`id`),\n"
        "  UNIQUE KEY `uq_email` (`email`(20) DESC,`name`),\n"
        "  KEY `idx_name` (`name`) COMMENT 'ic' /*!80000 INVISIBLE */,\n"
        "  CONSTRAINT `fk_x` FOREIGN KEY (`id`) REFERENCES `other` (`id`) ON DELETE CASCADE\n"
        ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci",
        &s);
    Q_ASSERT(ok);
    return s;
}

QString fileText(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// Three saved connections: db + ssh password, db password only, no password.
QStringList addSecretFixture(ConnectionStore &store)
{
    ConnectionConfig both;
    both.name = "both";
    both.password = "db-pw-1";
    both.ssh.password = "ssh-pw-1";
    ConnectionConfig dbOnly;
    dbOnly.name = "dbOnly";
    dbOnly.password = "db-pw-2";
    ConnectionConfig none;
    none.name = "none";
    for (const auto &c : {both, dbOnly, none})
        if (!store.upsert(c))
            return {};
    QStringList ids;
    for (const auto &c : store.connections())
        ids << c.id;
    return ids;
}

} // namespace

class TestCore : public QObject {
    Q_OBJECT
private slots:
    // Needs no server: the port is one that was just free.
    void postgresRefusedConnectionNamesTheAddressAndFailsFast()
    {
        quint16 port = 0;
        {
            QTcpServer server;
            QVERIFY(server.listen(QHostAddress::LocalHost));
            port = server.serverPort();
        }
        for (const QString &host : {QStringLiteral("127.0.0.1"), QStringLiteral("localhost")}) {
            ConnectTarget target;
            target.type = DbType::PostgreSql;
            target.host = host;
            target.port = port;
            target.user = "postgres";
            target.ssl.mode = SslMode::Preferred;
            PgClient client;
            QString error;
            QElapsedTimer clock;
            clock.start();
            QVERIFY(!client.connect(target, &error));
            // Windows waits about 2 s per address unless the SYN retries are turned off.
            QVERIFY2(clock.elapsed() < 1500, qPrintable(QString::number(clock.elapsed())));
            QVERIFY2(error.contains(QStringLiteral("%1:%2").arg(host).arg(port)), qPrintable(error));
            QVERIFY2(error.contains("refused", Qt::CaseInsensitive), qPrintable(error));
        }
    }

    void useMovesASqlServerSessionToAnotherDatabase()
    {
        QVERIFY(SqlDialect::selectsDatabase(DbType::SqlServer, "USE master;"));
        QVERIFY(SqlDialect::selectsDatabase(DbType::SqlServer, "  use [my db]"));
        QVERIFY(!SqlDialect::selectsDatabase(DbType::SqlServer, "SELECT 1"));
        QVERIFY(!SqlDialect::selectsDatabase(DbType::SqlServer, "SET search_path TO x"));
        QVERIFY(SqlDialect::selectsDatabase(DbType::MySql, "USE x"));
    }

    void quoteIdent()
    {
        QCOMPARE(SqlText::quoteIdent("a`b"), QString("`a``b`"));
        QCOMPARE(SqlText::qualified("shop", "orders"), QString("`shop`.`orders`"));
    }

    void literal()
    {
        QCOMPARE(SqlText::literal(QVariant()), QString("NULL"));
        QCOMPARE(SqlText::literal(QString("it's\n")), QString("'it\\'s\\n'"));
        QCOMPARE(SqlText::literal(QByteArray("\x01\xff", 2)), QString("X'01ff'"));
    }

    void dialectQuotingAndLiterals()
    {
        QCOMPARE(SqlDialect::quoteIdent(DbType::PostgreSql, "a\"b"), QString("\"a\"\"b\""));
        QCOMPARE(SqlDialect::qualified(DbType::Sqlite, "main", "t"), QString("\"main\".\"t\""));
        QCOMPARE(SqlDialect::qualified(DbType::MySql, "", "t"), QString("`t`"));
        QCOMPARE(SqlText::quoteIdent("x", DbType::PostgreSql), QString("\"x\""));

        QCOMPARE(SqlDialect::literal(DbType::Sqlite, QString("it's \\n")), QString("'it''s \\n'"));
        QCOMPARE(SqlDialect::literal(DbType::PostgreSql, QString("it's")), QString("'it''s'"));
        QCOMPARE(SqlDialect::literal(DbType::PostgreSql, QString("a\\b'c")), QString("E'a\\\\b\\'c'"));
        QCOMPARE(SqlDialect::literal(DbType::PostgreSql, QByteArray("\x01\xff", 2)), QString("decode('01ff', 'hex')"));
        QCOMPARE(SqlDialect::literal(DbType::Sqlite, QByteArray("\x01\xff", 2)), QString("X'01ff'"));
        QCOMPARE(SqlDialect::literal(DbType::Sqlite, QVariant()), QString("NULL"));
        QCOMPARE(SqlDialect::literal(DbType::MySql, QString("it's")), SqlText::literal(QString("it's")));
    }

    void dialectStatements()
    {
        QCOMPARE(SqlDialect::use(DbType::PostgreSql, "app"), QString("SET search_path TO \"app\", \"public\";"));
        QCOMPARE(SqlDialect::use(DbType::MySql, "app"), QString("USE `app`;"));
        QCOMPARE(SqlDialect::truncate(DbType::Sqlite, "t"), QString("DELETE FROM \"t\";"));
        QCOMPARE(SqlDialect::renameTable(DbType::PostgreSql, "a", "b"), QString("ALTER TABLE \"a\" RENAME TO \"b\";"));
        QCOMPARE(SqlDialect::renameTable(DbType::MySql, "a", "b"), QString("RENAME TABLE `a` TO `b`;"));
        QCOMPARE(SqlDialect::createDatabase(DbType::PostgreSql, "s"), QString("CREATE SCHEMA \"s\";"));
        QVERIFY(SqlDialect::supports(DbType::PostgreSql, SqlDialect::Feature::ProcessList));
        QVERIFY(!SqlDialect::supports(DbType::PostgreSql, SqlDialect::Feature::StructureEditing));
        QVERIFY(!SqlDialect::supports(DbType::Sqlite, SqlDialect::Feature::CreateDatabase));
        QVERIFY(SqlDialect::supports(DbType::MySql, SqlDialect::Feature::SqlDump));
        QCOMPARE(ConnectionConfig::defaultPort(DbType::PostgreSql), 5432);
        QCOMPARE(ConnectionConfig::defaultPort(DbType::MySql), 3306);
    }

    void sqlServerDialect()
    {
        constexpr DbType ms = DbType::SqlServer;
        QCOMPARE(SqlDialect::quoteIdent(ms, "a]b"), QString("[a]]b]"));
        QCOMPARE(SqlText::quoteIdent("x", ms), QString("[x]"));
        QCOMPARE(SqlDialect::qualified(ms, "dbo", "t"), QString("[dbo].[t]"));
        // A backslash is a backslash; every string is Unicode.
        QCOMPARE(SqlDialect::literal(ms, QString("it's\\")), QString("N'it''s\\'"));
        QCOMPARE(SqlDialect::literal(ms, QByteArray("\x01\xff", 2)), QString("0x01ff"));
        QCOMPARE(SqlDialect::literal(ms, QVariant()), QString("NULL"));
        QVERIFY(SqlDialect::use(ms, "app").isEmpty());
        QVERIFY(!SqlDialect::supports(ms, SqlDialect::Feature::SwitchDatabase));
        QVERIFY(SqlDialect::supports(ms, SqlDialect::Feature::ProcessList));
        QVERIFY(!SqlDialect::supports(ms, SqlDialect::Feature::StructureEditing));
        QCOMPARE(SqlDialect::begin(ms), QString("BEGIN TRANSACTION;"));
        QCOMPARE(SqlDialect::truncate(ms, "t", "app"), QString("TRUNCATE TABLE [app].[t];"));
        QCOMPARE(SqlDialect::renameTable(ms, "a", "b", "app"), QString("EXEC sp_rename N'[app].[a]', N'b';"));
        QCOMPARE(SqlDialect::duplicateTable(ms, "a", "b", "app"), QStringList{"SELECT * INTO [app].[b] FROM [app].[a];"});
        QCOMPARE(SqlDialect::selectFirst(ms, "[a].[t]", 5), QString("SELECT TOP (5) * FROM [a].[t];"));
        QCOMPARE(SqlDialect::selectFirst(DbType::MySql, "`t`", 5), QString("SELECT * FROM `t` LIMIT 5;"));
        QCOMPARE(SqlDialect::hitCount(ms, "[a].[t]", "x = 1", 9), QString("SELECT COUNT(*) FROM (SELECT TOP (9) 1 AS x FROM [a].[t] WHERE x = 1) AS hits;"));
        QCOMPARE(ConnectionConfig::defaultPort(ms), 1433);
        ConnectionConfig saved;
        saved.id = "id";
        saved.name = "n";
        saved.dbType = ms;
        saved.host = "h";
        const auto loaded = ConnectionConfig::fromJson(saved.toJson());
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->dbType, ms);

        // [ ] quotes a name, with ]] inside; a ; in it does not end the statement.
        QCOMPARE(SqlText::splitStatements("SELECT [a;b]]c] FROM t; SELECT 2", ms).size(), 2);
        QCOMPARE(SqlText::splitStatements("SELECT N'a;b'; SELECT 2", ms).size(), 2);

        FilterSql::SelectSpec spec;
        spec.database = "dbo";
        spec.table = "t";
        spec.type = ms;
        spec.orderBy = "id";
        spec.limit = 10;
        spec.offset = 20;
        QCOMPARE(FilterSql::select(spec), QString("SELECT * FROM [dbo].[t] ORDER BY [id] OFFSET 20 ROWS FETCH NEXT 10 ROWS ONLY;"));
        spec.orderBy.clear();
        QCOMPARE(FilterSql::select(spec),
                 QString("SELECT * FROM [dbo].[t] ORDER BY (SELECT NULL) OFFSET 20 ROWS FETCH NEXT 10 ROWS ONLY;"));
        spec.limit = 0;
        QCOMPARE(FilterSql::select(spec), QString("SELECT * FROM [dbo].[t];"));
        const auto where = [&](FilterOp op, const QString &value) {
            return FilterSql::predicate({true, FilterTarget::Column, "name", op, value}, {}, ms);
        };
        QCOMPARE(where(FilterOp::Contains, "a[1]_"),
                 QString("CAST([name] AS NVARCHAR(MAX)) COLLATE Latin1_General_100_CI_AS_SC LIKE N'%a\\[1]\\_%' ESCAPE '\\'"));
        QCOMPARE(where(FilterOp::ContainsCs, "x"),
                 QString("CAST([name] AS NVARCHAR(MAX)) COLLATE Latin1_General_100_CS_AS_SC LIKE N'%x%' ESCAPE '\\'"));

        const QList<ColumnInfo> columns{{"id", "t"}, {"v", "t"}};
        TableEditModel model;
        model.setTable({"dbo", "t", ms}, columns, {Row{1, QString("a")}}, {}, 0);
        model.setCell(0, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QString("b")});
        const QString update = model.pendingStatements().value(0);
        QVERIFY2(update.contains("%%physloc%% = (SELECT TOP 1 %%physloc%% FROM [dbo].[t] WHERE"), qPrintable(update));
    }

    void dialectSplitting()
    {
        // PostgreSQL: dollar quoting, double-quoted identifiers, '#' is no comment, backslash is literal.
        const QString pg = "CREATE FUNCTION f() RETURNS int AS $body$ SELECT 1; $body$ LANGUAGE sql;"
                           "SELECT \"a;b\", 'x\\'; SELECT $$;$$";
        const auto pgParts = SqlText::splitStatements(pg, DbType::PostgreSql);
        QCOMPARE(pgParts.size(), 3);
        QVERIFY(pgParts[0].text.endsWith("LANGUAGE sql"));
        QCOMPARE(pgParts[1].text, QString("SELECT \"a;b\", 'x\\'"));
        QCOMPARE(pgParts[2].text, QString("SELECT $$;$$"));
        QCOMPARE(SqlText::splitStatements("SELECT 1 # x; SELECT 2", DbType::MySql).size(), 1);
        QCOMPARE(SqlText::splitStatements("SELECT a#>'{x}' FROM t; SELECT 2", DbType::PostgreSql).size(), 2);

        // SQLite: a trigger body is one statement, CASE ... END inside it included.
        const QString lite = "CREATE TRIGGER t AFTER INSERT ON a BEGIN INSERT INTO b VALUES (CASE WHEN 1 THEN 2 END); "
                             "DELETE FROM c; END; SELECT [x;y] FROM a; BEGIN; COMMIT;";
        const auto liteParts = SqlText::splitStatements(lite, DbType::Sqlite);
        QCOMPARE(liteParts.size(), 4);
        QVERIFY(liteParts[0].text.endsWith("DELETE FROM c; END"));
        QCOMPARE(liteParts[1].text, QString("SELECT [x;y] FROM a"));
        QCOMPARE(liteParts[2].text, QString("BEGIN"));
        QCOMPARE(SqlText::statementAt("SELECT 1;\nSELECT $$a;b$$;", 14, DbType::PostgreSql).text, QString("SELECT $$a;b$$"));
    }

    void dialectFilters()
    {
        const QStringList cols{"name", "n"};
        const auto where = [&](DbType type, FilterOp op, const QString &value, FilterTarget target = FilterTarget::Column) {
            return FilterSql::whereClause({{true, target, "name", op, value}}, cols, type);
        };
        QCOMPARE(where(DbType::PostgreSql, FilterOp::Contains, "a_b"), QString("CAST(\"name\" AS TEXT) ILIKE E'%a\\\\_b%'"));
        QCOMPARE(where(DbType::PostgreSql, FilterOp::ContainsCs, "x"), QString("CAST(\"name\" AS TEXT) LIKE '%x%'"));
        QCOMPARE(where(DbType::Sqlite, FilterOp::Contains, "a_b"), QString("\"name\" LIKE '%a\\_b%' ESCAPE '\\'"));
        QVERIFY(where(DbType::Sqlite, FilterOp::StartsWithCs, "a*").contains("GLOB 'a[*]*'"));
        QCOMPARE(where(DbType::PostgreSql, FilterOp::Eq, "1"), QString("\"name\" = '1'"));

        FilterSql::SelectSpec spec;
        spec.database = "public";
        spec.table = "t";
        spec.type = DbType::PostgreSql;
        spec.orderBy = "id";
        spec.limit = 10;
        QCOMPARE(FilterSql::select(spec), QString("SELECT * FROM \"public\".\"t\" ORDER BY \"id\" LIMIT 10 OFFSET 0;"));
    }

    void dialectRowStatements()
    {
        const TableRef pg{"s", "t", DbType::PostgreSql};
        QCOMPARE(RowFormatter::format(RowFormat::Insert, {"a", "b"}, {Row{1, QString("x'y")}}, pg),
                 QString("INSERT INTO \"s\".\"t\" (\"a\", \"b\") VALUES ('1', 'x''y');"));

        QList<ColumnInfo> columns{{"id", "t"}, {"v", "t"}};
        TableEditModel model;
        model.setTable({"main", "t", DbType::Sqlite}, columns, {Row{1, QString("a")}}, {}, 0);
        model.setCell(0, 1, TableEditModel::Cell{TableEditModel::Cell::Kind::Value, QString("b")});
        const QString update = model.pendingStatements().value(0);
        QVERIFY2(update.contains("rowid = (SELECT rowid FROM \"main\".\"t\" WHERE"), qPrintable(update));
        QVERIFY2(!update.contains("LIMIT 1;"), qPrintable(update));

        TableEditModel inserts;
        inserts.setTable({"public", "t", DbType::PostgreSql}, columns, {}, {}, 0);
        inserts.addRow();
        QCOMPARE(inserts.pendingStatements().value(0), QString("INSERT INTO \"public\".\"t\" DEFAULT VALUES;"));
    }

    void splitStatements()
    {
        const QString sql = "SELECT ';' FROM t; -- c;\nUPDATE `x;y` SET a=1;/* ; */  ;SELECT 2";
        const auto parts = SqlText::splitStatements(sql);
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[0].text, QString("SELECT ';' FROM t"));
        QCOMPARE(parts[1].text, QString("-- c;\nUPDATE `x;y` SET a=1"));
        QCOMPARE(parts[2].text, QString("SELECT 2"));
    }

    // A paste can bring invisible characters along; alone they are not a statement.
    void splitStatementsIgnoresInvisibleCharacters()
    {
        for (DbType type : {DbType::MySql, DbType::PostgreSql, DbType::Sqlite}) {
            const QString sql = QString("SELECT 1;\n") + QChar(0) + QString("SELECT 2;") + QChar(0x200B) + "\n"
                                + QChar(0) + QChar(0xFEFF);
            const auto parts = SqlText::splitStatements(sql, type);
            QCOMPARE(parts.size(), 2);
            QCOMPARE(parts[0].text, QString("SELECT 1"));
            QCOMPARE(parts[1].text, QString("SELECT 2"));
        }
    }

    void statementAtCursor()
    {
        const QString sql = "SELECT 1;\nSELECT 2;\n";
        QCOMPARE(SqlText::statementAt(sql, 0).text, QString("SELECT 1"));
        QCOMPARE(SqlText::statementAt(sql, 12).text, QString("SELECT 2"));
        QCOMPARE(SqlText::statementAt(sql, sql.size()).text, QString("SELECT 2"));
    }

    void format()
    {
        QCOMPARE(SqlText::format("select id, name from users u left join orders o on o.uid = u.id where id > 1 order by id"),
                 QString("SELECT id, name\nFROM users u\nLEFT JOIN orders o ON o.uid = u.id\nWHERE id > 1\nORDER BY id"));
    }

    void formatIndentsSubqueriesByTheGivenUnit()
    {
        const QString sql = "select id from t where id in (select id from u where x = 1);select 2 from v";
        QCOMPARE(SqlText::format(sql, "  "),
                 QString("SELECT id\nFROM t\nWHERE id IN (\n  SELECT id\n  FROM u\n  WHERE x = 1);\n\nSELECT 2\nFROM v"));
        QCOMPARE(SqlText::format(sql, "\t"),
                 QString("SELECT id\nFROM t\nWHERE id IN (\n\tSELECT id\n\tFROM u\n\tWHERE x = 1);\n\nSELECT 2\nFROM v"));
        QCOMPARE(SqlText::format("select a from (select b from (select c from t) x) y", "        "),
                 QString("SELECT a\nFROM (\n        SELECT b\n        FROM (\n                SELECT c\n                FROM t) x) y"));
    }

    void compressCollapsesWhitespaceOutsideLiterals()
    {
        QCOMPARE(SqlText::compress("  SELECT   a,\n\t b\nFROM  t  WHERE name = 'x   y'  AND \"p  q\" = 1 \n"),
                 QString("SELECT a, b FROM t WHERE name = 'x   y' AND \"p  q\" = 1"));
        QCOMPARE(SqlText::compress("SELECT `my  col`,\n  'it''s  ok'\nFROM `a  b`"),
                 QString("SELECT `my  col`, 'it''s  ok' FROM `a  b`"));
        QCOMPARE(SqlText::compress("SELECT 'unterminated  "), QString("SELECT 'unterminated  "));
        QCOMPARE(SqlText::compress("SELECT /*! 50000  STRAIGHT_JOIN */ 1"), QString("SELECT /*! 50000  STRAIGHT_JOIN */ 1"));
    }

    void compressKeepsALineCommentFromSwallowingCode()
    {
        QCOMPARE(SqlText::compress("SELECT 1 -- note  here\nFROM t # tail */ x\nWHERE id = 1;\n"),
                 QString("SELECT 1 /* note  here */ FROM t /* tail * / x */ WHERE id = 1;"));
        QCOMPARE(SqlText::compress("SELECT 1 -- last"), QString("SELECT 1 /* last */"));
    }

    void filterPredicates()
    {
        const QStringList cols{"id", "status"};
        auto where = [&](FilterTarget target, const QString &col, FilterOp op, const QString &v) {
            return FilterSql::whereClause({FilterCondition{true, target, col, op, v}}, cols);
        };
        QCOMPARE(where(FilterTarget::Column, "status", FilterOp::Eq, "paid"), QString("`status` = 'paid'"));
        QCOMPARE(where(FilterTarget::Column, "id", FilterOp::In, "1, 2"), QString("`id` IN ('1', '2')"));
        QCOMPARE(where(FilterTarget::Column, "id", FilterOp::Between, "1, 9"), QString("`id` BETWEEN '1' AND '9'"));
        QCOMPARE(where(FilterTarget::Column, "id", FilterOp::IsNull, "ignored"), QString("`id` IS NULL"));
        QCOMPARE(where(FilterTarget::Column, "status", FilterOp::Contains, "5%"), QString("`status` LIKE '%5\\\\%%'"));
        QCOMPARE(where(FilterTarget::Column, "status", FilterOp::StartsWithCs, "Pa"), QString("`status` LIKE BINARY 'Pa%'"));
        QCOMPARE(where(FilterTarget::Column, "status", FilterOp::NotContains, "x"), QString("`status` NOT LIKE '%x%'"));
        QCOMPARE(where(FilterTarget::AnyColumn, {}, FilterOp::Eq, "1"), QString("(`id` = '1' OR `status` = '1')"));
        QCOMPARE(where(FilterTarget::RawSql, {}, FilterOp::Eq, " id > 3 "), QString("(id > 3)"));

        const QList<FilterCondition> two{{true, FilterTarget::Column, "id", FilterOp::Gt, "1"},
                                         {false, FilterTarget::Column, "id", FilterOp::Lt, "9"},
                                         {true, FilterTarget::Column, "status", FilterOp::Ne, "x"}};
        QCOMPARE(FilterSql::whereClause(two, cols), QString("`id` > '1' AND `status` <> 'x'"));
    }

    void filterSelect()
    {
        FilterSql::SelectSpec spec{"shop", "orders", "`status` = 'paid'", "id", 300, 0};
        QCOMPARE(FilterSql::select(spec),
                 QString("SELECT * FROM `shop`.`orders` WHERE `status` = 'paid' ORDER BY `id` LIMIT 300 OFFSET 0;"));
        FilterSql::SelectSpec sorted{"shop", "orders", {}, "total", 300, 300, true, "id"};
        QCOMPARE(FilterSql::select(sorted),
                 QString("SELECT * FROM `shop`.`orders` ORDER BY `total` DESC, `id` LIMIT 300 OFFSET 300;"));
    }

    void rowFormats()
    {
        const QStringList cols{"id", "name"};
        const QList<Row> rows{{QVariant("1"), QVariant("a,b")}, {QVariant("2"), QVariant()}};
        QCOMPARE(RowFormatter::format(RowFormat::Tsv, cols, rows), QString("1\ta,b\n2\tNULL"));
        QCOMPARE(RowFormatter::format(RowFormat::TsvWithHeader, cols, rows), QString("id\tname\n1\ta,b\n2\tNULL"));
        QCOMPARE(RowFormatter::format(RowFormat::Csv, cols, rows), QString("id,name\n1,\"a,b\"\n2,"));
        QCOMPARE(RowFormatter::format(RowFormat::Markdown, cols, rows.mid(0, 1)),
                 QString("| id | name |\n| --- | --- |\n| 1 | a,b |"));
        QCOMPARE(RowFormatter::format(RowFormat::Insert, cols, rows.mid(1), {"shop", "t"}),
                 QString("INSERT INTO `shop`.`t` (`id`, `name`) VALUES ('2', NULL);"));
        QCOMPARE(RowFormatter::format(RowFormat::Update, cols, rows.mid(0, 1), {"", "t"}, {"id"}),
                 QString("UPDATE `t` SET `name` = 'a,b' WHERE `id` = '1';"));
        QCOMPARE(RowFormatter::format(RowFormat::Json, cols, rows.mid(1)),
                 QString("[\n    {\n        \"id\": \"2\",\n        \"name\": null\n    }\n]"));
    }

    void editModelPendingStatements()
    {
        TableEditModel m;
        QList<ColumnInfo> cols{{"id", "t", true, false, true, true, true}, {"name", "t", false, false, false, false, false}};
        m.setTable({"shop", "t"}, cols, {{QVariant("1"), QVariant("a")}, {QVariant("2"), QVariant("b")}}, {"id"}, 0);
        QSignalSpy spy(&m, &TableEditModel::changesChanged);
        QVERIFY(!m.hasChanges());

        m.setData(m.index(0, 1), "z", Qt::EditRole);
        m.setCell(1, 1, {TableEditModel::Cell::Kind::Null, {}});
        m.duplicateRows({0});
        m.deleteRows({1});
        const int added = m.addRow();
        m.setData(m.index(added, 1), "new", Qt::EditRole);

        QCOMPARE(spy.count(), 1);
        QCOMPARE(m.pendingStatements(), QStringList({
            "DELETE FROM `shop`.`t` WHERE `id` = 2;",
            "UPDATE `shop`.`t` SET `name` = 'z' WHERE `id` = 1;",
            "INSERT INTO `shop`.`t` (`name`) VALUES ('z');",
            "INSERT INTO `shop`.`t` (`name`) VALUES ('new');",
        }));

        m.setData(m.index(0, 1), "a", Qt::EditRole);
        QCOMPARE(m.rowState(0), TableEditModel::RowState::Clean);

        m.discardChanges();
        QVERIFY(!m.hasChanges());
        QCOMPARE(m.rowCount(), 2);
        QCOMPARE(m.data(m.index(1, 1), Qt::DisplayRole).toString(), QString("b"));
    }

    void duplicateKeepsNaturalKey()
    {
        TableEditModel m;
        m.setTable({"", "country"}, {{"code", "country", false, false, true, false, true}, {"name"}},
                   {{QVariant("JP"), QVariant("Japan")}}, {"code"}, 0);
        m.duplicateRows({0});
        QCOMPARE(m.pendingStatements(), QStringList({"INSERT INTO `country` (`code`, `name`) VALUES ('JP', 'Japan');"}));
    }

    void editModelWithoutKeyUsesAllColumns()
    {
        TableEditModel m;
        m.setTable({"", "log"}, {{"a"}, {"b"}}, {{QVariant("1"), QVariant()}}, {}, 0);
        m.deleteRows({0});
        QCOMPARE(m.pendingStatements(), QStringList({"DELETE FROM `log` WHERE `a` = '1' AND `b` IS NULL LIMIT 1;"}));
    }

    void editModelNumericLiteralsAndEmpty()
    {
        TableEditModel m;
        // numeric id, text code: only the number is written bare; "1e" is not a number.
        m.setTable({"", "t"}, {{"id", "t", true}, {"code"}, {"n", "t", true}},
                   {{QVariant("19"), QVariant("007"), QVariant("1e")}}, {}, 0);
        QCOMPARE(m.data(m.index(0, 1), Qt::DisplayRole).toString(), QString("007"));
        m.setData(m.index(0, 1), "", Qt::EditRole);
        QCOMPARE(m.data(m.index(0, 1), Qt::DisplayRole).toString(), QString("EMPTY"));
        QCOMPARE(m.data(m.index(0, 1), Qt::EditRole).toString(), QString());
        QCOMPARE(m.pendingStatements(),
                 QStringList({"UPDATE `t` SET `code` = '' WHERE `id` = 19 AND `code` = '007' AND `n` = '1e' LIMIT 1;"}));
    }

    void duplicateConnection()
    {
        QTemporaryDir dir;
        ConnectionStore store(dir.filePath("connections.json"));
        ConnectionConfig c;
        c.name = "Prod";
        c.group = "Work";
        c.label = EnvLabel::Production;
        c.port = 3307;
        c.password = "pw";
        c.ssh.enabled = true;
        c.ssh.host = "bastion";
        QVERIFY(store.upsert(c));
        const QString original = store.connections().first().id;

        const auto copy = store.duplicate(original);
        QVERIFY(copy);
        QVERIFY(copy->id != original);
        QCOMPARE(copy->name, QString("Prod (コピー)"));
        QCOMPARE(copy->group, QString("Work"));
        QCOMPARE(copy->label, EnvLabel::Production);
        QCOMPARE(copy->port, 3307);
        QCOMPARE(copy->password, QString());
        QCOMPARE(store.withSecrets(copy->id)->password, QString("pw"));
        QCOMPARE(copy->ssh.host, QString("bastion"));
        QCOMPARE(store.connections().size(), 2);
        QCOMPARE(store.connections().at(1).id, copy->id);

        QCOMPARE(store.duplicate(original)->name, QString("Prod (コピー 2)"));
        QCOMPARE(store.duplicate(original)->name, QString("Prod (コピー 3)"));
        QString error;
        QVERIFY(!store.duplicate("missing", &error));
        QCOMPARE(error, QString("接続が見つかりません。"));
    }

    void moveConnectionsAndGroups()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        ConnectionStore store(path);
        auto add = [&](const QString &name, const QString &group) {
            ConnectionConfig c;
            c.name = name;
            c.group = group;
            QVERIFY(store.upsert(c));
        };
        add("a1", "A");
        add("a2", "A");
        add("b1", "B");
        add("loose", "");
        auto id = [&](const QString &name) {
            for (const auto &c : store.connections())
                if (c.name == name)
                    return c.id;
            return QString();
        };
        auto order = [&](const QString &group) {
            QStringList names;
            for (const auto &c : store.connections())
                if (c.group == group)
                    names << c.name;
            return names;
        };
        QSignalSpy changed(&store, &ConnectionStore::changed);

        QVERIFY(store.moveConnection(id("a2"), "A", id("a1")));
        QCOMPARE(order("A"), QStringList({"a2", "a1"}));

        QVERIFY(store.moveConnection(id("a2"), "B", QString()));
        QCOMPARE(order("A"), QStringList({"a1"}));
        QCOMPARE(order("B"), QStringList({"b1", "a2"}));

        QVERIFY(store.moveConnection(id("loose"), "B", id("b1")));
        QCOMPARE(order("B"), QStringList({"loose", "b1", "a2"}));
        QCOMPARE(order(""), QStringList());

        QVERIFY(store.moveConnection(id("b1"), "", QString()));
        QCOMPARE(order(""), QStringList({"b1"}));
        QCOMPARE(store.groups(), QStringList({"A", "B", ""}));

        QVERIFY(store.moveGroup("B", "A"));
        QCOMPARE(store.groups(), QStringList({"B", "A", ""}));
        QVERIFY(store.moveGroup("B", QString()));
        QCOMPARE(store.groups(), QStringList({"A", "B", ""}));
        QVERIFY(!store.moveGroup("", "A"));
        QCOMPARE(changed.count(), 6);

        ConnectionStore reloaded(path);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.groups(), QStringList({"A", "B", ""}));
        QStringList names;
        for (const auto &c : reloaded.connections())
            if (c.group == "B")
                names << c.name;
        QCOMPARE(names, QStringList({"loose", "a2"}));
    }

    void renameGroup()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        ConnectionStore store(path);
        ConnectionConfig a;
        a.name = "A";
        a.group = "Local";
        ConnectionConfig b;
        b.name = "B";
        b.group = "Local";
        ConnectionConfig loose;
        loose.name = "Loose";
        QVERIFY(store.upsert(a));
        QVERIFY(store.upsert(b));
        QVERIFY(store.upsert(loose));
        QVERIFY(store.addGroup("Spique"));
        QSignalSpy changed(&store, &ConnectionStore::changed);

        QVERIFY(store.renameGroup("Local", "  開発  "));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(store.groups(), QStringList({"開発", "Spique", ""}));
        QCOMPARE(store.connections().at(0).group, QString("開発"));
        QCOMPARE(store.connections().at(1).group, QString("開発"));

        QString error;
        QVERIFY(!store.renameGroup("開発", "Spique", &error));
        QCOMPARE(error, QString("「Spique」というグループはすでにあります。"));
        QVERIFY(!store.renameGroup("開発", "   ", &error));
        QCOMPARE(error, QString("グループ名を入力してください。"));
        QCOMPARE(changed.count(), 1);

        QVERIFY(store.renameGroup("", "Misc"));
        QCOMPARE(store.connections().at(2).group, QString("Misc"));
        QCOMPARE(store.groups(), QStringList({"開発", "Spique", "Misc"}));

        ConnectionStore reloaded(path);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.groups(), QStringList({"開発", "Spique", "Misc"}));
    }

    void connectionStoreRoundTrip()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        {
            ConnectionStore store(path);
            ConnectionConfig c;
            c.name = "MySQL8";
            c.group = "Local";
            c.label = EnvLabel::Production;
            c.port = 13306;
            c.password = "secret";
            c.ssl.mode = SslMode::VerifyCa;
            c.ssh.enabled = true;
            c.ssh.host = "bastion";
            QVERIFY(store.upsert(c));
            QVERIFY(store.addGroup("Spique"));
        }
        ConnectionStore loaded(path);
        QVERIFY(loaded.load());
        QCOMPARE(loaded.groups(), QStringList({"Local", "Spique"}));
        QCOMPARE(loaded.connections().size(), 1);
        const ConnectionConfig &c = loaded.connections().first();
        QVERIFY(!c.id.isEmpty());
        QCOMPARE(c.label, EnvLabel::Production);
        QCOMPARE(c.port, 13306);
        QCOMPARE(c.password, QString());
        QCOMPARE(loaded.withSecrets(c.id)->password, QString("secret"));
        QVERIFY(fileText(path).contains("\"password\": \"secret\""));
        QCOMPARE(c.ssl.mode, SslMode::VerifyCa);
        QCOMPARE(c.ssh.host, QString("bastion"));
#ifndef Q_OS_WIN
        QCOMPARE(QFile::permissions(path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
#endif
    }

    void structureParsesShowCreateTable()
    {
        const TableStructure s = usersStructure();
        QCOMPARE(s.columns.size(), 6);
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[0]), QString("`id` BIGINT UNSIGNED NOT NULL AUTO_INCREMENT"));
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[1]),
                 QString("`name` VARCHAR(50) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL DEFAULT 'it\\'s'"));
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[2]), QString("`email` VARCHAR(100) NULL DEFAULT NULL"));
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[3]),
                 QString("`created` DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3)"));
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[4]),
                 QString("`score` INT GENERATED ALWAYS AS ((`id` * 2)) VIRTUAL NULL INVISIBLE COMMENT 'gen'"));
        QCOMPARE(TableStructureSql::columnDefinition(s.columns[5]), QString("`note` TEXT NULL DEFAULT NULL"));
        QCOMPARE(s.columns[0].typeText(), QString("bigint unsigned"));
        QCOMPARE(s.columns[0].extraText(), QString("auto_increment"));
        QCOMPARE(s.columns[3].extraText(), QString("on update CURRENT_TIMESTAMP(3)"));
        QCOMPARE(s.columns[1].defaultValue.userText(), QString("it's"));

        QCOMPARE(s.indexes.size(), 3);
        QCOMPARE(TableStructureSql::indexDefinition(s.indexes[0]), QString("PRIMARY KEY (`id`)"));
        QCOMPARE(TableStructureSql::indexDefinition(s.indexes[1]),
                 QString("UNIQUE INDEX `uq_email` (`email`(20) DESC, `name`)"));
        QCOMPARE(TableStructureSql::indexDefinition(s.indexes[2]),
                 QString("INDEX `idx_name` (`name`) COMMENT 'ic' INVISIBLE"));
        QCOMPARE(s.primaryKey(), QStringList({"id"}));
        QCOMPARE(s.foreignKeys.size(), 1);
        QCOMPARE(s.foreignKeys[0].name, QString("fk_x"));
        QCOMPARE(s.foreignKeys[0].columns, QStringList({"id"}));
        QCOMPARE(s.foreignKeys[0].references, QString("`other` (`id`) ON DELETE CASCADE"));

        TableStructure view;
        QVERIFY(!TableStructureSql::parseCreateTable("CREATE ALGORITHM=UNDEFINED VIEW `v` AS select 1", &view));
    }

    void columnDefaultUserText_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("shown");
        QTest::newRow("none") << "" << int(ColumnDefault::Kind::None) << "" << "";
        QTest::newRow("null") << "null" << int(ColumnDefault::Kind::Null) << "" << "NULL";
        QTest::newRow("bare literal") << "abc" << int(ColumnDefault::Kind::Literal) << "abc" << "abc";
        QTest::newRow("number") << "0" << int(ColumnDefault::Kind::Literal) << "0" << "0";
        QTest::newRow("empty string") << "''" << int(ColumnDefault::Kind::Literal) << "" << "''";
        QTest::newRow("the string NULL") << "'NULL'" << int(ColumnDefault::Kind::Literal) << "NULL" << "'NULL'";
        QTest::newRow("quoted") << "'it''s'" << int(ColumnDefault::Kind::Literal) << "it's" << "it's";
        QTest::newRow("now") << "CURRENT_TIMESTAMP(3)" << int(ColumnDefault::Kind::Expression) << "CURRENT_TIMESTAMP(3)"
                             << "CURRENT_TIMESTAMP(3)";
        QTest::newRow("expression") << "(uuid())" << int(ColumnDefault::Kind::Expression) << "(uuid())" << "(uuid())";
        QTest::newRow("bits") << "b'101'" << int(ColumnDefault::Kind::Expression) << "b'101'" << "b'101'";
        QTest::newRow("quoted expression text") << "'(x)'" << int(ColumnDefault::Kind::Literal) << "(x)" << "'(x)'";
    }

    void columnDefaultUserText()
    {
        QFETCH(QString, typed);
        QFETCH(int, kind);
        QFETCH(QString, text);
        QFETCH(QString, shown);
        const ColumnDefault d = ColumnDefault::fromUserText(typed);
        QCOMPARE(int(d.kind), kind);
        QCOMPARE(d.text, text);
        QCOMPARE(d.userText(), shown);
    }

    void alterTableForColumnEdits()
    {
        const TableStructure base = usersStructure();
        const auto alter = [&](const StagedStructure &staged) {
            return TableStructureSql::alterTable("shop", "users", base, staged);
        };
        const QString head = "ALTER TABLE `shop`.`users`\n  ";
        const StagedStructure clean = StagedStructure::from(base);
        QCOMPARE(alter(clean), QString());

        StagedStructure s = clean;
        s.renameColumn(2, "mail");
        QCOMPARE(alter(s), head + "RENAME COLUMN `email` TO `mail`;");
        s.renameColumn(2, "email");
        QCOMPARE(alter(s), QString());

        s = clean;
        s.columns[5].def.type = "VarChar(255)";
        QCOMPARE(alter(s), head + "MODIFY COLUMN `note` VARCHAR(255) NULL DEFAULT NULL;");
        s.columns[5].def.type = "TEXT";
        QCOMPARE(alter(s), QString());
        s.columns[5].def.type = "int unsigned";
        s.renameColumn(5, "memo");
        QCOMPARE(alter(s), head + "CHANGE COLUMN `note` `memo` INT UNSIGNED NULL DEFAULT NULL;");

        s = clean;
        s.columns[2].def.nullable = false;
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NOT NULL;");
        s = clean;
        s.columns[2].def.defaultValue = ColumnDefault::fromUserText("none");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NULL DEFAULT 'none';");
        s.columns[2].def.defaultValue = ColumnDefault::fromUserText("'NULL'");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NULL DEFAULT 'NULL';");
        s.columns[2].def.defaultValue = ColumnDefault::fromUserText("''");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NULL DEFAULT '';");
        s.columns[2].def.defaultValue = ColumnDefault::fromUserText("(uuid())");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NULL DEFAULT (uuid());");
        // A nullable column without a default is the same column as one with DEFAULT NULL.
        s.columns[2].def.defaultValue = ColumnDefault::fromUserText("");
        QCOMPARE(alter(s), QString());
        s = clean;
        s.columns[1].def.defaultValue = ColumnDefault::fromUserText("");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `name` VARCHAR(50) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL;");
        s = clean;
        s.columns[3].def.defaultValue = ColumnDefault::fromUserText("CURRENT_TIMESTAMP");
        s.columns[3].def.setExtraText("");
        QCOMPARE(alter(s), head + "MODIFY COLUMN `created` DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP;");

        ColumnDef added;
        added.name = "age";
        added.type = "tinyint unsigned";
        added.nullable = false;
        added.defaultValue = ColumnDefault::fromUserText("0");
        const QString addAge = "ADD COLUMN `age` TINYINT UNSIGNED NOT NULL DEFAULT '0'";
        s = clean;
        s.columns.append(StagedColumn{QString(), added, false});
        QCOMPARE(alter(s), head + addAge + ";");
        s = clean;
        s.columns.insert(2, StagedColumn{QString(), added, false});
        QCOMPARE(alter(s), head + addAge + " AFTER `name`;");
        s = clean;
        s.columns.prepend(StagedColumn{QString(), added, false});
        QCOMPARE(alter(s), head + addAge + " FIRST;");

        s = clean;
        s.columns[5].dropped = true;
        QCOMPARE(alter(s), head + "DROP COLUMN `note`;");
        QCOMPARE(TableStructureSql::changes(base, s).droppedColumns, QStringList({"note"}));
        // MySQL would silently take a dropped column out of its indexes; the statement says so.
        s = clean;
        s.columns[1].dropped = true;
        QCOMPARE(alter(s), head + "DROP INDEX `uq_email`,\n  DROP INDEX `idx_name`,\n  DROP COLUMN `name`,\n"
                                  "  ADD UNIQUE INDEX `uq_email` (`email`(20) DESC);");
        QCOMPARE(TableStructureSql::changes(base, s).droppedIndexes, QStringList({"idx_name"}));

        s = clean;
        s.columns.move(5, 1);
        QCOMPARE(alter(s), head + "MODIFY COLUMN `note` TEXT NULL DEFAULT NULL AFTER `id`;");
        s = clean;
        s.columns.move(2, 0);
        QCOMPARE(alter(s), head + "MODIFY COLUMN `email` VARCHAR(100) NULL DEFAULT NULL FIRST;");
        s.columns.move(0, 2);
        QCOMPARE(alter(s), QString());
        s = clean;
        s.columns.move(0, 5);
        QCOMPARE(alter(s), head + "MODIFY COLUMN `id` BIGINT UNSIGNED NOT NULL AUTO_INCREMENT AFTER `note`;");

        ColumnDef odd;
        odd.name = "we`ird";
        odd.type = "enum('A','it''s')";
        odd.comment = "it's a \\ \"q\"";
        s = clean;
        s.columns.append(StagedColumn{QString(), odd, false});
        QCOMPARE(alter(s), head + "ADD COLUMN `we``ird` ENUM('A','it''s') NULL DEFAULT NULL COMMENT 'it\\'s a \\\\ \"q\"';");
    }

    void alterTableForIndexEditsAndMixedChanges()
    {
        const TableStructure base = usersStructure();
        const auto alter = [&](const StagedStructure &staged) {
            return TableStructureSql::alterTable("shop", "users", base, staged);
        };
        const QString head = "ALTER TABLE `shop`.`users`\n  ";
        const StagedStructure clean = StagedStructure::from(base);

        StagedStructure s = clean;
        IndexDef fulltext;
        fulltext.name = "ft_note";
        fulltext.kind = IndexDef::Kind::Fulltext;
        fulltext.columns = {IndexColumn{"note", 0, false, {}}};
        s.indexes.append(StagedIndex{QString(), fulltext, false});
        QCOMPARE(alter(s), head + "ADD FULLTEXT INDEX `ft_note` (`note`);");

        s = clean;
        s.indexes[2].dropped = true;
        QCOMPARE(alter(s), head + "DROP INDEX `idx_name`;");
        QCOMPARE(TableStructureSql::changes(base, s).droppedIndexes, QStringList({"idx_name"}));

        s = clean;
        s.indexes[2].def.columns.append(IndexColumn{"email", 10, false, {}});
        QCOMPARE(alter(s), head + "DROP INDEX `idx_name`,\n  ADD INDEX `idx_name` (`name`, `email`(10)) COMMENT 'ic' INVISIBLE;");
        QCOMPARE(TableStructureSql::changes(base, s).droppedIndexes, QStringList());
        s.indexes[2].def.columns.removeLast();
        QCOMPARE(alter(s), QString());

        s = clean;
        s.indexes[2].def.name = "by_name";
        QCOMPARE(alter(s), head + "RENAME INDEX `idx_name` TO `by_name`;");

        s = clean;
        s.indexes[0].def.columns.append(IndexColumn{"name", 0, false, {}});
        QCOMPARE(alter(s), head + "DROP PRIMARY KEY,\n  ADD PRIMARY KEY (`id`, `name`);");

        s = clean;
        s.indexes[2].dropped = true;
        s.columns[5].dropped = true;
        s.renameColumn(2, "mail");
        s.columns[2].def.nullable = false;
        ColumnDef age;
        age.name = "age";
        age.type = "tinyint unsigned";
        s.columns.insert(2, StagedColumn{QString(), age, false});
        IndexDef byAge;
        byAge.name = "idx_age";
        byAge.columns = {IndexColumn{"age", 0, false, {}}};
        s.indexes.append(StagedIndex{QString(), byAge, false});
        QCOMPARE(alter(s), head + "DROP INDEX `idx_name`,\n"
                                  "  DROP COLUMN `note`,\n"
                                  "  CHANGE COLUMN `email` `mail` VARCHAR(100) NOT NULL,\n"
                                  "  ADD COLUMN `age` TINYINT UNSIGNED NULL DEFAULT NULL AFTER `name`,\n"
                                  "  ADD INDEX `idx_age` (`age`);");
        const StructureChanges changes = TableStructureSql::changes(base, s);
        QCOMPARE(changes.pendingCount(), 5);
        QCOMPARE(changes.columns, QList<EditState>({EditState::Clean, EditState::Clean, EditState::Inserted,
                                                    EditState::Modified, EditState::Clean, EditState::Clean,
                                                    EditState::Deleted}));
    }

    void dataEditsUndoAndRedo()
    {
        TableEditModel m;
        const auto load = [&] {
            m.setTable({"shop", "t"}, {{"id", "t", true, false, true, true, true}, {"name", "t"}},
                       {{QVariant("1"), QVariant("a")}, {QVariant("2"), QVariant("b")}}, {"id"}, 0);
        };
        load();
        QVERIFY(!m.canUndo());

        m.setData(m.index(0, 1), "x", Qt::EditRole);
        QVERIFY(m.canUndo());
        m.undo();
        QCOMPARE(m.pendingStatements(), QStringList());
        QVERIFY(!m.hasChanges());
        QCOMPARE(m.data(m.index(0, 1), Qt::DisplayRole).toString(), QString("a"));
        QVERIFY(!m.canUndo());
        QVERIFY(m.canRedo());

        m.redo();
        m.setData(m.index(1, 1), "y", Qt::EditRole);
        QVERIFY(!m.canRedo());
        m.undo();
        QCOMPARE(m.pendingStatements(), QStringList({"UPDATE `shop`.`t` SET `name` = 'x' WHERE `id` = 1;"}));
        m.redo();
        QCOMPARE(m.pendingStatements(), QStringList({"UPDATE `shop`.`t` SET `name` = 'x' WHERE `id` = 1;",
                                                     "UPDATE `shop`.`t` SET `name` = 'y' WHERE `id` = 2;"}));
        m.undo();
        m.undo();
        QCOMPARE(m.pendingStatements(), QStringList());

        m.deleteRows({0, 1});
        QCOMPARE(m.pendingStatements().size(), 2);
        m.undo();
        QCOMPARE(m.pendingStatements(), QStringList());
        QCOMPARE(m.rowState(0), TableEditModel::RowState::Clean);

        m.addRow();
        m.duplicateRows({0});
        QCOMPARE(m.rowCount(), 4);
        m.undo();
        QCOMPARE(m.rowCount(), 3);
        m.undo();
        QCOMPARE(m.rowCount(), 2);
        QCOMPARE(m.pendingStatements(), QStringList());

        m.setCell(0, 1, {TableEditModel::Cell::Kind::Null, {}});
        m.undo();
        QCOMPARE(m.data(m.index(0, 1), Qt::DisplayRole).toString(), QString("a"));

        // After a commit the rows are loaded again; nothing committed can be undone.
        m.setData(m.index(0, 1), "x", Qt::EditRole);
        load();
        QVERIFY(!m.canUndo());
        m.undo();
        QCOMPARE(m.data(m.index(0, 1), Qt::DisplayRole).toString(), QString("a"));
        QCOMPARE(m.pendingStatements(), QStringList());

        m.setData(m.index(0, 1), "x", Qt::EditRole);
        m.discardChanges();
        QVERIFY(!m.canUndo());
        QVERIFY(!m.canRedo());
    }

    void structureGridEditsStageUndoAndRedo()
    {
        StructureEditModel m;
        m.setStructure({"shop", "users"}, usersStructure());
        QAbstractItemModel *grid = m.columnsModel();
        const QString head = "ALTER TABLE `shop`.`users`\n  ";
        const auto cell = [&](int row, int field) { return grid->index(row, field); };
        QCOMPARE(grid->rowCount(), 6);
        QCOMPARE(cell(0, StructureEditModel::Type).data().toString(), QString("bigint unsigned"));
        QCOMPARE(cell(0, StructureEditModel::Extra).data().toString(), QString("auto_increment"));
        QCOMPARE(cell(0, StructureEditModel::Charset).data().toString(), QString("NULL"));
        QCOMPARE(cell(0, StructureEditModel::ForeignKey).data().toString(), QString("`other` (`id`) ON DELETE CASCADE"));
        QCOMPARE(cell(2, StructureEditModel::Default).data().toString(), QString("NULL"));
        QVERIFY(!(cell(0, StructureEditModel::Charset).flags() & Qt::ItemIsEditable));
        QVERIFY(!(cell(4, StructureEditModel::Default).flags() & Qt::ItemIsEditable));

        QVERIFY(grid->setData(cell(2, StructureEditModel::Name), "mail", Qt::EditRole));
        QCOMPARE(m.alterSql(), head + "RENAME COLUMN `email` TO `mail`;");
        QCOMPARE(m.pendingCount(), 1);
        QCOMPARE(cell(2, 0).data(TableEditModel::RowStateRole).toInt(),
                 int(TableEditModel::RowState::Modified));
        QVERIFY(cell(2, StructureEditModel::Name).data(TableEditModel::CellDirtyRole).toBool());
        QVERIFY(!cell(2, StructureEditModel::Type).data(TableEditModel::CellDirtyRole).toBool());
        QCOMPARE(m.indexesModel()->index(1, StructureEditModel::IndexColumns).data().toString(),
                 QString("`mail`(20) DESC, `name`"));
        m.undo();
        QCOMPARE(m.alterSql(), QString());
        QCOMPARE(m.pendingCount(), 0);
        QVERIFY(!m.hasChanges());
        m.redo();
        QCOMPARE(m.alterSql(), head + "RENAME COLUMN `email` TO `mail`;");

        QVERIFY(grid->setData(cell(2, StructureEditModel::Nullable), "NO", Qt::EditRole));
        QVERIFY(grid->setData(cell(5, StructureEditModel::Type), "INT UNSIGNED", Qt::EditRole));
        QVERIFY(grid->setData(cell(5, StructureEditModel::Default), "0", Qt::EditRole));
        QVERIFY(grid->setData(cell(1, StructureEditModel::Collation), "utf8mb4_bin", Qt::EditRole));
        QVERIFY(grid->setData(cell(3, StructureEditModel::Extra), "", Qt::EditRole));
        QCOMPARE(m.alterSql(),
                 head + "MODIFY COLUMN `name` VARCHAR(50) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL DEFAULT 'it\\'s',\n"
                        "  CHANGE COLUMN `email` `mail` VARCHAR(100) NOT NULL,\n"
                        "  MODIFY COLUMN `created` DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),\n"
                        "  MODIFY COLUMN `note` INT UNSIGNED NULL DEFAULT '0';");
        QCOMPARE(m.pendingCount(), 4);
        m.discardChanges();
        QCOMPARE(m.alterSql(), QString());
        QVERIFY(!m.canUndo());

        const int added = m.addColumn();
        QCOMPARE(added, 6);
        QCOMPARE(m.alterSql(), head + "ADD COLUMN `new_column` VARCHAR(255) NULL DEFAULT NULL;");
        m.undo();
        QCOMPARE(grid->rowCount(), 6);
        QCOMPARE(m.alterSql(), QString());

        m.setColumnsDropped({5}, true);
        QCOMPARE(m.alterSql(), head + "DROP COLUMN `note`;");
        QCOMPARE(grid->rowCount(), 6);
        QVERIFY(!(cell(5, StructureEditModel::Name).flags() & Qt::ItemIsEditable));
        m.undo();
        QCOMPARE(m.alterSql(), QString());

        QCOMPARE(m.moveColumn(5, -1), 4);
        QCOMPARE(m.alterSql(), head + "MODIFY COLUMN `score` INT GENERATED ALWAYS AS ((`id` * 2)) VIRTUAL NULL INVISIBLE COMMENT 'gen'"
                                     " AFTER `note`;");
        QVERIFY(cell(5, StructureEditModel::Position).data(TableEditModel::CellDirtyRole).toBool());
        m.undo();
        QCOMPARE(m.alterSql(), QString());
        QCOMPARE(m.moveColumn(0, -1), 0);
        QVERIFY(!m.canUndo());

        // A new column that is dropped again was never there.
        m.setColumnsDropped({m.addColumn()}, true);
        QCOMPARE(grid->rowCount(), 6);
        QCOMPARE(m.alterSql(), QString());

        // Views are shown without accepting edits.
        m.setStructure({"shop", "v"}, usersStructure(), false);
        QVERIFY(!grid->setData(cell(2, StructureEditModel::Name), "x", Qt::EditRole));
        QCOMPARE(m.addColumn(), -1);
        QCOMPARE(m.alterSql(), QString());
    }

    void renameKeepsPasswords()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        ConnectionStore store(path);
        const QStringList ids = addSecretFixture(store);
        QVERIFY(store.rename(ids.at(0), "renamed"));
        ConnectionStore reloaded(path);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.find(ids.at(0))->name, QString("renamed"));
        QCOMPARE(reloaded.withSecrets(ids.at(0))->password, QString("db-pw-1"));
        QCOMPARE(reloaded.withSecrets(ids.at(0))->ssh.password, QString("ssh-pw-1"));
    }

    void moveSecretsToCredentialStoreAndBack()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        MemorySecretStore os;
        ConnectionStore store(path);
        store.setCredentialStore(&os, SecretLocation::File);
        const QStringList ids = addSecretFixture(store);
        QCOMPARE(ids.size(), 3);
        QCOMPARE(os.size(), 0);

        int persisted = 0;
        QString error;
        QVERIFY2(store.moveSecrets(SecretLocation::CredentialStore, [&] { ++persisted; }, &error), qPrintable(error));
        QCOMPARE(persisted, 1);
        QCOMPARE(store.secretLocation(), SecretLocation::CredentialStore);
        QCOMPARE(os.size(), 2);
        QCOMPARE(os.value(ids.at(0)).db, QString("db-pw-1"));
        QCOMPARE(os.value(ids.at(0)).ssh, QString("ssh-pw-1"));
        QCOMPARE(os.value(ids.at(1)).db, QString("db-pw-2"));
        QVERIFY(!fileText(path).contains("pw-"));
        QVERIFY(!store.hasLeftoverFileSecrets());

        // A fresh start reads one entry per connection, once.
        ConnectionStore restarted(path);
        restarted.setCredentialStore(&os, SecretLocation::CredentialStore);
        QVERIFY(restarted.load());
        const int readsBefore = os.reads;
        QCOMPARE(restarted.withSecrets(ids.at(0))->password, QString("db-pw-1"));
        QCOMPARE(restarted.withSecrets(ids.at(0))->ssh.password, QString("ssh-pw-1"));
        QCOMPARE(os.reads - readsBefore, 1);

        // Duplicating copies the entry, deleting removes it.
        const auto copy = restarted.duplicate(ids.at(1));
        QVERIFY(copy);
        QCOMPARE(os.value(copy->id).db, QString("db-pw-2"));
        QVERIFY(restarted.remove(copy->id));
        QCOMPARE(os.value(copy->id).db, QString());
        QCOMPARE(os.size(), 2);

        QVERIFY2(restarted.moveSecrets(SecretLocation::File, [&] { ++persisted; }, &error), qPrintable(error));
        QCOMPARE(persisted, 2);
        QCOMPARE(restarted.secretLocation(), SecretLocation::File);
        QCOMPARE(os.size(), 0);
        ConnectionStore plain(path);
        QVERIFY(plain.load());
        QCOMPARE(plain.withSecrets(ids.at(0))->password, QString("db-pw-1"));
        QCOMPARE(plain.withSecrets(ids.at(0))->ssh.password, QString("ssh-pw-1"));
        QCOMPARE(plain.withSecrets(ids.at(1))->password, QString("db-pw-2"));
        QCOMPARE(plain.withSecrets(ids.at(2))->password, QString());
    }

    void interruptedMoveConvergesOnRetry()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        MemorySecretStore os;
        ConnectionStore store(path);
        store.setCredentialStore(&os, SecretLocation::File);
        const QStringList ids = addSecretFixture(store);

        // Stopped while copying: the second password never reaches the credential store.
        os.writesUntilFailure = 1;
        int persisted = 0;
        QString error;
        QVERIFY(!store.moveSecrets(SecretLocation::CredentialStore, [&] { ++persisted; }, &error));
        QCOMPARE(error, QString("「dbOnly」のパスワードを移せません: write failed"));
        QCOMPARE(persisted, 0);
        QCOMPARE(store.secretLocation(), SecretLocation::File);
        QCOMPARE(store.withSecrets(ids.at(0))->password, QString("db-pw-1"));
        QCOMPARE(store.withSecrets(ids.at(1))->password, QString("db-pw-2"));
        QVERIFY(fileText(path).contains("db-pw-1") && fileText(path).contains("db-pw-2"));

        os.writesUntilFailure = -1;
        QVERIFY2(store.moveSecrets(SecretLocation::CredentialStore, [&] { ++persisted; }, &error), qPrintable(error));
        QCOMPARE(persisted, 1);
        QCOMPARE(os.size(), 2);
        QCOMPARE(os.value(ids.at(1)).db, QString("db-pw-2"));
        QVERIFY(!fileText(path).contains("pw-"));

        // Stopped while deleting the old copies on the way back: the file is already in use.
        os.failRemove = true;
        QVERIFY(!store.moveSecrets(SecretLocation::File, [&] { ++persisted; }, &error));
        QCOMPARE(persisted, 2);
        QCOMPARE(store.secretLocation(), SecretLocation::File);
        QCOMPARE(store.withSecrets(ids.at(0))->ssh.password, QString("ssh-pw-1"));
        QCOMPARE(os.size(), 2);

        // The password changes before the retry; the stale copy must not win.
        auto edited = *store.withSecrets(ids.at(0));
        edited.password = "db-pw-new";
        QVERIFY(store.upsert(edited));
        os.failRemove = false;
        QVERIFY2(store.moveSecrets(SecretLocation::File, [&] { ++persisted; }, &error), qPrintable(error));
        QCOMPARE(os.size(), 0);
        ConnectionStore reloaded(path);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.withSecrets(ids.at(0))->password, QString("db-pw-new"));
        QCOMPARE(reloaded.withSecrets(ids.at(1))->password, QString("db-pw-2"));
    }

    void leftoverFileSecretsAreFinishedOnTheNextRun()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        QStringList ids;
        {
            ConnectionStore plain(path);
            ids = addSecretFixture(plain);
        }
        // The app stopped after switching to the credential store and before cleaning the file;
        // the first password was changed afterwards.
        MemorySecretStore os;
        QVERIFY(os.write(ids.at(0), {"db-pw-new", "ssh-pw-1"}, nullptr));
        QVERIFY(os.write(ids.at(1), {"db-pw-2", QString()}, nullptr));
        ConnectionStore store(path);
        store.setCredentialStore(&os, SecretLocation::CredentialStore);
        QVERIFY(store.load());
        QVERIFY(store.hasLeftoverFileSecrets());
        QCOMPARE(store.withSecrets(ids.at(0))->password, QString("db-pw-new"));

        QString error;
        QVERIFY2(store.moveSecrets(SecretLocation::CredentialStore, {}, &error), qPrintable(error));
        QVERIFY(!store.hasLeftoverFileSecrets());
        QVERIFY(!fileText(path).contains("pw-"));
        QCOMPARE(os.value(ids.at(0)).db, QString("db-pw-new"));
        QCOMPARE(os.value(ids.at(1)).db, QString("db-pw-2"));
    }

    void unavailableCredentialStoreLeavesEverythingInPlace()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("connections.json");
        MemorySecretStore os;
        os.unavailable = "no secret service";
        ConnectionStore store(path);
        store.setCredentialStore(&os, SecretLocation::File);
        const QStringList ids = addSecretFixture(store);
        const QString before = fileText(path);

        int persisted = 0;
        QString error;
        QVERIFY(!store.moveSecrets(SecretLocation::CredentialStore, [&] { ++persisted; }, &error));
        QCOMPARE(error, QString("no secret service"));
        QCOMPARE(persisted, 0);
        QCOMPARE(store.secretLocation(), SecretLocation::File);
        QCOMPARE(fileText(path), before);
        QCOMPARE(store.withSecrets(ids.at(0))->password, QString("db-pw-1"));

        // Without any credential store the request is refused the same way.
        ConnectionStore fileOnly(path);
        QVERIFY(fileOnly.load());
        QVERIFY(!fileOnly.moveSecrets(SecretLocation::CredentialStore, [&] { ++persisted; }, &error));
        QCOMPARE(error, QString("OS の資格情報ストアを利用できません。"));
        QCOMPARE(persisted, 0);
    }

    void formatLeavesColumnsNamedLikeFunctions()
    {
        QCOMPARE(SqlText::format("select count(*), count, max (id) from t"), QString("SELECT COUNT(*), count, MAX (id)\nFROM t"));
    }

    void statementsThatChangeTheSchema()
    {
        QCOMPARE(SqlText::changesSchema("create table t (id int)"), true);
        QCOMPARE(SqlText::changesSchema("/* note */ DROP VIEW v"), true);
        QCOMPARE(SqlText::changesSchema("SELECT 'DROP TABLE t'"), false);
        QCOMPARE(SqlText::changesSchema("INSERT INTO t VALUES (1)"), false);
    }

    void identifiersThatNeedBackticks()
    {
        QCOMPARE(SqlText::needsQuoting("user_id"), false);
        QCOMPARE(SqlText::needsQuoting("status"), false);
        QCOMPARE(SqlText::needsQuoting("order"), true);
        QCOMPARE(SqlText::needsQuoting("Rank"), true);
        QCOMPARE(SqlText::needsQuoting("order items"), true);
        QCOMPARE(SqlText::needsQuoting(QString::fromUtf8("顧客")), true);
        QCOMPARE(SqlText::needsQuoting("2024_log"), true);
    }

    void completionWhereATableIsExpected()
    {
        using SqlCompletion::Trigger;
        QCOMPARE(offered("SELECT * FROM it|"), QStringList({"table items", "table order items"}));
        QCOMPARE(offered("SELECT * FROM users JOIN or|"),
                 QStringList({"table order items", "table orders", "database information_schema"}));
        QCOMPARE(offered("UPDATE us|"), QStringList({"table users"}));
        QCOMPARE(offered("INSERT INTO st|"), QStringList({"database stats"}));
        QCOMPARE(offered("DESCRIBE v_|"), QStringList({"view v_sales"}));
        QCOMPARE(offered("DROP TABLE IF EXISTS us|"), QStringList({"table users"}));
        QCOMPARE(offered("SELECT * FROM users u, or|"),
                 QStringList({"table order items", "table orders", "database information_schema"}));
        QCOMPARE(offered("USE st|"), QStringList({"database stats"}));
        QCOMPARE(offered("SELECT * FROM |", Trigger::Manual),
                 QStringList({"table items", "table order items", "table orders", "table users", "view v_sales",
                              "database information_schema", "database shop", "database stats"}));
        // DESC only asks for a table as the first word; after ORDER BY it is a sort direction.
        QCOMPARE(offered("SELECT id FROM users ORDER BY id DESC us|"), QStringList({"table users", "keyword USE", "keyword USING"}));
    }

    void completionAfterADot()
    {
        const QStringList userColumns{"column id int", "column name varchar(50)", "column email varchar(255)"};
        const QStringList orderColumns{"column id bigint", "column user_id int", "column total decimal(10,2)"};
        QCOMPARE(offered("SELECT * FROM stats.|"), QStringList({"table daily"}));
        QCOMPARE(offered("SELECT * FROM STATS.da|"), QStringList({"table daily"}));
        QCOMPARE(offered("SELECT u.| FROM users u"), userColumns);
        QCOMPARE(offered("SELECT users.na| FROM users"), QStringList({"column name varchar(50)"}));
        QCOMPARE(offered("SELECT o.| FROM users u JOIN orders AS o ON o.user_id = u.id"), orderColumns);
        QCOMPARE(offered("SELECT `u`.| FROM users `u`"), userColumns);
        QCOMPARE(offered("SELECT d.h| FROM stats.daily d"), QStringList({"column hits int"}));
        QCOMPARE(offered("SELECT stats.daily.| FROM users"), QStringList({"column day date", "column hits int"}));
        QCOMPARE(offered("SELECT orders.| FROM users"), orderColumns);
        QCOMPARE(offered("SELECT x.| FROM users u"), QStringList());
        QCOMPARE(offered("SELECT 1.|"), QStringList());
    }

    void completionReportsDatabasesItHasNotLoaded()
    {
        SqlCompletion::SchemaSnapshot schema = shopSchema();
        schema.tables.remove("stats");
        const SqlCompletion::Completion c = completeAt("SELECT * FROM stats.|", schema);
        QCOMPARE(c.candidates.size(), 0);
        QCOMPARE(c.missingDatabases, QStringList({"stats"}));

        schema.tables.clear();
        QCOMPARE(completeAt("SELECT * FROM us|", schema).missingDatabases, QStringList({"shop"}));
        QCOMPARE(completeAt("SELECT * FROM us|", shopSchema()).missingDatabases, QStringList());
    }

    void completionElsewhereRanksColumnsThenTablesThenWords()
    {
        // The two tables share `name`; it is listed once.
        QCOMPARE(offered("SELECT na| FROM users u JOIN items i"), QStringList({"column name varchar(50)", "keyword NATURAL"}));
        QCOMPARE(offered("SELECT * FROM orders WHERE to|"), QStringList({"column total decimal(10,2)", "keyword TO"}));
        QCOMPARE(offered("SELECT * FROM users WHERE us|"), QStringList({"table users", "keyword USE", "keyword USING"}));
        // A prefix match beats a substring match, whatever its kind.
        QCOMPARE(offered("INSERT INTO users (em|"),
                 QStringList({"column email varchar(255)", "table items", "table order items"}));
        QCOMPARE(offered("SELECT * FROM orders o JOIN users u WHERE id|"),
                 QStringList({"column id bigint", "column user_id int"}));
        QCOMPARE(offered("SELECT * FROM orders WHERE or|"),
                 QStringList({"table order items", "table orders", "keyword OR", "keyword ORDER"}));
        QCOMPARE(offered("SELECT co|"),
                 QStringList({"keyword COLLATE", "keyword COLUMN", "keyword COLUMNS", "keyword COMMENT", "keyword COMMIT",
                              "keyword CONSTRAINT", "keyword CONVERT", "function COALESCE", "function CONCAT",
                              "function CONCAT_WS", "function COUNT"}));
        // The first word of a statement is a keyword, even when a table matches.
        QCOMPARE(offered("us|"), QStringList({"keyword USE", "keyword USING"}));
        QCOMPARE(offered("se|"), QStringList({"keyword SELECT", "keyword SEPARATOR", "keyword SET"}));
    }

    void completionNeedsTwoCharactersUnlessAsked()
    {
        using SqlCompletion::Trigger;
        QCOMPARE(offered("SELECT * FROM i|"), QStringList());
        QCOMPARE(offered("SELECT * FROM i|", Trigger::Manual),
                 QStringList({"table items", "database information_schema", "table order items"}));
        QCOMPARE(offered("SELECT |"), QStringList());
    }

    void completionInsertsBackticksWhereNeeded()
    {
        QCOMPARE(accepted("sel|", "SELECT"), QString("SELECT"));
        QCOMPARE(accepted("SELECT * FROM us| WHERE 1", "users"), QString("SELECT * FROM users WHERE 1"));
        QCOMPARE(accepted("SELECT * FROM ord|", "order items"), QString("SELECT * FROM `order items`"));
        QCOMPARE(accepted("SELECT i.or| FROM items i", "order"), QString("SELECT i.`order` FROM items i"));
        // Inside backticks the opening one is reused and the closing one is not doubled.
        QCOMPARE(accepted("SELECT * FROM `it|", "items"), QString("SELECT * FROM `items`"));
        QCOMPARE(accepted("SELECT * FROM `it|` WHERE 1", "items"), QString("SELECT * FROM `items` WHERE 1"));
        QCOMPARE(accepted("SELECT * FROM `order i|", "order items"), QString("SELECT * FROM `order items`"));
        QCOMPARE(offered("SELECT `sel|", SqlCompletion::Trigger::Manual), QStringList());

        SqlCompletion::SchemaSnapshot schema = shopSchema();
        schema.tables["shop"] = {SqlCompletion::Table{"2024_log", false, {}},
                                 SqlCompletion::Table{QString::fromUtf8("顧客"), false, {}}};
        QCOMPARE(accepted("SELECT * FROM |", "2024_log", schema), QString("SELECT * FROM `2024_log`"));
        QCOMPARE(accepted("SELECT * FROM |", QString::fromUtf8("顧客"), schema), QString::fromUtf8("SELECT * FROM `顧客`"));
        QCOMPARE(accepted(QString::fromUtf8("SELECT * FROM 顧|"), QString::fromUtf8("顧客"), schema),
                 QString::fromUtf8("SELECT * FROM `顧客`"));
    }

    void completionLooksOnlyAtTheStatementUnderTheCursor()
    {
        QCOMPARE(offered("SELECT * FROM users u; SELECT u.| FROM orders u"),
                 QStringList({"column id bigint", "column user_id int", "column total decimal(10,2)"}));
        QCOMPARE(offered("SELECT * FROM users; SELECT na|"), QStringList({"keyword NATURAL"}));
        QCOMPARE(offered("SELECT na|; SELECT * FROM users"), QStringList({"keyword NATURAL"}));
        QCOMPARE(offered("SELECT ';' FROM users WHERE na|; SELECT 1"), QStringList({"column name varchar(50)", "keyword NATURAL"}));
        QCOMPARE(offered("SELECT 1; se|"), QStringList({"keyword SELECT", "keyword SEPARATOR", "keyword SET"}));
    }

    void noCompletionInStringsAndComments()
    {
        using SqlCompletion::Trigger;
        QCOMPARE(offered("SELECT * FROM users WHERE name = 'em|", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT * FROM users WHERE name = 'em|'", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT * FROM users WHERE name = \"em|\"", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT * FROM users -- em|", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT * FROM users # em|", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT /* em| */ 1 FROM users", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT 12|", Trigger::Manual), QStringList());
        QCOMPARE(offered("SELECT @us|", Trigger::Manual), QStringList());
        // Right after a closed string or comment, completion is back.
        QCOMPARE(offered("SELECT * FROM users WHERE name = 'x' AND na|"), QStringList({"column name varchar(50)", "keyword NATURAL"}));
        QCOMPARE(offered("/* note */ se|"), QStringList({"keyword SELECT", "keyword SEPARATOR", "keyword SET"}));
        QCOMPARE(offered("-- note\nSELECT * FROM us|"), QStringList({"table users"}));
    }

    void snapshotFromInformationSchemaRows()
    {
        const QList<Row> tables{{"items", "BASE TABLE"}, {"v_sales", "VIEW"}};
        const QList<Row> columns{{"items", "id", "int"}, {"items", "name", "varchar(20)"}, {"v_sales", "day", "date"},
                                 {"gone", "x", "int"}};
        const QList<SqlCompletion::Table> out = SqlCompletion::tablesFromRows(tables, columns);
        QCOMPARE(out.size(), 2);
        QCOMPARE(out[0].name, QString("items"));
        QCOMPARE(out[0].view, false);
        QCOMPARE(out[0].columns.size(), 2);
        QCOMPARE(out[0].columns[1].name, QString("name"));
        QCOMPARE(out[0].columns[1].type, QString("varchar(20)"));
        QCOMPARE(out[1].name, QString("v_sales"));
        QCOMPARE(out[1].view, true);
        QCOMPARE(out[1].columns.size(), 1);
    }

    // A schema of 5,000 tables x 20 columns must not make typing wait.
    void completionLatencyOnALargeSchema()
    {
        QList<Row> tableRows, columnRows;
        for (int t = 0; t < 5000; ++t) {
            const QString table = QStringLiteral("table_%1").arg(t, 4, 10, QLatin1Char('0'));
            tableRows << Row{table, "BASE TABLE"};
            for (int c = 0; c < 20; ++c)
                columnRows << Row{table, QStringLiteral("column_%1").arg(c, 2, 10, QLatin1Char('0')), "varchar(255)"};
        }
        QElapsedTimer build;
        build.start();
        SqlCompletion::SchemaSnapshot schema;
        schema.databases = {"big"};
        schema.tables["big"] = SqlCompletion::tablesFromRows(tableRows, columnRows);
        const double buildMs = build.nsecsElapsed() / 1e6;
        QCOMPARE(schema.tables["big"].size(), 5000);
        QCOMPARE(schema.tables["big"].last().columns.size(), 20);

        struct Case {
            const char *label;
            QString sql;
            SqlCompletion::Trigger trigger;
            int expected;
        };
        const QList<Case> cases{
            {"table prefix", "SELECT * FROM table_49|", SqlCompletion::Trigger::Typing, 100},
            {"every table", "SELECT * FROM |", SqlCompletion::Trigger::Manual, 5001},
            {"alias columns", "SELECT t.| FROM table_4999 t", SqlCompletion::Trigger::Typing, 20},
            {"columns, tables, words", "SELECT co| FROM table_0001 a JOIN table_4999 b", SqlCompletion::Trigger::Typing, 31},
        };
        double worst = 0;
        for (const Case &c : cases) {
            QString sql = c.sql;
            const int cursor = int(sql.indexOf('|'));
            sql.remove(cursor, 1);
            QList<double> samples;
            for (int run = 0; run < 25; ++run) {
                QElapsedTimer timer;
                timer.start();
                const SqlCompletion::Completion out = SqlCompletion::complete(sql, cursor, schema, "big", c.trigger);
                samples << timer.nsecsElapsed() / 1e6;
                QCOMPARE(out.candidates.size(), c.expected);
            }
            std::sort(samples.begin(), samples.end());
            qInfo("completion over 5000x20: %-24s median %.3f ms, max %.3f ms", c.label, samples[samples.size() / 2],
                  samples.last());
            worst = qMax(worst, samples[samples.size() / 2]);
        }
        qInfo("snapshot build from 5000 + 100000 rows: %.1f ms", buildMs);
        // One 60 Hz frame; the medians are far below it on a developer machine.
        QVERIFY2(worst < 16.0, qPrintable(QString::number(worst)));
    }

    void findPlainText()
    {
        using P = QPair<int, int>;
        const QString text = "Select a; SELECT b; selection";
        QCOMPARE(found(text, "select"), QList<P>({P(0, 6), P(10, 6), P(20, 6)}));
        TextSearch::Options matchCase;
        matchCase.matchCase = true;
        QCOMPARE(found(text, "SELECT", matchCase), QList<P>({P(10, 6)}));
        // Without regex, pattern characters are literal.
        QCOMPARE(found("a.b axb a*b", "a.b"), QList<P>({P(0, 3)}));
        QCOMPARE(found("a.b axb a*b", "a*b"), QList<P>({P(8, 3)}));
        QCOMPARE(found(text, ""), QList<P>());
        QCOMPARE(found(QString::fromUtf8("名前とお名前"), QString::fromUtf8("名前")), QList<P>({P(0, 2), P(4, 2)}));
        QCOMPARE(found(QString::fromUtf8("École école"), QString::fromUtf8("école")), QList<P>({P(0, 5), P(6, 5)}));
    }

    void findWholeWords()
    {
        using P = QPair<int, int>;
        const QString text = QString::fromUtf8("user user_id users ユーザーuser user.");
        QCOMPARE(found(text, "user"), QList<P>({P(0, 4), P(5, 4), P(13, 4), P(23, 4), P(28, 4)}));
        TextSearch::Options wholeWord;
        wholeWord.wholeWord = true;
        // '_' and letters of any script continue a word.
        QCOMPARE(found(text, "user", wholeWord), QList<P>({P(0, 4), P(28, 4)}));
        QCOMPARE(found(QString::fromUtf8("名前 お名前 名前"), QString::fromUtf8("名前"), wholeWord), QList<P>({P(0, 2), P(7, 2)}));
    }

    void findAndReplaceWithRegex()
    {
        using P = QPair<int, int>;
        TextSearch::Options regex;
        regex.regex = true;
        QCOMPARE(found("id=1, n=22", "(\\w+)=(\\d+)", regex), QList<P>({P(0, 4), P(6, 4)}));

        const TextSearch::Query pairs("(\\w+)=(\\d+)", regex);
        int count = -1;
        QCOMPARE(pairs.replaceAll("id=1, n=22", "$2:$1", &count), QString("1:id, 22:n"));
        QCOMPARE(count, 2);
        QCOMPARE(pairs.replaceAll("id=1, n=22", "\\2 ${1}$$\\t"), QString("1 id$\t, 22 n$\t"));
        QCOMPARE(pairs.replacement("id=1, n=22", {6, 4}, "<$1>"), QString("<n>"));
        // Group 10 does not exist here, so this is group 1 followed by a zero.
        QCOMPARE(pairs.replaceAll("id=1", "$10"), QString("id0"));

        // Without regex the replacement is literal too.
        const TextSearch::Query plain("id", {});
        QCOMPARE(plain.replaceAll("id=1, n=22", "$1\\n", &count), QString("$1\\n=1, n=22"));
        QCOMPARE(count, 1);
        QCOMPARE(plain.replacement("id=1", {0, 2}, "$1"), QString("$1"));
    }

    void findZeroLengthRegexMatches()
    {
        using P = QPair<int, int>;
        TextSearch::Options regex;
        regex.regex = true;
        QCOMPARE(found("a\nb", "^", regex), QList<P>({P(0, 0), P(2, 0)}));
        QCOMPARE(found("axxb", "x*", regex), QList<P>({P(0, 0), P(1, 2), P(3, 0), P(4, 0)}));
        int count = -1;
        QCOMPARE(TextSearch::Query("^", regex).replaceAll("a\nb", "-- ", &count), QString("-- a\n-- b"));
        QCOMPARE(count, 2);
        QCOMPARE(TextSearch::Query("$", regex).replaceAll("a\nb", ";"), QString("a;\nb;"));
    }

    void findWithAnInvalidRegex()
    {
        TextSearch::Options regex;
        regex.regex = true;
        const TextSearch::Query broken("(a", regex);
        QCOMPARE(broken.isValid(), false);
        QCOMPARE(broken.error(), QString("missing closing parenthesis"));
        QCOMPARE(broken.findAll("(a (a").size(), 0);
        int count = -1;
        QCOMPARE(broken.replaceAll("(a (a", "x", &count), QString("(a (a"));
        QCOMPARE(count, 0);
        // The same text is a fine literal pattern.
        QCOMPARE(TextSearch::Query("(a", {}).findAll("(a (a").size(), 2);
    }

    void rowWriterMatchesFormat_data()
    {
        QTest::addColumn<QStringList>("columns");
        QTest::addColumn<QList<Row>>("rows");

        const Row nasty{QVariant("a,\"b\"\nc"), QVariant(), QVariant(QByteArray("\x00\xff", 2)), QVariant("日本語 \U0001F600 \\ \t")};
        QTest::newRow("no rows") << QStringList{"id", "name"} << QList<Row>{};
        QTest::newRow("one row") << QStringList{"id", "name"} << QList<Row>{{QVariant("1"), QVariant("x")}};
        QTest::newRow("nasty values") << QStringList{"t", "n", "b", "u"} << QList<Row>{nasty, nasty, {QVariant(""), QVariant("NULL"), QVariant(), QVariant()}};
        QTest::newRow("no columns") << QStringList{} << QList<Row>{{}, {}};
        // Keys stay in column order and equal names are all written.
        QTest::newRow("unsorted and duplicate names")
            << QStringList{"z", "a", "z", "quote\"d"} << QList<Row>{{QVariant("1"), QVariant("2"), QVariant("3"), QVariant("4")}};
        QList<Row> many;
        for (int i = 0; i < 300; ++i)
            many << Row{QVariant(QString::number(i)), i % 7 ? QVariant(QString("row %1").arg(i)) : QVariant()};
        QTest::newRow("many rows") << QStringList{"id", "label"} << many;
    }

    void rowWriterMatchesFormat()
    {
        QFETCH(QStringList, columns);
        QFETCH(QList<Row>, rows);
        for (RowFormat format : {RowFormat::Csv, RowFormat::Json}) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            RowWriter writer(format, &out);
            writer.begin(columns);
            for (const Row &row : rows)
                writer.row(row);
            writer.end();
            QCOMPARE(writer.rowCount(), qint64(rows.size()));
            QCOMPARE(out.data(), (RowFormatter::format(format, columns, rows) + '\n').toUtf8());
        }
    }

    void rowWriterOutput()
    {
        const QStringList columns{"id", "name"};
        const QList<Row> rows{{QVariant("1"), QVariant("a,b")}, {QVariant("2"), QVariant()}};
        auto written = [&](RowFormat format) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            RowWriter writer(format, &out);
            writer.begin(columns);
            for (const Row &row : rows)
                writer.row(row);
            writer.end();
            return out.data();
        };
        QCOMPARE(written(RowFormat::Csv), QByteArray("id,name\n1,\"a,b\"\n2,\n"));
        QCOMPARE(written(RowFormat::Json),
                 QByteArray("[\n    {\n        \"id\": \"1\",\n        \"name\": \"a,b\"\n    },\n"
                            "    {\n        \"id\": \"2\",\n        \"name\": null\n    }\n]\n"));
    }

    void jsonKeepsColumnOrderAndNumbers()
    {
        const QStringList columns{"z", "id", "price", "code", "blob"};
        const QList<bool> numeric{false, true, true, true, false};
        const QList<Row> rows{{QVariant("x"), QVariant("1"), QVariant("10.50"), QVariant("007"), QVariant(QByteArray("\x01"))},
                              {QVariant(), QVariant("-2"), QVariant(), QVariant("1e3"), QVariant("")}};
        const QString expected("[\n    {\n        \"z\": \"x\",\n        \"id\": 1,\n        \"price\": 10.50,\n"
                               "        \"code\": \"007\",\n        \"blob\": \"0x01\"\n    },\n"
                               "    {\n        \"z\": null,\n        \"id\": -2,\n        \"price\": null,\n"
                               "        \"code\": 1e3,\n        \"blob\": \"\"\n    }\n]");
        QCOMPARE(RowFormatter::format(RowFormat::Json, columns, rows, {}, {}, numeric), expected);
        QBuffer out;
        out.open(QIODevice::WriteOnly);
        RowWriter writer(RowFormat::Json, &out);
        writer.begin(columns, numeric);
        for (const Row &row : rows)
            writer.row(row);
        writer.end();
        QCOMPARE(out.data(), (expected + '\n').toUtf8());
    }

    // Every option of the export dialog, against the literal bytes of the file.
    void rowWriterHonoursExportOptions()
    {
        const QStringList columns{"id", "name", "note"};
        const QList<Row> rows{{QVariant("1"), QVariant("a;b"), QVariant("say \"hi\"\nbye")},
                              {QVariant("2"), QVariant(), QVariant("it's|x\ty")}};
        const auto written = [&](RowFormat format, const ExportOptions &o) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            RowWriter writer(format, &out, o);
            writer.begin(columns);
            for (const Row &row : rows)
                writer.row(row);
            writer.end();
            return out.data();
        };
        ExportOptions o;
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("id,name,note\n1,a;b,\"say \"\"hi\"\"\nbye\"\n2,,it's|x\ty\n"));

        o.delimiter = ';';
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("id;name;note\n1;\"a;b\";\"say \"\"hi\"\"\nbye\"\n2;;it's|x\ty\n"));
        o.delimiter = '\t';
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("id\tname\tnote\n1\ta;b\t\"say \"\"hi\"\"\nbye\"\n2\t\t\"it's|x\ty\"\n"));
        o.delimiter = '|';
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("id|name|note\n1|a;b|\"say \"\"hi\"\"\nbye\"\n2||\"it's|x\ty\"\n"));

        o = {};
        o.quote = '\'';
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("id,name,note\n1,a;b,'say \"hi\"\nbye'\n2,,'it''s|x\ty'\n"));
        o.quote = QChar();
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("id,name,note\n1,a;b,say \"hi\"\nbye\n2,,it's|x\ty\n"));

        o = {};
        o.header = false;
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("1,a;b,\"say \"\"hi\"\"\nbye\"\n2,,it's|x\ty\n"));

        o = {};
        o.nullText = ExportOptions::NullText::Keyword;
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("id,name,note\n1,a;b,\"say \"\"hi\"\"\nbye\"\n2,NULL,it's|x\ty\n"));
        o.nullText = ExportOptions::NullText::Backslash;
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("id,name,note\n1,a;b,\"say \"\"hi\"\"\nbye\"\n2,\\N,it's|x\ty\n"));

        // CRLF ends the lines; a newline inside a value stays as it was.
        o = {};
        o.crlf = true;
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("id,name,note\r\n1,a;b,\"say \"\"hi\"\"\nbye\"\r\n2,,it's|x\ty\r\n"));
        o = {};
        o.bom = true;
        QCOMPARE(written(RowFormat::Csv, o),
                 QByteArray("\xEF\xBB\xBF" "id,name,note\n1,a;b,\"say \"\"hi\"\"\nbye\"\n2,,it's|x\ty\n"));

        o = {};
        o.columns = {"note", "id"};
        QCOMPARE(written(RowFormat::Csv, o), QByteArray("id,note\n1,\"say \"\"hi\"\"\nbye\"\n2,it's|x\ty\n"));

        // JSON: null stays null whatever the NULL option says.
        o = {};
        o.columns = {"id", "name"};
        o.nullText = ExportOptions::NullText::Backslash;
        o.crlf = true;
        o.bom = true;
        QCOMPARE(written(RowFormat::Json, o),
                 QByteArray("\xEF\xBB\xBF[\r\n    {\r\n        \"id\": \"1\",\r\n        \"name\": \"a;b\"\r\n    },\r\n"
                            "    {\r\n        \"id\": \"2\",\r\n        \"name\": null\r\n    }\r\n]\r\n"));

        // SQL: always NULL, the table from the options.
        o = {};
        o.table = {"shop", "t"};
        o.columns = {"id", "name"};
        o.nullText = ExportOptions::NullText::Backslash;
        QCOMPARE(written(RowFormat::Insert, o),
                 QByteArray("INSERT INTO `shop`.`t` (`id`, `name`) VALUES ('1', 'a;b');\n"
                            "INSERT INTO `shop`.`t` (`id`, `name`) VALUES ('2', NULL);\n"));
        o = {};
        o.crlf = true;
        o.bom = true;
        o.columns = {"id"};
        QCOMPARE(written(RowFormat::Insert, o),
                 QByteArray("\xEF\xBB\xBF" "INSERT INTO `table` (`id`) VALUES ('1');\r\nINSERT INTO `table` (`id`) VALUES ('2');\r\n"));
    }

    void safeModeClassifiesStatements_data()
    {
        QTest::addColumn<QString>("sql");
        QTest::addColumn<QString>("destructive");
        QTest::addColumn<bool>("readOnly");
        QTest::newRow("select") << "SELECT * FROM t" << "" << true;
        QTest::newRow("select with delete in string") << "SELECT 'DELETE FROM t'" << "" << true;
        QTest::newRow("delete word in comment") << "/* DELETE FROM t */ SELECT 1 -- DROP TABLE t" << "" << true;
        QTest::newRow("delete without where") << "DELETE FROM t" << "DELETE" << false;
        QTest::newRow("lower case delete") << "  delete from t" << "DELETE" << false;
        QTest::newRow("delete with where") << "DELETE FROM t WHERE id = 1" << "" << false;
        QTest::newRow("where only in a comment") << "DELETE FROM t /* WHERE id = 1 */" << "DELETE" << false;
        QTest::newRow("where only in a string") << "DELETE FROM t LIMIT 1 -- WHERE x" << "DELETE" << false;
        QTest::newRow("where inside a subquery only")
            << "UPDATE t SET a = (SELECT b FROM u WHERE u.id = 1)" << "UPDATE" << false;
        QTest::newRow("top-level where beside a subquery")
            << "DELETE FROM t WHERE id IN (SELECT id FROM u WHERE x = 1)" << "" << false;
        QTest::newRow("update without where") << "UPDATE t SET a = 1" << "UPDATE" << false;
        QTest::newRow("update with where") << "UPDATE t SET a = 1 WHERE id = 2" << "" << false;
        QTest::newRow("column named delete") << "UPDATE t SET `delete` = 'where' WHERE id = 1" << "" << false;
        QTest::newRow("insert on duplicate key update")
            << "INSERT INTO t (a) VALUES (1) ON DUPLICATE KEY UPDATE a = 2" << "" << false;
        QTest::newRow("drop table") << "DROP TABLE t" << "DROP" << false;
        QTest::newRow("drop database after comment") << "-- x\nDROP DATABASE d" << "DROP" << false;
        QTest::newRow("truncate") << "TRUNCATE TABLE t" << "TRUNCATE" << false;
        QTest::newRow("alter drop column") << "ALTER TABLE t DROP COLUMN c" << "ALTER ... DROP" << false;
        QTest::newRow("alter add column") << "ALTER TABLE t ADD COLUMN c INT" << "" << false;
        QTest::newRow("cte select") << "WITH c AS (SELECT 1) SELECT * FROM c" << "" << true;
        QTest::newRow("cte delete") << "WITH c AS (SELECT 1) DELETE FROM t" << "DELETE" << false;
        QTest::newRow("parenthesised select") << "(SELECT 1) UNION (SELECT 2)" << "" << true;
        QTest::newRow("show") << "SHOW TABLES" << "" << true;
        QTest::newRow("describe") << "DESCRIBE t" << "" << true;
        QTest::newRow("explain") << "EXPLAIN SELECT 1" << "" << true;
        QTest::newRow("use") << "USE d" << "" << true;
        QTest::newRow("set") << "SET @a = 1" << "" << true;
        QTest::newRow("insert") << "INSERT INTO t VALUES (1)" << "" << false;
        QTest::newRow("create") << "CREATE TABLE t (id INT)" << "" << false;
        QTest::newRow("empty") << "" << "" << false;
    }

    void safeModeClassifiesStatements()
    {
        QFETCH(QString, sql);
        QFETCH(QString, destructive);
        QFETCH(bool, readOnly);
        QCOMPARE(SqlText::destructiveKind(sql), destructive);
        QCOMPARE(SqlText::isReadOnly(sql), readOnly);
    }

    void safeModeClassifiesEachStatementOfAScript()
    {
        const QList<SqlText::Statement> statements = SqlText::splitStatements("SELECT 1; DELETE FROM t; SELECT 2 /* ; */;");
        QCOMPARE(statements.size(), 3);
        QStringList kinds;
        QList<bool> readOnly;
        for (const auto &s : statements) {
            kinds << SqlText::destructiveKind(s.text);
            readOnly << SqlText::isReadOnly(s.text);
        }
        QCOMPARE(kinds, QStringList({"", "DELETE", ""}));
        QCOMPARE(readOnly, QList<bool>({true, false, true}));
    }

    void dumpValueLiterals()
    {
        QCOMPARE(SqlDump::valueLiteral(QVariant(), false), QByteArray("NULL"));
        QCOMPARE(SqlDump::valueLiteral(QVariant(), true), QByteArray("NULL"));
        QCOMPARE(SqlDump::valueLiteral(QString("it's"), false), QByteArray("'it\\'s'"));
        QCOMPARE(SqlDump::valueLiteral(QString("a\\b\"c"), false), QByteArray("'a\\\\b\"c'"));
        QCOMPARE(SqlDump::valueLiteral(QString::fromUtf8("l1\nl2\r\x1a", 7) + QChar(0) + "z", false),
                 QByteArray("'l1\\nl2\\r\\Z\\0z'"));
        QCOMPARE(SqlDump::valueLiteral(QString::fromUtf8("日本\U0001F600"), false), QByteArray("'日本\U0001F600'"));
        QCOMPARE(SqlDump::valueLiteral(QString(""), false), QByteArray("''"));
        QCOMPARE(SqlDump::valueLiteral(QString("-12.50"), true), QByteArray("-12.50"));
        QCOMPARE(SqlDump::valueLiteral(QString("0000-00-00"), false), QByteArray("'0000-00-00'"));
        QCOMPARE(SqlDump::valueLiteral(QByteArray("\x00\xff'", 3), false), QByteArray("0x00FF27"));
        QCOMPARE(SqlDump::valueLiteral(QByteArray(), false), QByteArray("''"));
    }

    void dumpGeneratedColumns()
    {
        QVERIFY(SqlDump::isGeneratedColumn("VIRTUAL GENERATED"));
        QVERIFY(SqlDump::isGeneratedColumn("STORED GENERATED"));
        QVERIFY(SqlDump::isGeneratedColumn("PERSISTENT"));
        QVERIFY(!SqlDump::isGeneratedColumn("DEFAULT_GENERATED"));
        QVERIFY(!SqlDump::isGeneratedColumn("DEFAULT_GENERATED on update CURRENT_TIMESTAMP"));
        QVERIFY(!SqlDump::isGeneratedColumn("auto_increment"));
        QVERIFY(!SqlDump::isGeneratedColumn(""));
    }

    void dumpText()
    {
        QCOMPARE(SqlDump::header({"shop", "MySQL 8.4.3", QDateTime(QDate(2026, 12, 4), QTime(9, 5, 7))}),
                 QByteArray("-- MAGE SQL dump\n"
                            "-- Database: shop\n"
                            "-- Server: MySQL 8.4.3\n"
                            "-- Date: 2026-12-04 09:05:07\n"
                            "\n"
                            "SET NAMES utf8mb4;\n"
                            "SET @OLD_TIME_ZONE = @@TIME_ZONE, TIME_ZONE = '+00:00';\n"
                            "SET @OLD_SQL_MODE = @@SQL_MODE, SQL_MODE = 'NO_AUTO_VALUE_ON_ZERO';\n"
                            "SET @OLD_FOREIGN_KEY_CHECKS = @@FOREIGN_KEY_CHECKS, FOREIGN_KEY_CHECKS = 0;\n"
                            "\n"));
        QCOMPARE(SqlDump::header({"a\nDROP DATABASE x;", "s", QDateTime(QDate(2026, 1, 1), QTime(0, 0))}).split('\n').at(1),
                 QByteArray("-- Database: a DROP DATABASE x;"));
        QCOMPARE(SqlDump::footer(), QByteArray("SET FOREIGN_KEY_CHECKS = @OLD_FOREIGN_KEY_CHECKS;\n"
                                               "SET SQL_MODE = @OLD_SQL_MODE;\n"
                                               "SET TIME_ZONE = @OLD_TIME_ZONE;\n"));
        QCOMPARE(SqlDump::sectionComment("Table `t`"), QByteArray("--\n-- Table `t`\n--\n\n"));
        QCOMPARE(SqlDump::tableStructure("a`b", "CREATE TABLE `a``b` (\n  `id` int\n)"),
                 QByteArray("DROP TABLE IF EXISTS `a``b`;\nCREATE TABLE `a``b` (\n  `id` int\n);\n\n"));
        QCOMPARE(SqlDump::viewPlaceholder("v", {"id", "n`m"}),
                 QByteArray("DROP TABLE IF EXISTS `v`;\nDROP VIEW IF EXISTS `v`;\nCREATE VIEW `v` AS SELECT 1 AS `id`, 1 AS `n``m`;\n"));
        QCOMPARE(SqlDump::viewStructure("v", "CREATE VIEW `v` AS select 1 AS `id`"),
                 QByteArray("DROP VIEW IF EXISTS `v`;\nCREATE VIEW `v` AS select 1 AS `id`;\n\n"));
        QCOMPARE(SqlDump::routine("PROCEDURE", "p", "CREATE PROCEDURE `p`()\nBEGIN\n  SELECT 1;\nEND"),
                 QByteArray("DROP PROCEDURE IF EXISTS `p`;\nDELIMITER ;;\nCREATE PROCEDURE `p`()\nBEGIN\n  SELECT 1;\nEND;;\n"
                            "DELIMITER ;\n\n"));
        QCOMPARE(SqlDump::routine("TRIGGER", "g", "CREATE TRIGGER g BEFORE INSERT ON t FOR EACH ROW SET NEW.a = ';;'"),
                 QByteArray("DROP TRIGGER IF EXISTS `g`;\nDELIMITER $$\n"
                            "CREATE TRIGGER g BEFORE INSERT ON t FOR EACH ROW SET NEW.a = ';;'$$\nDELIMITER ;\n\n"));
    }

    void dumpInsertBatches()
    {
        ColumnInfo id, name, blob;
        id.name = "id";
        id.numeric = true;
        name.name = "na`me";
        blob.name = "b";
        blob.binary = true;
        const QList<Row> rows{{QVariant("1"), QVariant("a'b"), QVariant(QByteArray("\x01\x02", 2))},
                              {QVariant("2"), QVariant(), QVariant()},
                              {QVariant("3"), QVariant("c"), QVariant(QByteArray())}};
        auto written = [&](int maxBytes) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            SqlDump::InsertWriter writer(&out, "t", {id, name, blob}, maxBytes);
            for (const Row &row : rows)
                writer.row(row);
            writer.end();
            return out.data();
        };
        QCOMPARE(written(1000), QByteArray("INSERT INTO `t` (`id`, `na``me`, `b`) VALUES\n"
                                           "(1,'a\\'b',0x0102),\n"
                                           "(2,NULL,NULL),\n"
                                           "(3,'c','');\n"));
        // Head 45 bytes + first tuple 17 = 62; the second tuple (2 + 13 + 1 more) does not fit in 72.
        QCOMPARE(written(72), QByteArray("INSERT INTO `t` (`id`, `na``me`, `b`) VALUES\n"
                                         "(1,'a\\'b',0x0102);\n"
                                         "INSERT INTO `t` (`id`, `na``me`, `b`) VALUES\n"
                                         "(2,NULL,NULL),\n"
                                         "(3,'c','');\n"));
        // Smaller than any row: one statement per row.
        QCOMPARE(written(1).count("INSERT INTO"), 3);

        QBuffer empty;
        empty.open(QIODevice::WriteOnly);
        SqlDump::InsertWriter none(&empty, "t", {id});
        none.end();
        QCOMPARE(empty.data(), QByteArray());
    }

    void splitterStatements()
    {
        QCOMPARE(splitScript("SELECT 1;\n\n  UPDATE t SET a = 2 ;\nSELECT 3"),
                 QStringList({"1: SELECT 1", "3: UPDATE t SET a = 2", "4: SELECT 3"}));
        QCOMPARE(splitScript(";;  ;\n"), QStringList());
        QCOMPARE(splitScript("INSERT INTO t VALUES ('a;b', 'it''s; \\'x\\\\', \"q;\\\"\");SELECT `we;ird``;` FROM t;"),
                 QStringList({"1: INSERT INTO t VALUES ('a;b', 'it''s; \\'x\\\\', \"q;\\\"\")", "1: SELECT `we;ird``;` FROM t"}));
        QCOMPARE(splitScript("SELECT 'line1\nline2;\n' ;\nSELECT 2;"), QStringList({"1: SELECT 'line1\nline2;\n'", "4: SELECT 2"}));
        QCOMPARE(splitScript("SELECT 1;\r\nSELECT 2;\r\n"), QStringList({"1: SELECT 1", "2: SELECT 2"}));
    }

    void splitterComments()
    {
        QCOMPARE(splitScript("-- leading; comment\n# another; one\n/* block;\n comment */\nSELECT 1; -- trailing;\nSELECT 2;"),
                 QStringList({"5: SELECT 1", "6: SELECT 2"}));
        // Comments inside a statement stay in it; the server ignores them.
        QCOMPARE(splitScript("SELECT 1 -- one;\n + 2 /* ; */ + 3 # x;\n;"), QStringList({"1: SELECT 1 -- one;\n + 2 /* ; */ + 3 # x;"}));
        // "--" needs whitespace after it to be a comment.
        QCOMPARE(splitScript("SELECT 5--3;SELECT 1;"), QStringList({"1: SELECT 5--3", "1: SELECT 1"}));
        QCOMPARE(splitScript("--\n-- Table\n--\nSELECT 1;"), QStringList({"4: SELECT 1"}));
        QCOMPARE(splitScript("SELECT '-- not a comment', \"# neither\", `/* nor this */`;"),
                 QStringList({"1: SELECT '-- not a comment', \"# neither\", `/* nor this */`"}));
        QCOMPARE(splitScript("-- only a comment"), QStringList());
        QCOMPARE(splitScript("/* only; a comment */;"), QStringList());
    }

    void splitterExecutableComments()
    {
        QCOMPARE(splitScript("/*!40101 SET NAMES utf8mb4 */;\n/*!50003 SET sql_mode = 'a;b' */ ;\n/*M!100616 SET x=1 */;"),
                 QStringList({"1: /*!40101 SET NAMES utf8mb4 */", "2: /*!50003 SET sql_mode = 'a;b' */", "3: /*M!100616 SET x=1 */"}));
        QCOMPARE(splitScript("SELECT /*+ MAX_EXECUTION_TIME(1000) */ 1;"), QStringList({"1: SELECT /*+ MAX_EXECUTION_TIME(1000) */ 1"}));
    }

    void splitterDelimiter()
    {
        const QByteArray script = "CREATE TABLE t (id INT);\n"
                                  "DELIMITER ;;\n"
                                  "CREATE PROCEDURE p()\nBEGIN\n  SELECT ';;';\n  SELECT 2;\nEND ;;\n"
                                  "/*!50003 CREATE TRIGGER g BEFORE INSERT ON t FOR EACH ROW BEGIN SET @a = 1; END */;;\n"
                                  "delimiter ;\n"
                                  "SELECT 'delimiter ;;';\n"
                                  "DELIMITER $$\nSELECT 1$$ SELECT 2 $$\nDELIMITER ;\nSELECT 3;\n";
        const QStringList expected{"1: CREATE TABLE t (id INT)",
                                   "3: CREATE PROCEDURE p()\nBEGIN\n  SELECT ';;';\n  SELECT 2;\nEND",
                                   "8: /*!50003 CREATE TRIGGER g BEFORE INSERT ON t FOR EACH ROW BEGIN SET @a = 1; END */",
                                   "10: SELECT 'delimiter ;;'",
                                   "12: SELECT 1",
                                   "12: SELECT 2",
                                   "14: SELECT 3"};
        QCOMPARE(splitScript(script), expected);
        // A column or table may be called delimiter.
        QCOMPARE(splitScript("SELECT 1;\nDELIMITERS;\ndelimiter_table;"), QStringList({"1: SELECT 1", "2: DELIMITERS", "3: delimiter_table"}));
    }

    // However the bytes are cut into chunks, the statements are the same.
    void splitterChunkBoundaries()
    {
        const QByteArray script = "-- header\n/*!40101 SET NAMES utf8mb4 */;\n"
                                  "INSERT INTO t VALUES ('a;\\'b\\\\', \"c\"\"d\", `e``f`), ('日本語\U0001F600;');\n"
                                  "/* skipped; */ SELECT 5--3, 4 - -1; # tail;\n"
                                  "DELIMITER //\nCREATE PROCEDURE p() BEGIN SELECT 1; SELECT '//'; END//\nDELIMITER ;\n"
                                  "--\nSELECT 'end'";
        const QStringList whole = splitScript(script);
        QCOMPARE(whole, QStringList({"2: /*!40101 SET NAMES utf8mb4 */",
                                     "3: INSERT INTO t VALUES ('a;\\'b\\\\', \"c\"\"d\", `e``f`), ('日本語\U0001F600;')",
                                     "4: SELECT 5--3, 4 - -1",
                                     "6: CREATE PROCEDURE p() BEGIN SELECT 1; SELECT '//'; END",
                                     "9: SELECT 'end'"}));
        for (int chunk = 1; chunk <= 40; ++chunk)
            QCOMPARE(splitScript(script, chunk), whole);
    }

private:
    // Statements as "line: sql", fed in pieces of chunkSize bytes (0: all at once).
    static QStringList splitScript(const QByteArray &script, int chunkSize = 0)
    {
        SqlDump::StatementSplitter splitter;
        SqlDump::StatementSplitter::Statement statement;
        QStringList out;
        const int step = chunkSize > 0 ? chunkSize : qMax(1, int(script.size()));
        for (int at = 0; at < script.size(); at += step) {
            splitter.feed(script.mid(at, step));
            while (splitter.next(&statement))
                out << QStringLiteral("%1: %2").arg(statement.line).arg(QString::fromUtf8(statement.sql));
        }
        splitter.finish();
        while (splitter.next(&statement))
            out << QStringLiteral("%1: %2").arg(statement.line).arg(QString::fromUtf8(statement.sql));
        return out;
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "tst_core.moc"
