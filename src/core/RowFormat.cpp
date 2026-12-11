#include "core/RowFormat.h"

#include "core/SqlText.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace RowFormatter {

namespace {

QString csvField(const QVariant &cell, const ExportOptions &o)
{
    if (!cell.isValid() || cell.isNull()) {
        switch (o.nullText) {
        case ExportOptions::NullText::Keyword: return QStringLiteral("NULL");
        case ExportOptions::NullText::Backslash: return QStringLiteral("\\N");
        case ExportOptions::NullText::Empty: return {};
        }
    }
    QString s = displayText(cell);
    if (!o.quote.isNull()
        && (s.contains(o.delimiter) || s.contains(o.quote) || s.contains('\n') || s.contains('\r'))) {
        s.replace(o.quote, QString(2, o.quote));
        s = o.quote + s + o.quote;
    }
    return s;
}

template <typename Cells>
QString csvLine(const Cells &cells, const ExportOptions &o)
{
    QStringList fields;
    for (const auto &c : cells)
        fields << csvField(c, o);
    return fields.join(o.delimiter);
}

QString insertStatement(const QString &head, const Row &row, DbType type)
{
    QStringList vals;
    for (const QVariant &c : row)
        vals << SqlText::literal(c, type);
    return head + vals.join(QLatin1String(", ")) + QLatin1String(");");
}

QString insertHead(const TableRef &table, const QStringList &columns)
{
    QStringList cols;
    for (const QString &c : columns)
        cols << SqlText::quoteIdent(c, table.type);
    const QString target =
        SqlText::qualified(table.database, table.table.isEmpty() ? QStringLiteral("table") : table.table, table.type);
    return QStringLiteral("INSERT INTO %1 (%2) VALUES (").arg(target, cols.join(QLatin1String(", ")));
}

QString tsvField(const QVariant &cell)
{
    QString s = displayText(cell);
    s.replace('\t', ' ');
    s.replace('\n', ' ');
    return s;
}

QString mdField(const QVariant &cell)
{
    QString s = displayText(cell);
    s.replace('|', QLatin1String("\\|"));
    s.replace('\n', QLatin1String("<br>"));
    return s;
}

QString jsonString(const QString &text)
{
    QString quoted = QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact));
    return quoted.mid(1, quoted.size() - 2);
}

// A numeric column's text is written as a JSON number when it is one (MySQL's NaN-free DECIMAL, INT, FLOAT).
QString jsonValue(const QVariant &cell, bool numeric)
{
    if (!cell.isValid() || cell.isNull())
        return QStringLiteral("null");
    const QString text = displayText(cell);
    static const QRegularExpression number(QStringLiteral("^-?(0|[1-9][0-9]*)(\\.[0-9]+)?([eE][+-]?[0-9]+)?$"));
    if (numeric && cell.typeId() != QMetaType::QByteArray && number.match(text).hasMatch())
        return text;
    return jsonString(text);
}

// QJsonObject would sort the keys and merge equal names; this keeps the column order, indented like
// QJsonDocument::Indented, without the final newline.
QString jsonObject(const QStringList &columns, const QList<bool> &numeric, const Row &row)
{
    QStringList members;
    for (int i = 0; i < columns.size(); ++i)
        members << QStringLiteral("    ") + jsonString(columns[i]) + QStringLiteral(": ") + jsonValue(row.value(i), numeric.value(i));
    return members.isEmpty() ? QStringLiteral("{\n}") : QStringLiteral("{\n") + members.join(QStringLiteral(",\n")) + QStringLiteral("\n}");
}

QString keyPredicate(const QStringList &columns, const Row &row, const QStringList &keyColumns, DbType type)
{
    const QStringList &keys = keyColumns.isEmpty() ? columns : keyColumns;
    QStringList parts;
    for (const QString &k : keys) {
        const int i = columns.indexOf(k);
        if (i < 0)
            continue;
        const QVariant v = row.value(i);
        parts << SqlText::quoteIdent(k, type)
                     + ((!v.isValid() || v.isNull()) ? QStringLiteral(" IS NULL") : QStringLiteral(" = ") + SqlText::literal(v, type));
    }
    return parts.join(QLatin1String(" AND "));
}

} // namespace

QString displayText(const QVariant &cell)
{
    if (!cell.isValid() || cell.isNull())
        return QStringLiteral("NULL");
    if (cell.typeId() == QMetaType::QByteArray)
        return QStringLiteral("0x") + QString::fromLatin1(cell.toByteArray().toHex()).toUpper();
    return cell.toString();
}

QString placeholder(const QVariant &cell)
{
    if (!cell.isValid() || cell.isNull())
        return QStringLiteral("NULL");
    if (cell.typeId() != QMetaType::QByteArray && cell.toString().isEmpty())
        return QStringLiteral("EMPTY");
    return {};
}

