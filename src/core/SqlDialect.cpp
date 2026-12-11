#include "core/SqlDialect.h"

#include <QCoreApplication>
#include <QRegularExpression>

namespace SqlDialect {

namespace {

QString mysqlLiteral(const QString &s)
{
    QString out;
    out.reserve(s.size() + 2);
    out += '\'';
    for (const QChar c : s) {
        switch (c.unicode()) {
        case 0: out += QLatin1String("\\0"); break;
        case '\n': out += QLatin1String("\\n"); break;
        case '\r': out += QLatin1String("\\r"); break;
        case 0x1a: out += QLatin1String("\\Z"); break;
        case '\\': out += QLatin1String("\\\\"); break;
        case '\'': out += QLatin1String("\\'"); break;
        default: out += c;
        }
    }
    out += '\'';
    return out;
}

// The SQL standard form: quotes doubled, backslashes taken literally.
QString standardLiteral(const QString &s)
{
    QString escaped = s;
    escaped.replace('\'', QLatin1String("''"));
    return '\'' + escaped + '\'';
}

// A PostgreSQL string. A backslash is only literal while standard_conforming_strings is on,
// so a string with one is written in the escape form, which reads the same either way.
QString postgresLiteral(const QString &s)
{
    if (!s.contains('\\'))
        return standardLiteral(s);
    QString out = QStringLiteral("E'");
    for (const QChar c : s) {
        if (c == '\\' || c == '\'')
            out += '\\';
        out += c;
    }
    return out + '\'';
}

QString lit(DbType type, const QString &s)
{
    return literal(type, QVariant(s));
}

// The pg_class row of a table, as a scalar subquery.
QString pgRelation(const QString &schema, const QString &table)
{
    return QStringLiteral("(SELECT c.oid FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                          "WHERE n.nspname = %1 AND c.relname = %2)")
        .arg(lit(DbType::PostgreSql, schema), lit(DbType::PostgreSql, table));
}

// A string for SQL Server: N'' keeps every character, a backslash is a backslash.
QString sqlServerLiteral(const QString &s)
{
    QString escaped = s;
    escaped.replace('\'', QLatin1String("''"));
    return QStringLiteral("N'") + escaped + '\'';
}

// The object id of a table or view, as a scalar expression.
QString msRelation(const QString &schema, const QString &table)
{
    return QStringLiteral("OBJECT_ID(%1)").arg(sqlServerLiteral(quoteIdent(DbType::SqlServer, schema) + '.' + quoteIdent(DbType::SqlServer, table)));
}

// A column's type the way it is written in DDL: varchar(20), decimal(10,2), nvarchar(max).
const char *const kMsColumnType =
    "CASE WHEN t.name IN ('char', 'varchar', 'binary', 'varbinary') THEN t.name + '(' + "
    "CASE WHEN c.max_length = -1 THEN 'max' ELSE CAST(c.max_length AS varchar(10)) END + ')' "
    "WHEN t.name IN ('nchar', 'nvarchar') THEN t.name + '(' + "
    "CASE WHEN c.max_length = -1 THEN 'max' ELSE CAST(c.max_length / 2 AS varchar(10)) END + ')' "
    "WHEN t.name IN ('decimal', 'numeric') THEN t.name + '(' + CAST(c.precision AS varchar(10)) + ',' + CAST(c.scale AS varchar(10)) + ')' "
    "WHEN t.name IN ('datetime2', 'datetimeoffset', 'time') THEN t.name + '(' + CAST(c.scale AS varchar(10)) + ')' "
    "ELSE t.name END";

// Seconds since 1970 of a datetime that the server stores in its own time zone.
const char *const kMsEpochOf =
    "DATEDIFF_BIG(SECOND, '1970-01-01', DATEADD(MINUTE, DATEDIFF(MINUTE, GETDATE(), GETUTCDATE()), %1))";

// Objects of SQLite's own that every database file has.
const char *const kSqliteInternal = "name NOT LIKE 'sqlite\\_%' ESCAPE '\\'";

} // namespace

QString quoteIdent(DbType type, const QString &name)
{
    if (type == DbType::SqlServer) {
        QString escaped = name;
        escaped.replace(']', QLatin1String("]]"));
        return '[' + escaped + ']';
    }
    const QChar quote = type == DbType::MySql ? QLatin1Char('`') : QLatin1Char('"');
    QString escaped = name;
    escaped.replace(quote, QString(2, quote));
    return quote + escaped + quote;
}

QString qualified(DbType type, const QString &database, const QString &table)
{
    return database.isEmpty() ? quoteIdent(type, table) : quoteIdent(type, database) + '.' + quoteIdent(type, table);
}

QString literal(DbType type, const QVariant &value)
{
    if (!value.isValid() || value.isNull())
        return QStringLiteral("NULL");
    if (value.typeId() == QMetaType::QByteArray) {
        const QString hex = QString::fromLatin1(value.toByteArray().toHex());
        if (type == DbType::SqlServer)
            return QStringLiteral("0x") + hex;
        if (type == DbType::PostgreSql)
            return QStringLiteral("decode('%1', 'hex')").arg(hex);
        return QStringLiteral("X'") + hex + '\'';
    }
    const QString s = value.toString();
    switch (type) {
    case DbType::MySql: return mysqlLiteral(s);
    case DbType::PostgreSql: return postgresLiteral(s);
    case DbType::Sqlite: return standardLiteral(s);
    case DbType::SqlServer: return sqlServerLiteral(s);
    }
    return standardLiteral(s);
}

QString likeEscape(DbType type)
{
    // MySQL and PostgreSQL escape with a backslash unless told otherwise; SQLite has no default.
    return type == DbType::Sqlite || type == DbType::SqlServer ? QStringLiteral(" ESCAPE '\\'") : QString();
}

bool supports(DbType type, Feature feature)
{
    switch (feature) {
    case Feature::StructureEditing:
    case Feature::Triggers:
    case Feature::SqlDump:
        return type == DbType::MySql;
    case Feature::ProcessList:
    case Feature::CreateDatabase:
    case Feature::Routines:
        return type != DbType::Sqlite;
    case Feature::SwitchDatabase:
        // SQL Server has no session setting for the default schema.
        return type == DbType::MySql || type == DbType::PostgreSql;
    }
    return false;
}

QString databaseNoun(DbType type)
{
    return type == DbType::MySql ? QCoreApplication::translate("SqlDialect", "データベース")
                                 : QCoreApplication::translate("SqlDialect", "スキーマ");
}

QString use(DbType type, const QString &database)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("USE %1;").arg(quoteIdent(type, database));
    case DbType::PostgreSql:
        // public stays on the path so that extensions installed there keep working unqualified.
        if (database == QLatin1String("public"))
            return QStringLiteral("SET search_path TO \"public\";");
        return QStringLiteral("SET search_path TO %1, \"public\";").arg(quoteIdent(type, database));
    case DbType::Sqlite:
    case DbType::SqlServer: return {};
    }
    return {};
}

