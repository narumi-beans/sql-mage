#pragma once

#include "core/DbType.h"

#include <QString>
#include <QStringList>
#include <QVariant>

// What differs between MySQL, PostgreSQL, SQLite and SQL Server in the SQL MAGE writes itself.
//
// The workspace keeps MySQL's two levels, database and table. A PostgreSQL connection is to
// one database, and the level MAGE calls "database" is its schemas (SQL Server's likewise); an SQLite connection is
// to one file, whose schemas are "main" and whatever is attached.
//
// The catalog queries return the same columns for every type, in the order given here, so
// that one piece of code reads the answer.
namespace SqlDialect {

QString quoteIdent(DbType type, const QString &name);                          // `a` or "a"
QString qualified(DbType type, const QString &database, const QString &table);  // database may be empty
// NULL, a binary literal for QByteArray, otherwise a string literal.
QString literal(DbType type, const QVariant &value);
// Appended to a LIKE whose pattern escapes with a backslash (SqlText::escapeLike).
QString likeEscape(DbType type);

enum class Feature {
    StructureEditing,  // the structure tab edits through ALTER TABLE
    Triggers,          // the triggers dialog
    ProcessList,
    SqlDump,           // export to a .sql script with structure
    CreateDatabase,
    Routines,          // functions and procedures in the sidebar
    SwitchDatabase,    // a statement selects another database (USE, SET search_path)
};
bool supports(DbType type, Feature feature);

// The word for the "database" level in this type: database, schema.
QString databaseNoun(DbType type);

// --- statements -------------------------------------------------------------------------
QString use(DbType type, const QString &database);  // empty when the type has none (SQLite)
QString currentDatabase(DbType type);               // one row, one column
// Whether a statement selects another database: USE (MySQL), SET search_path / SET SCHEMA
// (PostgreSQL). Always false without Feature::SwitchDatabase.
bool selectsDatabase(DbType type, const QString &sql);
QString begin(DbType type);
// Tables are named without their database: the statements run in the current one. SQL Server has no
// current schema to select, so it takes the schema the table is in.
QString truncate(DbType type, const QString &table, const QString &schema = {});
QString renameTable(DbType type, const QString &from, const QString &to, const QString &schema = {});
QStringList duplicateTable(DbType type, const QString &from, const QString &to, const QString &schema = {});
QString createDatabase(DbType type, const QString &name);
QString killProcess(DbType type, quint64 id);
// The first `rows` rows of a table: LIMIT, or TOP for SQL Server. target is a quoted, possibly qualified name.
QString selectFirst(DbType type, const QString &target, int rows);
// How many of the first `cap` rows of a table match the condition.
QString hitCount(DbType type, const QString &target, const QString &where, int cap);
// A row of nothing but default values; target is a quoted, possibly qualified table name.
QString insertDefaults(DbType type, const QString &target);

// For an UPDATE or DELETE on a table without a key, which must touch one row only:
// MySQL appends LIMIT 1; the others match the row's physical address.
// Returns the WHERE condition to use and sets *suffix to what follows it.
QString oneRowWhere(DbType type, const QString &target, const QString &where, QString *suffix);

// Templates opened in a new SQL editor.
QString newTableTemplate(DbType type);
QString newViewTemplate(DbType type);
QString newFunctionTemplate(DbType type);  // empty without Feature::Routines

// --- catalog ----------------------------------------------------------------------------
QString databases(DbType type);                                         // name
// SQL Server only: the databases of the server, and the schemas of one of them (what databases() lists
// for the database the connection is in).
QString serverDatabases(DbType type);                                   // name
QString schemasIn(DbType type, const QString &serverDatabase);          // name
QString useServerDatabase(DbType type, const QString &serverDatabase);  // SQL Server: USE [db];
QString tables(DbType type, const QString &database);                   // name, 'BASE TABLE' | 'VIEW'
QString routines(DbType type, const QString &database);                 // name, 'FUNCTION' | 'PROCEDURE'
QString columns(DbType type, const QString &database);                  // table, column, type
// name, type, character set, collation, 'YES' | 'NO' (nullable), default, comment
QString columnDetails(DbType type, const QString &database, const QString &table);
// index name, unique (0/1, t/f), primary (0/1, t/f), column (NULL for an expression), position
QString indexes(DbType type, const QString &database, const QString &table);
QString primaryKey(DbType type, const QString &database, const QString &table);  // column, in key order
// name, definition: the CREATE TABLE / CREATE VIEW text (SHOW CREATE TABLE's layout)
QString createTable(DbType type, const QString &database, const QString &table);
// data size, index size, row estimate, comment
QString tableSummary(DbType type, const QString &database, const QString &table);
// engine, row estimate, data size, index size, collation, comment, created, updated (epoch seconds)
QString tableOverview(DbType type, const QString &database, const QString &table);
// engine, next auto increment value, row estimate, created (epoch seconds)
QString tableFacts(DbType type, const QString &database, const QString &table);
QString textColumns(DbType type, const QString &database);              // table, column; base tables only
// id, user, host, database, command, time, state, statement
QString processList(DbType type);

} // namespace SqlDialect
