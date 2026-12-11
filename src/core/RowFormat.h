#pragma once

#include "core/DbType.h"
#include "core/QueryResult.h"

#include <QIODevice>
#include <QList>
#include <QString>
#include <QStringList>

struct TableRef {
    QString database;
    QString table;
    DbType type = DbType::MySql;  // the SQL dialect statements about the table are written in
};

// SPEC §6.5 record menu: コピー / 列名付きでコピー / 形式を指定してコピー.
enum class RowFormat { Tsv, TsvWithHeader, Csv, Json, Markdown, Insert, Update };

namespace RowFormatter {

QString displayText(const QVariant &cell);  // "NULL" for null, hex for binary
// What a grid shows in place of a value it cannot show as text: "NULL", or "EMPTY" for an empty
// string so that the two can be told apart. Empty for any other value.
QString placeholder(const QVariant &cell);
QString format(RowFormat format, const QStringList &columns, const QList<Row> &rows,
               const TableRef &table = {}, const QStringList &keyColumns = {},
               const QList<bool> &numeric = {});  // numeric: per column, JSON writes its values as numbers

} // namespace RowFormatter

// How a data export is written. The defaults give the plain comma-separated file.
struct ExportOptions {
    enum class NullText { Empty, Keyword, Backslash };  // "", NULL, \N

    QChar delimiter = QLatin1Char(',');  // CSV
    QChar quote = QLatin1Char('"');      // CSV; a null QChar quotes nothing
    bool header = true;                  // CSV
    NullText nullText = NullText::Empty; // CSV; JSON always has null, SQL always NULL
    bool crlf = false;                   // line ends
    bool bom = false;                    // UTF-8 byte order mark first
    QStringList columns;                 // the ones to write, in the result's order; empty: all
    TableRef table;                      // SQL: the INSERT target
};

// Writes rows to a device one at a time, for results too large to format in memory.
// With default options the bytes are those of RowFormatter::format(format, columns, rows) plus
// a final newline.
class RowWriter {
public:
    // format is RowFormat::Csv, Json or Insert.
    RowWriter(RowFormat format, QIODevice *out, const ExportOptions &options = {});

    void begin(const QStringList &columns, const QList<bool> &numeric = {});
    void row(const Row &row);
    void end();
    qint64 rowCount() const { return m_rows; }

private:
    void line(const QString &text);

    RowFormat m_format;
    QIODevice *m_out;
    ExportOptions m_options;
    QList<int> m_keep;      // indexes of the columns written
    QStringList m_columns;  // their names
    QList<bool> m_numeric;  // whether each is numeric
    QString m_insertHead;
    qint64 m_rows = 0;
};