QString useServerDatabase(DbType type, const QString &serverDatabase)
{
    return type == DbType::SqlServer ? QStringLiteral("USE %1;").arg(quoteIdent(type, serverDatabase)) : QString();
}

QString currentDatabase(DbType type)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("SELECT DATABASE()");
    case DbType::PostgreSql: return QStringLiteral("SELECT current_schema()");
    case DbType::Sqlite: return QStringLiteral("SELECT 'main'");
    case DbType::SqlServer: return QStringLiteral("SELECT SCHEMA_NAME()");
    }
    return {};
}

bool selectsDatabase(DbType type, const QString &sql)
{
    static const QRegularExpression use(QStringLiteral("^\\s*use\\s"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression path(QStringLiteral("^\\s*set\\s+(session\\s+|local\\s+)?(search_path|schema)\\b"),
                                         QRegularExpression::CaseInsensitiveOption);
    // SQL Server has no default schema to select, but USE still moves the session to another database.
    if (type == DbType::SqlServer)
        return use.match(sql).hasMatch();
    if (!supports(type, Feature::SwitchDatabase))
        return false;
    return (type == DbType::MySql ? use : path).match(sql).hasMatch();
}

QString begin(DbType type)
{
    switch (type) {
    case DbType::Sqlite: return QStringLiteral("BEGIN;");
    case DbType::SqlServer: return QStringLiteral("BEGIN TRANSACTION;");
    default: return QStringLiteral("START TRANSACTION;");
    }
}

namespace {
// SQL Server has no default schema to select, so its statements name the schema.
QString named(DbType type, const QString &schema, const QString &table)
{
    return type == DbType::SqlServer ? qualified(type, schema, table) : quoteIdent(type, table);
}
} // namespace

QString truncate(DbType type, const QString &table, const QString &schema)
{
    if (type == DbType::Sqlite)
        return QStringLiteral("DELETE FROM %1;").arg(quoteIdent(type, table));
    return QStringLiteral("TRUNCATE TABLE %1;").arg(named(type, schema, table));
}

QString renameTable(DbType type, const QString &from, const QString &to, const QString &schema)
{
    if (type == DbType::SqlServer)
        return QStringLiteral("EXEC sp_rename %1, %2;").arg(sqlServerLiteral(qualified(type, schema, from)), sqlServerLiteral(to));
    if (type == DbType::MySql)
        return QStringLiteral("RENAME TABLE %1 TO %2;").arg(quoteIdent(type, from), quoteIdent(type, to));
    return QStringLiteral("ALTER TABLE %1 RENAME TO %2;").arg(quoteIdent(type, from), quoteIdent(type, to));
}

QStringList duplicateTable(DbType type, const QString &from, const QString &to, const QString &schema)
{
    const QString f = named(type, schema, from);
    const QString t = named(type, schema, to);
    switch (type) {
    case DbType::SqlServer:
        // Columns and rows; keys, indexes and defaults are not copied by SELECT INTO.
        return {QStringLiteral("SELECT * INTO %1 FROM %2;").arg(t, f)};
    case DbType::MySql:
        return {QStringLiteral("CREATE TABLE %1 LIKE %2;").arg(t, f), QStringLiteral("INSERT INTO %1 SELECT * FROM %2;").arg(t, f)};
    case DbType::PostgreSql:
        // Identity columns come along with INCLUDING ALL; their values are copied as they are.
        // The copy's identity sequences start over, so they are moved past the copied values,
        // or the next insert would collide with them.
        return {QStringLiteral("CREATE TABLE %1 (LIKE %2 INCLUDING ALL);").arg(t, f),
                QStringLiteral("INSERT INTO %1 OVERRIDING SYSTEM VALUE SELECT * FROM %2;").arg(t, f),
                QStringLiteral("DO $mage$ DECLARE r record; BEGIN "
                               "FOR r IN SELECT a.attname, pg_catalog.pg_get_serial_sequence(%1::regclass::text, a.attname) AS seq "
                               "FROM pg_catalog.pg_attribute a WHERE a.attrelid = %1::regclass AND a.attnum > 0 AND NOT a.attisdropped LOOP "
                               "IF r.seq IS NOT NULL THEN "
                               "EXECUTE format('SELECT pg_catalog.setval(%L, COALESCE((SELECT max(%I) FROM %s), 0) + 1, false)', "
                               "r.seq, r.attname, %1::regclass); "
                               "END IF; END LOOP; END $mage$;")
                    .arg(literal(type, t))};
    case DbType::Sqlite:
        return {QStringLiteral("CREATE TABLE %1 AS SELECT * FROM %2;").arg(t, f)};
    }
    return {};
}

QString createDatabase(DbType type, const QString &name)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("CREATE DATABASE %1;").arg(quoteIdent(type, name));
    case DbType::PostgreSql:
    case DbType::SqlServer: return QStringLiteral("CREATE SCHEMA %1;").arg(quoteIdent(type, name));
    case DbType::Sqlite: return {};
    }
    return {};
}