QString format(RowFormat fmt, const QStringList &columns, const QList<Row> &rows, const TableRef &table,
               const QStringList &keyColumns, const QList<bool> &numeric)
{
    QStringList lines;
    const ExportOptions csv;
    const QString target =
        SqlText::qualified(table.database, table.table.isEmpty() ? QStringLiteral("table") : table.table, table.type);
    switch (fmt) {
    case RowFormat::TsvWithHeader:
        lines << columns.join('\t');
        [[fallthrough]];
    case RowFormat::Tsv:
        for (const Row &row : rows) {
            QStringList f;
            for (const QVariant &c : row)
                f << tsvField(c);
            lines << f.join('\t');
        }
        break;
    case RowFormat::Csv:
        lines << csvLine(columns, csv);
        for (const Row &row : rows)
            lines << csvLine(row, csv);
        break;
    case RowFormat::Json: {
        if (rows.isEmpty())
            return QStringLiteral("[\n]");
        QStringList objects;
        for (const Row &row : rows)
            objects << QStringLiteral("    ") + jsonObject(columns, numeric, row).replace('\n', QLatin1String("\n    "));
        return QStringLiteral("[\n") + objects.join(QStringLiteral(",\n")) + QStringLiteral("\n]");
    }
    case RowFormat::Markdown: {
        QStringList header, rule;
        for (const QString &c : columns) {
            header << mdField(c);
            rule << QStringLiteral("---");
        }
        lines << "| " + header.join(" | ") + " |";
        lines << "| " + rule.join(" | ") + " |";
        for (const Row &row : rows) {
            QStringList f;
            for (const QVariant &c : row)
                f << mdField(c);
            lines << "| " + f.join(" | ") + " |";
        }
        break;
    }
    case RowFormat::Insert: {
        const QString head = insertHead(table, columns);
        for (const Row &row : rows)
            lines << insertStatement(head, row, table.type);
        break;
    }
    case RowFormat::Update:
        for (const Row &row : rows) {
            QStringList sets;
            for (int i = 0; i < columns.size(); ++i)
                if (!keyColumns.contains(columns[i]))
                    sets << SqlText::quoteIdent(columns[i], table.type) + " = " + SqlText::literal(row.value(i), table.type);
            lines << QStringLiteral("UPDATE %1 SET %2 WHERE %3;")
                         .arg(target, sets.join(", "), keyPredicate(columns, row, keyColumns, table.type));
        }
        break;
    }
    return lines.join('\n');
}

} // namespace RowFormatter

RowWriter::RowWriter(RowFormat format, QIODevice *out, const ExportOptions &options)
    : m_format(format), m_out(out), m_options(options)
{
    Q_ASSERT(format == RowFormat::Csv || format == RowFormat::Json || format == RowFormat::Insert);
}

void RowWriter::line(const QString &text)
{
    m_out->write(text.toUtf8());
    m_out->write(m_options.crlf ? "\r\n" : "\n");
}

void RowWriter::begin(const QStringList &columns, const QList<bool> &numeric)
{
    for (int i = 0; i < columns.size(); ++i) {
        if (m_options.columns.isEmpty() || m_options.columns.contains(columns[i])) {
            m_keep << i;
            m_columns << columns[i];
            m_numeric << numeric.value(i);
        }
    }
    if (m_options.bom)
        m_out->write("\xEF\xBB\xBF");
    switch (m_format) {
    case RowFormat::Json: m_out->write("["); break;
    case RowFormat::Insert: m_insertHead = RowFormatter::insertHead(m_options.table, m_columns); break;
    default:
        if (m_options.header)
            line(RowFormatter::csvLine(m_columns, m_options));
    }
}

void RowWriter::row(const Row &row)
{
    Row kept;
    for (int i : m_keep)
        kept << row.value(i);
    if (m_format == RowFormat::Csv) {
        line(RowFormatter::csvLine(kept, m_options));
    } else if (m_format == RowFormat::Insert) {
        line(RowFormatter::insertStatement(m_insertHead, kept, m_options.table.type));
    } else {
        // One element of QJsonDocument's indented array: the object's own lines, one level in.
        QByteArray object = RowFormatter::jsonObject(m_columns, m_numeric, kept).toUtf8();
        QByteArray text = (m_rows == 0 ? "\n    " : ",\n    ") + object.replace("\n", "\n    ");
        // A raw newline in JSON is always a line end; the ones inside strings are escaped.
        m_out->write(m_options.crlf ? text.replace("\n", "\r\n") : text);
    }
    ++m_rows;
}

void RowWriter::end()
{
    if (m_format == RowFormat::Json)
        m_out->write(m_options.crlf ? "\r\n]\r\n" : "\n]\n");
}
