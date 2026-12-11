#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

// A cell is QVariant: invalid = SQL NULL, QString = text, QByteArray = binary.
using Row = QVector<QVariant>;

struct ColumnInfo {
    QString name;
    QString table;      // originating table, empty for expressions
    bool numeric = false;
    bool binary = false;
    bool primaryKey = false;
    bool autoIncrement = false;
    bool notNull = false;
};

// What became of a statement on the wire. Anything but Answered means the connection is gone.
enum class Delivery {
    Answered,  // the server replied (with a result or an error)
    NotSent,   // the connection was already dead: the server never saw the statement
    Unknown,   // sent, but the connection broke before the reply: it may or may not have run
};

inline QList<bool> numericFlags(const QList<ColumnInfo> &columns)
{
    QList<bool> flags;
    for (const ColumnInfo &c : columns)
        flags << c.numeric;
    return flags;
}

// The few failures the application reacts to, whatever server reported them.
enum class ErrorKind {
    Other,
    UnknownColumn,    // MySQL 1054, PostgreSQL 42703, SQLite "no such column"
    UnknownDatabase,  // MySQL 1049, PostgreSQL 3D000 / 3F000
    EmptyQuery,       // the statement was only a comment
};

struct QueryResult {
    QString sql;
    QString error;            // empty on success
    unsigned int errorCode = 0;  // MySQL error number, SQLite result code; 0 for PostgreSQL
    QString sqlState;            // PostgreSQL SQLSTATE, e.g. "42703"
    ErrorKind errorKind = ErrorKind::Other;
    Delivery delivery = Delivery::Answered;
    bool hasResultSet = false;
    QList<ColumnInfo> columns;
    QList<Row> rows;
    bool truncated = false;   // the server had more rows than were read (row limit, or the reader stopped)
    quint64 affectedRows = 0;
    qint64 elapsedMs = 0;

    bool ok() const { return error.isEmpty(); }
    // "ERROR 1054" / "ERROR 42703"; empty when the server gave no code.
    QString errorLabel() const
    {
        if (!sqlState.isEmpty())
            return QStringLiteral("ERROR ") + sqlState;
        return errorCode ? QStringLiteral("ERROR %1").arg(errorCode) : QString();
    }
    // The one table every column comes from; empty for an expression or a join.
    QString sourceTable() const
    {
        QString table;
        for (const ColumnInfo &c : columns) {
            if (c.table.isEmpty() || (!table.isEmpty() && c.table != table))
                return {};
            table = c.table;
        }
        return table;
    }
    QList<bool> numericFlags() const { return ::numericFlags(columns); }
    QStringList columnNames() const
    {
        QStringList names;
        for (const auto &c : columns)
            names << c.name;
        return names;
    }
};