QString killProcess(DbType type, quint64 id)
{
    switch (type) {
    case DbType::MySql:
    case DbType::SqlServer: return QStringLiteral("KILL %1;").arg(id);
    case DbType::PostgreSql: return QStringLiteral("SELECT pg_terminate_backend(%1);").arg(id);
    case DbType::Sqlite: return {};
    }
    return {};
}

QString insertDefaults(DbType type, const QString &target)
{
    return type == DbType::MySql ? QStringLiteral("INSERT INTO %1 () VALUES ();").arg(target)
                                 : QStringLiteral("INSERT INTO %1 DEFAULT VALUES;").arg(target);
}

QString selectFirst(DbType type, const QString &target, int rows)
{
    if (type == DbType::SqlServer)
        return QStringLiteral("SELECT TOP (%1) * FROM %2;").arg(rows).arg(target);
    return QStringLiteral("SELECT * FROM %1 LIMIT %2;").arg(target).arg(rows);
}

QString hitCount(DbType type, const QString &target, const QString &where, int cap)
{
    if (type == DbType::SqlServer)
        return QStringLiteral("SELECT COUNT(*) FROM (SELECT TOP (%3) 1 AS x FROM %1 WHERE %2) AS hits;").arg(target, where).arg(cap);
    return QStringLiteral("SELECT COUNT(*) FROM (SELECT 1 FROM %1 WHERE %2 LIMIT %3) AS hits;").arg(target, where).arg(cap);
}

QString oneRowWhere(DbType type, const QString &target, const QString &where, QString *suffix)
{
    switch (type) {
    case DbType::MySql:
        *suffix = QStringLiteral(" LIMIT 1");
        return where;
    case DbType::PostgreSql:
        suffix->clear();
        return QStringLiteral("ctid = (SELECT ctid FROM %1 WHERE %2 LIMIT 1)").arg(target, where);
    case DbType::Sqlite:
        suffix->clear();
        return QStringLiteral("rowid = (SELECT rowid FROM %1 WHERE %2 LIMIT 1)").arg(target, where);
    case DbType::SqlServer:
        suffix->clear();
        return QStringLiteral("%%physloc%% = (SELECT TOP 1 %%physloc%% FROM %1 WHERE %2)").arg(target, where);
    }
    return where;
}

QString newTableTemplate(DbType type)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("CREATE TABLE `new_table` (\n"
                              "    `id` BIGINT AUTO_INCREMENT PRIMARY KEY,\n"
                              "    `created_at` DATETIME DEFAULT CURRENT_TIMESTAMP\n"
                              ");\n");
    case DbType::PostgreSql:
        return QStringLiteral("CREATE TABLE \"new_table\" (\n"
                              "    \"id\" BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,\n"
                              "    \"created_at\" TIMESTAMP DEFAULT CURRENT_TIMESTAMP\n"
                              ");\n");
    case DbType::Sqlite:
        return QStringLiteral("CREATE TABLE \"new_table\" (\n"
                              "    \"id\" INTEGER PRIMARY KEY AUTOINCREMENT,\n"
                              "    \"created_at\" TEXT DEFAULT CURRENT_TIMESTAMP\n"
                              ");\n");
    case DbType::SqlServer:
        return QStringLiteral("CREATE TABLE [new_table] (\n"
                              "    [id] BIGINT IDENTITY(1, 1) PRIMARY KEY,\n"
                              "    [created_at] DATETIME2 DEFAULT SYSDATETIME()\n"
                              ");\n");
    }
    return {};
}

QString newViewTemplate(DbType type)
{
    if (type == DbType::MySql)
        return QStringLiteral("CREATE VIEW `new_view` AS\nSELECT\n    1 AS `id`;\n");
    if (type == DbType::SqlServer)
        return QStringLiteral("CREATE VIEW [new_view] AS\nSELECT\n    1 AS [id];\n");
    return QStringLiteral("CREATE VIEW \"new_view\" AS\nSELECT\n    1 AS \"id\";\n");
}

