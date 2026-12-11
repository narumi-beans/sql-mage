#pragma once

#include "core/QueryResult.h"

#include <QByteArray>
#include <QDateTime>
#include <QIODevice>
#include <QList>
#include <QString>

// The text of a SQL dump (writer) and the statements of a SQL script (splitter).
// Pure: no connection, no files beyond the device handed in.
namespace SqlDump {

// ---- Writing ------------------------------------------------------------------------

struct Header {
    QString database;
    QString server;  // "MySQL 8.4.3"
    QDateTime at;
};

// Comment block and the session settings a dump needs to load back unchanged:
// utf8mb4, UTC for TIMESTAMP values, a permissive sql_mode (zero dates, explicit 0 in
// AUTO_INCREMENT columns, backslash escapes) and no foreign key checks.
QByteArray header(const Header &header);
// Restores what header() changed.
QByteArray footer();

// "--\n-- title\n--\n\n"
QByteArray sectionComment(const QString &title);

// DROP TABLE IF EXISTS + the CREATE TABLE statement as SHOW CREATE TABLE prints it.
QByteArray tableStructure(const QString &table, const QString &createStatement);
// A stand-in with the view's column names, so that views can be created in any order.
QByteArray viewPlaceholder(const QString &view, const QStringList &columns);
QByteArray viewStructure(const QString &view, const QString &createStatement);
// DROP ... IF EXISTS + the statement between DELIMITER lines, as its body contains ';'.
// kind is TRIGGER, PROCEDURE or FUNCTION.
QByteArray routine(const QString &kind, const QString &name, const QString &createStatement);

// True for the EXTRA value information_schema.COLUMNS gives a generated column
// ("VIRTUAL GENERATED", "STORED GENERATED"), which cannot be inserted into.
// "DEFAULT_GENERATED" (an expression default) is an ordinary column.
bool isGeneratedColumn(const QString &extra);

// NULL, 0x.. for bytes, the bare text for numbers, otherwise a quoted string in which
// quote, backslash, NUL, newline, carriage return and Ctrl-Z are escaped.
QByteArray valueLiteral(const QVariant &cell, bool numeric);

// Multi-row INSERT statements for one table, each at most maxStatementBytes long
// (a single row longer than that still gets its own statement).
class InsertWriter {
public:
    static constexpr int kDefaultMaxStatementBytes = 1024 * 1024;

    InsertWriter(QIODevice *out, const QString &table, const QList<ColumnInfo> &columns,
                 int maxStatementBytes = kDefaultMaxStatementBytes);

    void row(const Row &row);
    void end();
    qint64 rowCount() const { return m_rows; }

private:
    QIODevice *m_out;
    QByteArray m_head;
    QList<ColumnInfo> m_columns;
    int m_maxBytes;
    int m_statementBytes = 0;  // 0: no statement is open
    qint64 m_rows = 0;
};

// ---- Reading ------------------------------------------------------------------------

// Splits a script into statements while its bytes arrive, the way the mysql client does:
// the delimiter (';' until a DELIMITER line changes it) ends a statement unless it sits
// in a string, a quoted identifier or a comment. /*! ... */ is not a comment: the server
// executes it. Comments before a statement are dropped; DELIMITER lines are consumed.
// Memory use is bounded by the longest statement.
class StatementSplitter {
public:
    struct Statement {
        QByteArray sql;   // without the delimiter
        qint64 line = 0;  // 1-based line of its first byte
    };

    void feed(const QByteArray &bytes);
    // Call once after the last feed(): a final statement need not end with the delimiter.
    void finish();
    // The next complete statement, or false when more input is needed (or none is left).
    bool next(Statement *statement);

private:
    enum class State { Normal, SingleQuoted, DoubleQuoted, Backticked, LineComment, BlockComment };

    bool atDelimiterLine(bool *needMore) const;
    void compact();

    QByteArray m_buffer;
    int m_pos = 0;     // next byte to look at
    int m_start = -1;  // first byte of the statement being read, -1 before it
    State m_state = State::Normal;
    QByteArray m_delimiter = ";";
    qint64 m_line = 1;  // line of m_buffer[m_pos]
    qint64 m_startLine = 0;
    bool m_finished = false;
};

} // namespace SqlDump
