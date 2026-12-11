#pragma once

#include "core/DbType.h"
#include "core/QueryResult.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// Context-aware completion for the SQL editor. Pure: the caller supplies the schema.
namespace SqlCompletion {

enum class Kind { Column, Table, View, Database, Keyword, Function };

struct Column {
    QString name;
    QString type;  // COLUMN_TYPE, e.g. "varchar(20)"
};

struct Table {
    QString name;
    bool view = false;
    QList<Column> columns;  // in ordinal position
};

struct SchemaSnapshot {
    QStringList databases;                // every database on the server
    QHash<QString, QList<Table>> tables;  // loaded databases only; each list sorted by name
    DbType type = DbType::MySql;          // how names are quoted and the text is tokenized
};

// tables: (TABLE_NAME, TABLE_TYPE) ordered by name.
// columns: (TABLE_NAME, COLUMN_NAME, COLUMN_TYPE) ordered by table name, then ordinal position.
QList<Table> tablesFromRows(const QList<Row> &tables, const QList<Row> &columns);

struct Candidate {
    QString text;        // as listed
    Kind kind;
    QString detail;      // column type; empty otherwise
    QString insertText;  // upper-cased keyword, or the identifier with backticks where it needs them
};

enum class Trigger {
    Typing,  // offered only for an identifier of 2+ characters or after a '.'
    Manual,  // Ctrl+Space: offered anywhere outside strings and comments
};

struct Completion {
    int replaceStart = 0;  // [replaceStart, replaceEnd) of the text is replaced by insertText
    int replaceEnd = 0;
    QList<Candidate> candidates;  // best first
    // Databases the statement refers to that the snapshot has not loaded yet.
    QStringList missingDatabases;
};

// Only the statement under the cursor is looked at.
Completion complete(const QString &text, int cursor, const SchemaSnapshot &snapshot, const QString &currentDatabase,
                    Trigger trigger = Trigger::Typing);

} // namespace SqlCompletion