QString newFunctionTemplate(DbType type)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("CREATE FUNCTION `new_function`(`x` INT)\n"
                              "RETURNS INT\n"
                              "DETERMINISTIC\n"
                              "RETURN `x`;\n");
    case DbType::PostgreSql:
        return QStringLiteral("CREATE FUNCTION \"new_function\"(x INT)\n"
                              "RETURNS INT\n"
                              "LANGUAGE sql\n"
                              "IMMUTABLE\n"
                              "AS $$\n"
                              "    SELECT x;\n"
                              "$$;\n");
    case DbType::SqlServer:
        return QStringLiteral("CREATE FUNCTION [new_function](@x INT)\n"
                              "RETURNS INT\n"
                              "AS\n"
                              "BEGIN\n"
                              "    RETURN @x;\n"
                              "END;\n");
    case DbType::Sqlite:
        return {};
    }
    return {};
}

QString databases(DbType type)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("SHOW DATABASES;");
    case DbType::PostgreSql:
        return QStringLiteral("SELECT nspname FROM pg_catalog.pg_namespace "
                              "WHERE nspname NOT LIKE 'pg\\_%' AND nspname <> 'information_schema' ORDER BY nspname;");
    case DbType::Sqlite: return QStringLiteral("SELECT name FROM pragma_database_list ORDER BY seq;");
    case DbType::SqlServer:
        // Fixed database roles have schemas with ids from 16384 on.
        return QStringLiteral("SELECT name FROM sys.schemas WHERE schema_id < 16384 "
                              "AND name NOT IN ('sys', 'INFORMATION_SCHEMA', 'guest') ORDER BY name;");
    }
    return {};
}

QString serverDatabases(DbType type)
{
    if (type != DbType::SqlServer)
        return {};
    return QStringLiteral("SELECT name FROM sys.databases WHERE state = 0 AND HAS_DBACCESS(name) = 1 ORDER BY name;");
}

QString schemasIn(DbType type, const QString &serverDatabase)
{
    if (type != DbType::SqlServer)
        return databases(type);
    return QStringLiteral("SELECT name FROM %1.sys.schemas WHERE schema_id < 16384 "
                          "AND name NOT IN ('sys', 'INFORMATION_SCHEMA', 'guest') ORDER BY name;")
        .arg(quoteIdent(type, serverDatabase));
}

QString tables(DbType type, const QString &database)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT TABLE_NAME, TABLE_TYPE FROM information_schema.TABLES "
                              "WHERE TABLE_SCHEMA = %1 ORDER BY TABLE_NAME;")
            .arg(lit(type, database));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT c.relname, CASE WHEN c.relkind IN ('v', 'm') THEN 'VIEW' ELSE 'BASE TABLE' END "
                              "FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                              "WHERE n.nspname = %1 AND c.relkind IN ('r', 'p', 'v', 'm', 'f') ORDER BY c.relname;")
            .arg(lit(type, database));
    case DbType::Sqlite:
        return QStringLiteral("SELECT name, CASE type WHEN 'view' THEN 'VIEW' ELSE 'BASE TABLE' END FROM %1.sqlite_master "
                              "WHERE type IN ('table', 'view') AND %2 ORDER BY name;")
            .arg(quoteIdent(type, database), QLatin1String(kSqliteInternal));
    case DbType::SqlServer:
        return QStringLiteral("SELECT o.name, CASE o.type WHEN 'V' THEN 'VIEW' ELSE 'BASE TABLE' END FROM sys.objects o "
                              "JOIN sys.schemas s ON s.schema_id = o.schema_id "
                              "WHERE s.name = %1 AND o.type IN ('U', 'V') AND o.is_ms_shipped = 0 ORDER BY o.name;")
            .arg(lit(type, database));
    }
    return {};
}

QString routines(DbType type, const QString &database)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT ROUTINE_NAME, ROUTINE_TYPE FROM information_schema.ROUTINES "
                              "WHERE ROUTINE_SCHEMA = %1 ORDER BY ROUTINE_NAME;")
            .arg(lit(type, database));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT p.proname, CASE p.prokind WHEN 'p' THEN 'PROCEDURE' ELSE 'FUNCTION' END "
                              "FROM pg_catalog.pg_proc p JOIN pg_catalog.pg_namespace n ON n.oid = p.pronamespace "
                              "WHERE n.nspname = %1 AND p.prokind IN ('f', 'p') ORDER BY p.proname;")
            .arg(lit(type, database));
    case DbType::SqlServer:
        return QStringLiteral("SELECT o.name, CASE o.type WHEN 'P' THEN 'PROCEDURE' ELSE 'FUNCTION' END FROM sys.objects o "
                              "JOIN sys.schemas s ON s.schema_id = o.schema_id "
                              "WHERE s.name = %1 AND o.type IN ('FN', 'IF', 'TF', 'P') AND o.is_ms_shipped = 0 ORDER BY o.name;")
            .arg(lit(type, database));
    case DbType::Sqlite:
        return {};
    }
    return {};
}

QString columns(DbType type, const QString &database)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT TABLE_NAME, COLUMN_NAME, COLUMN_TYPE FROM information_schema.COLUMNS "
                              "WHERE TABLE_SCHEMA = %1 ORDER BY TABLE_NAME, ORDINAL_POSITION;")
            .arg(lit(type, database));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT c.relname, a.attname, pg_catalog.format_type(a.atttypid, a.atttypmod) "
                              "FROM pg_catalog.pg_attribute a JOIN pg_catalog.pg_class c ON c.oid = a.attrelid "
                              "JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                              "WHERE n.nspname = %1 AND c.relkind IN ('r', 'p', 'v', 'm', 'f') AND a.attnum > 0 "
                              "AND NOT a.attisdropped ORDER BY c.relname, a.attnum;")
            .arg(lit(type, database));
    case DbType::Sqlite:
        return QStringLiteral("SELECT m.name, p.name, p.type FROM %1.sqlite_master m JOIN pragma_table_info(m.name, %2) p "
                              "WHERE m.type IN ('table', 'view') AND m.%3 ORDER BY m.name, p.cid;")
            .arg(quoteIdent(type, database), lit(type, database), QLatin1String(kSqliteInternal));
    case DbType::SqlServer:
        return QStringLiteral("SELECT o.name, c.name, %2 FROM sys.columns c JOIN sys.objects o ON o.object_id = c.object_id "
                              "JOIN sys.schemas s ON s.schema_id = o.schema_id JOIN sys.types t ON t.user_type_id = c.user_type_id "
                              "WHERE s.name = %1 AND o.type IN ('U', 'V') AND o.is_ms_shipped = 0 ORDER BY o.name, c.column_id;")
            .arg(lit(type, database), QLatin1String(kMsColumnType));
    }
    return {};
}

QString columnDetails(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT COLUMN_NAME, COLUMN_TYPE, CHARACTER_SET_NAME, COLLATION_NAME, IS_NULLABLE, "
                              "COLUMN_DEFAULT, COLUMN_COMMENT FROM information_schema.COLUMNS "
                              "WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2 ORDER BY ORDINAL_POSITION;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT a.attname, pg_catalog.format_type(a.atttypid, a.atttypmod), NULL, "
                              "CASE WHEN co.collname <> 'default' THEN co.collname END, "
                              "CASE WHEN a.attnotnull THEN 'NO' ELSE 'YES' END, "
                              "CASE WHEN a.attidentity = 'a' THEN 'GENERATED ALWAYS AS IDENTITY' "
                              "WHEN a.attidentity = 'd' THEN 'GENERATED BY DEFAULT AS IDENTITY' "
                              "ELSE pg_catalog.pg_get_expr(d.adbin, d.adrelid) END, "
                              "pg_catalog.col_description(a.attrelid, a.attnum) "
                              "FROM pg_catalog.pg_attribute a "
                              "LEFT JOIN pg_catalog.pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum "
                              "LEFT JOIN pg_catalog.pg_collation co ON co.oid = a.attcollation "
                              "WHERE a.attrelid = %1 AND a.attnum > 0 AND NOT a.attisdropped ORDER BY a.attnum;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT name, type, NULL, NULL, CASE WHEN \"notnull\" THEN 'NO' ELSE 'YES' END, dflt_value, NULL "
                              "FROM pragma_table_info(%1, %2) ORDER BY cid;")
            .arg(lit(type, table), lit(type, database));
    case DbType::SqlServer:
        return QStringLiteral("SELECT c.name, %2, NULL, c.collation_name, CASE WHEN c.is_nullable = 1 THEN 'YES' ELSE 'NO' END, "
                              "CASE WHEN c.is_identity = 1 THEN 'IDENTITY' ELSE dc.definition END, "
                              "CAST(ep.value AS nvarchar(max)) FROM sys.columns c JOIN sys.types t ON t.user_type_id = c.user_type_id "
                              "LEFT JOIN sys.default_constraints dc ON dc.parent_object_id = c.object_id AND dc.parent_column_id = c.column_id "
                              "LEFT JOIN sys.extended_properties ep ON ep.class = 1 AND ep.major_id = c.object_id "
                              "AND ep.minor_id = c.column_id AND ep.name = 'MS_Description' "
                              "WHERE c.object_id = %1 ORDER BY c.column_id;")
            .arg(msRelation(database, table), QLatin1String(kMsColumnType));
    }
    return {};
}

QString indexes(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT INDEX_NAME, NON_UNIQUE = 0, INDEX_NAME = 'PRIMARY', COLUMN_NAME, SEQ_IN_INDEX "
                              "FROM information_schema.STATISTICS WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2 "
                              "ORDER BY INDEX_NAME = 'PRIMARY' DESC, INDEX_NAME, SEQ_IN_INDEX;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT i.relname, ix.indisunique, ix.indisprimary, a.attname, k.n, (ix.indoption[k.n - 1] & 1) = 1 "
                              "FROM pg_catalog.pg_index ix JOIN pg_catalog.pg_class i ON i.oid = ix.indexrelid "
                              "CROSS JOIN LATERAL unnest(ix.indkey::int2[]) WITH ORDINALITY AS k(attnum, n) "
                              "LEFT JOIN pg_catalog.pg_attribute a ON a.attrelid = ix.indrelid AND a.attnum = k.attnum "
                              "WHERE ix.indrelid = %1 ORDER BY ix.indisprimary DESC, i.relname, k.n;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT il.name, il.\"unique\", il.origin = 'pk', ii.name, ii.seqno + 1, ii.\"desc\" "
                              "FROM pragma_index_list(%1, %2) il JOIN pragma_index_xinfo(il.name, %2) ii ON ii.key = 1 "
                              "ORDER BY il.origin = 'pk' DESC, il.name, ii.seqno;")
            .arg(lit(type, table), lit(type, database));
    case DbType::SqlServer:
        return QStringLiteral("SELECT i.name, i.is_unique, i.is_primary_key, c.name, ic.key_ordinal, ic.is_descending_key FROM sys.indexes i "
                              "JOIN sys.index_columns ic ON ic.object_id = i.object_id AND ic.index_id = i.index_id "
                              "JOIN sys.columns c ON c.object_id = ic.object_id AND c.column_id = ic.column_id "
                              "WHERE i.object_id = %1 AND i.index_id > 0 AND ic.is_included_column = 0 "
                              "ORDER BY i.is_primary_key DESC, i.name, ic.key_ordinal;")
            .arg(msRelation(database, table));
    }
    return {};
}

QString primaryKey(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT COLUMN_NAME FROM information_schema.KEY_COLUMN_USAGE "
                              "WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2 AND CONSTRAINT_NAME = 'PRIMARY' "
                              "ORDER BY ORDINAL_POSITION;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT a.attname FROM pg_catalog.pg_index ix "
                              "CROSS JOIN LATERAL unnest(ix.indkey::int2[]) WITH ORDINALITY AS k(attnum, n) "
                              "JOIN pg_catalog.pg_attribute a ON a.attrelid = ix.indrelid AND a.attnum = k.attnum "
                              "WHERE ix.indrelid = %1 AND ix.indisprimary ORDER BY k.n;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT name FROM pragma_table_info(%1, %2) WHERE pk > 0 ORDER BY pk;")
            .arg(lit(type, table), lit(type, database));
    case DbType::SqlServer:
        return QStringLiteral("SELECT c.name FROM sys.indexes i "
                              "JOIN sys.index_columns ic ON ic.object_id = i.object_id AND ic.index_id = i.index_id "
                              "JOIN sys.columns c ON c.object_id = ic.object_id AND c.column_id = ic.column_id "
                              "WHERE i.object_id = %1 AND i.is_primary_key = 1 ORDER BY ic.key_ordinal;")
            .arg(msRelation(database, table));
    }
    return {};
}

QString createTable(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("SHOW CREATE TABLE %1;").arg(qualified(type, database, table));
    case DbType::PostgreSql:
        // PostgreSQL keeps no CREATE TABLE text; this one is put together from the catalog.
        // Indexes that no constraint owns follow as statements of their own.
        return QStringLiteral(
                   "SELECT c.relname, CASE WHEN c.relkind IN ('v', 'm') THEN "
                   "'CREATE ' || CASE WHEN c.relkind = 'm' THEN 'MATERIALIZED ' ELSE '' END || 'VIEW ' "
                   "|| quote_ident(n.nspname) || '.' || quote_ident(c.relname) || E' AS\\n' "
                   "|| rtrim(pg_catalog.pg_get_viewdef(c.oid, true), ';') "
                   "ELSE 'CREATE TABLE ' || quote_ident(n.nspname) || '.' || quote_ident(c.relname) || E' (\\n' "
                   "|| array_to_string(array("
                   "SELECT '    ' || quote_ident(a.attname) || ' ' || pg_catalog.format_type(a.atttypid, a.atttypmod) "
                   "|| CASE WHEN a.attidentity = 'a' THEN ' GENERATED ALWAYS AS IDENTITY' "
                   "WHEN a.attidentity = 'd' THEN ' GENERATED BY DEFAULT AS IDENTITY' ELSE '' END "
                   "|| CASE WHEN a.attgenerated = 's' THEN ' GENERATED ALWAYS AS (' || pg_catalog.pg_get_expr(d.adbin, d.adrelid) || ') STORED' "
                   "WHEN d.adbin IS NOT NULL THEN ' DEFAULT ' || pg_catalog.pg_get_expr(d.adbin, d.adrelid) ELSE '' END "
                   "|| CASE WHEN a.attnotnull THEN ' NOT NULL' ELSE '' END "
                   "FROM pg_catalog.pg_attribute a "
                   "LEFT JOIN pg_catalog.pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum "
                   "WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped ORDER BY a.attnum) "
                   "|| array(SELECT '    CONSTRAINT ' || quote_ident(k.conname) || ' ' || pg_catalog.pg_get_constraintdef(k.oid) "
                   "FROM pg_catalog.pg_constraint k WHERE k.conrelid = c.oid AND k.contype <> 'n' "
                   "ORDER BY k.contype = 'p' DESC, k.conname), E',\\n') || E'\\n)' "
                   "|| COALESCE((SELECT string_agg(E';\\n' || pg_catalog.pg_get_indexdef(ix.indexrelid), '' ORDER BY ix.indexrelid) "
                   "FROM pg_catalog.pg_index ix WHERE ix.indrelid = c.oid AND NOT EXISTS ("
                   "SELECT 1 FROM pg_catalog.pg_constraint k WHERE k.conindid = ix.indexrelid AND k.conrelid = c.oid)), '') "
                   "END FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                   "WHERE c.oid = %1;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        // Indexes are stored as statements of their own, after the table's.
        return QStringLiteral("SELECT %1, group_concat(sql, ';' || char(10)) FROM (SELECT sql FROM %2.sqlite_master "
                              "WHERE tbl_name = %1 AND sql IS NOT NULL ORDER BY type <> 'table' AND type <> 'view', name);")
            .arg(lit(type, table), quoteIdent(type, database));
    case DbType::SqlServer:
        // SQL Server keeps no CREATE TABLE text either: a view has its definition, a table is put together
        // from its columns and primary key.
        return QStringLiteral(
                   "SELECT o.name, CASE WHEN o.type = 'V' THEN OBJECT_DEFINITION(o.object_id) ELSE "
                   "'CREATE TABLE ' + QUOTENAME(s.name) + '.' + QUOTENAME(o.name) + ' (' + CHAR(10) + "
                   "(SELECT STRING_AGG(CAST('    ' + QUOTENAME(c.name) + ' ' + %2 "
                   "+ CASE WHEN c.is_identity = 1 THEN ' IDENTITY(' + CAST(IDENT_SEED(%3) AS varchar(40)) + ',' "
                   "+ CAST(IDENT_INCR(%3) AS varchar(40)) + ')' ELSE '' END "
                   "+ CASE WHEN c.is_nullable = 1 THEN ' NULL' ELSE ' NOT NULL' END "
                   "+ CASE WHEN dc.definition IS NOT NULL THEN ' DEFAULT ' + dc.definition ELSE '' END AS nvarchar(max)), "
                   "',' + CHAR(10)) WITHIN GROUP (ORDER BY c.column_id) "
                   "FROM sys.columns c JOIN sys.types t ON t.user_type_id = c.user_type_id "
                   "LEFT JOIN sys.default_constraints dc ON dc.parent_object_id = c.object_id AND dc.parent_column_id = c.column_id "
                   "WHERE c.object_id = o.object_id) "
                   "+ ISNULL((SELECT ',' + CHAR(10) + '    CONSTRAINT ' + QUOTENAME(i.name) + ' PRIMARY KEY (' + "
                   "(SELECT STRING_AGG(CAST(QUOTENAME(kc.name) AS nvarchar(max)), ', ') WITHIN GROUP (ORDER BY ic.key_ordinal) "
                   "FROM sys.index_columns ic JOIN sys.columns kc ON kc.object_id = ic.object_id AND kc.column_id = ic.column_id "
                   "WHERE ic.object_id = i.object_id AND ic.index_id = i.index_id) + ')' "
                   "FROM sys.indexes i WHERE i.object_id = o.object_id AND i.is_primary_key = 1), '') "
                   "+ CHAR(10) + ')' END FROM sys.objects o JOIN sys.schemas s ON s.schema_id = o.schema_id WHERE o.object_id = %1;")
            .arg(msRelation(database, table), QLatin1String(kMsColumnType), sqlServerLiteral(qualified(type, database, table)));
    }
    return {};
}

QString tableSummary(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT DATA_LENGTH, INDEX_LENGTH, TABLE_ROWS, TABLE_COMMENT "
                              "FROM information_schema.TABLES WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT pg_catalog.pg_table_size(c.oid), pg_catalog.pg_indexes_size(c.oid), "
                              "GREATEST(c.reltuples, 0)::bigint, pg_catalog.obj_description(c.oid, 'pg_class') "
                              "FROM pg_catalog.pg_class c WHERE c.oid = %1;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT NULL, NULL, COUNT(*), NULL FROM %1;").arg(qualified(type, database, table));
    case DbType::SqlServer:
        return QStringLiteral("SELECT SUM(CASE WHEN ps.index_id < 2 THEN ps.in_row_data_page_count + ps.lob_used_page_count "
                              "+ ps.row_overflow_used_page_count ELSE 0 END) * 8192, "
                              "SUM(CASE WHEN ps.index_id >= 2 THEN ps.used_page_count ELSE 0 END) * 8192, "
                              "SUM(CASE WHEN ps.index_id < 2 THEN ps.row_count ELSE 0 END), "
                              "(SELECT CAST(value AS nvarchar(max)) FROM sys.extended_properties WHERE class = 1 "
                              "AND major_id = %1 AND minor_id = 0 AND name = 'MS_Description') "
                              "FROM sys.dm_db_partition_stats ps WHERE ps.object_id = %1;")
            .arg(msRelation(database, table));
    }
    return {};
}

QString tableOverview(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT ENGINE, TABLE_ROWS, DATA_LENGTH, INDEX_LENGTH, TABLE_COLLATION, TABLE_COMMENT, "
                              "UNIX_TIMESTAMP(CREATE_TIME), UNIX_TIMESTAMP(UPDATE_TIME) FROM information_schema.TABLES "
                              "WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT am.amname, GREATEST(c.reltuples, 0)::bigint, pg_catalog.pg_table_size(c.oid), "
                              "pg_catalog.pg_indexes_size(c.oid), NULL, pg_catalog.obj_description(c.oid, 'pg_class'), NULL, NULL "
                              "FROM pg_catalog.pg_class c LEFT JOIN pg_catalog.pg_am am ON am.oid = c.relam WHERE c.oid = %1;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT NULL, COUNT(*), NULL, NULL, NULL, NULL, NULL, NULL FROM %1;")
            .arg(qualified(type, database, table));
    case DbType::SqlServer:
        return QStringLiteral("SELECT NULL, SUM(CASE WHEN ps.index_id < 2 THEN ps.row_count ELSE 0 END), "
                              "SUM(CASE WHEN ps.index_id < 2 THEN ps.in_row_data_page_count + ps.lob_used_page_count "
                              "+ ps.row_overflow_used_page_count ELSE 0 END) * 8192, "
                              "SUM(CASE WHEN ps.index_id >= 2 THEN ps.used_page_count ELSE 0 END) * 8192, "
                              "CAST(DATABASEPROPERTYEX(DB_NAME(), 'Collation') AS nvarchar(128)), "
                              "(SELECT CAST(value AS nvarchar(max)) FROM sys.extended_properties WHERE class = 1 "
                              "AND major_id = %1 AND minor_id = 0 AND name = 'MS_Description'), "
                              "(SELECT %2 FROM sys.objects WHERE object_id = %1), (SELECT %3 FROM sys.objects WHERE object_id = %1) "
                              "FROM sys.dm_db_partition_stats ps WHERE ps.object_id = %1;")
            .arg(msRelation(database, table), QString(kMsEpochOf).arg(QStringLiteral("create_date")),
                 QString(kMsEpochOf).arg(QStringLiteral("modify_date")));
    }
    return {};
}

QString tableFacts(DbType type, const QString &database, const QString &table)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT ENGINE, AUTO_INCREMENT, TABLE_ROWS, UNIX_TIMESTAMP(CREATE_TIME) FROM information_schema.TABLES "
                              "WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2;")
            .arg(lit(type, database), lit(type, table));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT am.amname, NULL, GREATEST(c.reltuples, 0)::bigint, NULL "
                              "FROM pg_catalog.pg_class c LEFT JOIN pg_catalog.pg_am am ON am.oid = c.relam WHERE c.oid = %1;")
            .arg(pgRelation(database, table));
    case DbType::Sqlite:
        return QStringLiteral("SELECT NULL, NULL, COUNT(*), NULL FROM %1;").arg(qualified(type, database, table));
    case DbType::SqlServer:
        return QStringLiteral("SELECT NULL, CAST(IDENT_CURRENT(%2) AS bigint), "
                              "(SELECT SUM(row_count) FROM sys.dm_db_partition_stats WHERE object_id = %1 AND index_id < 2), "
                              "(SELECT %3 FROM sys.objects WHERE object_id = %1);")
            .arg(msRelation(database, table), sqlServerLiteral(qualified(type, database, table)),
                 QString(kMsEpochOf).arg(QStringLiteral("create_date")));
    }
    return {};
}

QString textColumns(DbType type, const QString &database)
{
    switch (type) {
    case DbType::MySql:
        return QStringLiteral("SELECT c.TABLE_NAME, c.COLUMN_NAME FROM information_schema.COLUMNS c "
                              "JOIN information_schema.TABLES t ON t.TABLE_SCHEMA = c.TABLE_SCHEMA AND t.TABLE_NAME = c.TABLE_NAME "
                              "WHERE c.TABLE_SCHEMA = %1 AND t.TABLE_TYPE = 'BASE TABLE' "
                              "AND c.DATA_TYPE IN ('char', 'varchar', 'tinytext', 'text', 'mediumtext', 'longtext') "
                              "ORDER BY c.TABLE_NAME, c.ORDINAL_POSITION;")
            .arg(lit(type, database));
    case DbType::PostgreSql:
        return QStringLiteral("SELECT c.relname, a.attname FROM pg_catalog.pg_attribute a "
                              "JOIN pg_catalog.pg_class c ON c.oid = a.attrelid "
                              "JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
                              "WHERE n.nspname = %1 AND c.relkind IN ('r', 'p') AND a.attnum > 0 AND NOT a.attisdropped "
                              "AND a.atttypid IN ('text'::regtype, 'varchar'::regtype, 'bpchar'::regtype) "
                              "ORDER BY c.relname, a.attnum;")
            .arg(lit(type, database));
    case DbType::Sqlite:
        return QStringLiteral("SELECT m.name, p.name FROM %1.sqlite_master m JOIN pragma_table_info(m.name, %2) p "
                              "WHERE m.type = 'table' AND m.%3 AND (upper(p.type) LIKE '%CHAR%' OR upper(p.type) LIKE '%TEXT%' "
                              "OR upper(p.type) LIKE '%CLOB%' OR p.type = '') ORDER BY m.name, p.cid;")
            .arg(quoteIdent(type, database), lit(type, database), QLatin1String(kSqliteInternal));
    case DbType::SqlServer:
        // text, ntext, char, varchar, nchar, nvarchar
        return QStringLiteral("SELECT o.name, c.name FROM sys.columns c JOIN sys.objects o ON o.object_id = c.object_id "
                              "JOIN sys.schemas s ON s.schema_id = o.schema_id "
                              "WHERE s.name = %1 AND o.type = 'U' AND o.is_ms_shipped = 0 "
                              "AND c.system_type_id IN (35, 99, 167, 175, 231, 239) ORDER BY o.name, c.column_id;")
            .arg(lit(type, database));
    }
    return {};
}

QString processList(DbType type)
{
    switch (type) {
    case DbType::MySql: return QStringLiteral("SHOW FULL PROCESSLIST;");
    case DbType::PostgreSql:
        return QStringLiteral("SELECT pid, usename, COALESCE(client_addr::text, 'local'), datname, backend_type, "
                              "COALESCE(EXTRACT(EPOCH FROM now() - query_start)::bigint, 0), state, query "
                              "FROM pg_catalog.pg_stat_activity WHERE backend_type = 'client backend' ORDER BY pid;");
    case DbType::SqlServer:
        return QStringLiteral("SELECT s.session_id, s.login_name, s.host_name, DB_NAME(s.database_id), r.command, "
                              "ISNULL(DATEDIFF(SECOND, r.start_time, GETDATE()), 0), s.status, t.text "
                              "FROM sys.dm_exec_sessions s LEFT JOIN sys.dm_exec_requests r ON r.session_id = s.session_id "
                              "OUTER APPLY sys.dm_exec_sql_text(r.sql_handle) t WHERE s.is_user_process = 1 ORDER BY s.session_id;");
    case DbType::Sqlite: return {};
    }
    return {};
}

} // namespace SqlDialect
