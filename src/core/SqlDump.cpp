#include "core/SqlDump.h"

#include "core/SqlText.h"

#include <QRegularExpression>
#include <cstring>

namespace SqlDump {

namespace {

QByteArray ident(const QString &name)
{
    return SqlText::quoteIdent(name).toUtf8();
}

// Comment text must stay on its line.
QByteArray commentText(QString text)
{
    text.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
    return text.toUtf8();
}

QByteArray quoted(const QByteArray &utf8)
{
    QByteArray out;
    out.reserve(utf8.size() + 2);
    out += '\'';
    for (const char c : utf8) {
        switch (c) {
        case '\0': out += "\\0"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\x1a': out += "\\Z"; break;
        case '\'': out += "\\'"; break;
        case '\\': out += "\\\\"; break;
        default: out += c;
        }
    }
    out += '\'';
    return out;
}

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

} // namespace

QByteArray header(const Header &h)
{
    QByteArray out;
    out += "-- MAGE SQL dump\n";
    out += "-- Database: " + commentText(h.database) + "\n";
    out += "-- Server: " + commentText(h.server) + "\n";
    out += "-- Date: " + h.at.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")).toUtf8() + "\n";
    out += "\n";
    out += "SET NAMES utf8mb4;\n";
    out += "SET @OLD_TIME_ZONE = @@TIME_ZONE, TIME_ZONE = '+00:00';\n";
    out += "SET @OLD_SQL_MODE = @@SQL_MODE, SQL_MODE = 'NO_AUTO_VALUE_ON_ZERO';\n";
    out += "SET @OLD_FOREIGN_KEY_CHECKS = @@FOREIGN_KEY_CHECKS, FOREIGN_KEY_CHECKS = 0;\n";
    out += "\n";
    return out;
}

QByteArray footer()
{
    return "SET FOREIGN_KEY_CHECKS = @OLD_FOREIGN_KEY_CHECKS;\n"
           "SET SQL_MODE = @OLD_SQL_MODE;\n"
           "SET TIME_ZONE = @OLD_TIME_ZONE;\n";
}

QByteArray sectionComment(const QString &title)
{
    return "--\n-- " + commentText(title) + "\n--\n\n";
}

QByteArray tableStructure(const QString &table, const QString &createStatement)
{
    return "DROP TABLE IF EXISTS " + ident(table) + ";\n" + createStatement.toUtf8() + ";\n\n";
}

QByteArray viewPlaceholder(const QString &view, const QStringList &columns)
{
    QByteArrayList selected;
    for (const QString &c : columns)
        selected << "1 AS " + ident(c);
    return "DROP TABLE IF EXISTS " + ident(view) + ";\nDROP VIEW IF EXISTS " + ident(view) + ";\nCREATE VIEW " + ident(view)
           + " AS SELECT " + selected.join(", ") + ";\n";
}

QByteArray viewStructure(const QString &view, const QString &createStatement)
{
    return "DROP VIEW IF EXISTS " + ident(view) + ";\n" + createStatement.toUtf8() + ";\n\n";
}

QByteArray routine(const QString &kind, const QString &name, const QString &createStatement)
{
    const QByteArray body = createStatement.toUtf8();
    QByteArray delimiter = ";;";
    for (const char *candidate : {";;", "$$", "//", "@@@@", "$mage$"}) {
        delimiter = candidate;
        if (!body.contains(delimiter))
            break;
    }
    return "DROP " + kind.toUtf8() + " IF EXISTS " + ident(name) + ";\nDELIMITER " + delimiter + "\n" + body + delimiter
           + "\nDELIMITER ;\n\n";
}

bool isGeneratedColumn(const QString &extra)
{
    static const QRegularExpression generated(QStringLiteral("\\b(VIRTUAL|STORED|PERSISTENT)(\\s+GENERATED)?\\b"),
                                              QRegularExpression::CaseInsensitiveOption);
    return generated.match(extra).hasMatch();
}

QByteArray valueLiteral(const QVariant &cell, bool numeric)
{
    if (!cell.isValid() || cell.isNull())
        return "NULL";
    if (cell.typeId() == QMetaType::QByteArray) {
        const QByteArray bytes = cell.toByteArray();
        return bytes.isEmpty() ? QByteArray("''") : "0x" + bytes.toHex().toUpper();
    }
    const QByteArray text = cell.toString().toUtf8();
    return numeric && !text.isEmpty() ? text : quoted(text);
}

InsertWriter::InsertWriter(QIODevice *out, const QString &table, const QList<ColumnInfo> &columns, int maxStatementBytes)
    : m_out(out), m_columns(columns), m_maxBytes(maxStatementBytes)
{
    QByteArrayList names;
    for (const ColumnInfo &c : columns)
        names << ident(c.name);
    m_head = "INSERT INTO " + ident(table) + " (" + names.join(", ") + ") VALUES\n";
}

void InsertWriter::row(const Row &row)
{
    QByteArray tuple = "(";
    for (int i = 0; i < m_columns.size(); ++i) {
        if (i > 0)
            tuple += ',';
        tuple += valueLiteral(row.value(i), m_columns[i].numeric);
    }
    tuple += ')';
    // ",\n" before the tuple and ";" after it.
    if (m_statementBytes > 0 && m_statementBytes + 2 + tuple.size() + 1 > m_maxBytes) {
        m_out->write(";\n");
        m_statementBytes = 0;
    }
    if (m_statementBytes == 0) {
        m_out->write(m_head);
        m_statementBytes = int(m_head.size());
    } else {
        m_out->write(",\n");
        m_statementBytes += 2;
    }
    m_out->write(tuple);
    m_statementBytes += int(tuple.size());
    ++m_rows;
}

void InsertWriter::end()
{
    if (m_statementBytes > 0)
        m_out->write(";\n");
    m_statementBytes = 0;
}

void StatementSplitter::compact()
{
    const int drop = m_start >= 0 ? m_start : m_pos;
    if (drop == 0)
        return;
    m_buffer.remove(0, drop);
    m_pos -= drop;
    if (m_start >= 0)
        m_start = 0;
}

void StatementSplitter::feed(const QByteArray &bytes)
{
    // Once per chunk, not per statement: removing from the front moves the whole rest.
    compact();
    m_buffer += bytes;
}

void StatementSplitter::finish()
{
    m_finished = true;
}

// At m_pos, before any statement text: "DELIMITER <token>" up to the end of the line.
bool StatementSplitter::atDelimiterLine(bool *needMore) const
{
    static const char keyword[] = "delimiter";
    constexpr int length = 9;
    const int available = int(m_buffer.size()) - m_pos;
    const int compared = qMin(available, length);
    if (qstrnicmp(m_buffer.constData() + m_pos, keyword, size_t(compared)) != 0)
        return false;
    if (available <= length) {
        *needMore = !m_finished;
        return false;
    }
    const char after = m_buffer[m_pos + length];
    if (after != ' ' && after != '\t')
        return false;
    if (m_buffer.indexOf('\n', m_pos) < 0 && !m_finished) {
        *needMore = true;
        return false;
    }
    return true;
}

bool StatementSplitter::next(Statement *statement)
{
    const char *d = m_buffer.constData();
    const int n = int(m_buffer.size());
    // A decision that depends on bytes not yet fed waits for them, unless the input has ended.
    const auto have = [&](int count) { return m_pos + count <= n; };
    const auto mustWait = [&](int count) { return !have(count) && !m_finished; };

    while (m_pos < n) {
        const char c = d[m_pos];
        switch (m_state) {
        case State::LineComment:
            if (c == '\n')
                m_state = State::Normal;
            else
                ++m_pos;
            continue;
        case State::BlockComment:
            if (c == '*') {
                if (mustWait(2))
                    return false;
                if (have(2) && d[m_pos + 1] == '/') {
                    m_pos += 2;
                    m_state = State::Normal;
                    continue;
                }
            }
            if (c == '\n')
                ++m_line;
            ++m_pos;
            continue;
        case State::SingleQuoted:
        case State::DoubleQuoted:
        case State::Backticked: {
            const char quote = m_state == State::SingleQuoted ? '\'' : m_state == State::DoubleQuoted ? '"' : '`';
            if (c == '\\' && m_state != State::Backticked) {
                if (mustWait(2))
                    return false;
                if (have(2) && d[m_pos + 1] == '\n')
                    ++m_line;
                m_pos += have(2) ? 2 : 1;
                continue;
            }
            // A doubled quote leaves and re-enters the string, which comes to the same.
            if (c == quote)
                m_state = State::Normal;
            if (c == '\n')
                ++m_line;
            ++m_pos;
            continue;
        }
        case State::Normal:
            break;
        }

        if (m_start < 0) {
            if (isSpace(c)) {
                if (c == '\n')
                    ++m_line;
                ++m_pos;
                continue;
            }
            bool needMore = false;
            if (atDelimiterLine(&needMore)) {
                int eol = int(m_buffer.indexOf('\n', m_pos));
                if (eol < 0)
                    eol = n;
                const QByteArray rest = m_buffer.mid(m_pos + 9, eol - m_pos - 9).trimmed();
                int tokenEnd = 0;
                while (tokenEnd < rest.size() && !isSpace(rest[tokenEnd]))
                    ++tokenEnd;
                if (tokenEnd > 0)
                    m_delimiter = rest.left(tokenEnd);
                m_pos = eol;
                continue;
            }
            if (needMore)
                return false;
        }

        if (c == '#') {
            m_state = State::LineComment;
            ++m_pos;
            continue;
        }
        if (c == '-') {
            if (mustWait(3))
                return false;
            // "--" is a comment only before whitespace or a control character.
            if (have(2) && d[m_pos + 1] == '-' && (!have(3) || uchar(d[m_pos + 2]) <= ' ')) {
                m_state = State::LineComment;
                m_pos += 2;
                continue;
            }
        }
        if (c == '/') {
            if (mustWait(4))
                return false;
            if (have(2) && d[m_pos + 1] == '*') {
                // /*! and /*M! are executed by the server and /*+ is an optimizer hint:
                // their text is part of the statement and may contain strings.
                const bool executable = have(3) && (d[m_pos + 2] == '!' || d[m_pos + 2] == '+'
                                                    || (have(4) && d[m_pos + 2] == 'M' && d[m_pos + 3] == '!'));
                if (!executable) {
                    m_state = State::BlockComment;
                    m_pos += 2;
                    continue;
                }
            }
        }
        if (c == m_delimiter[0]) {
            const int length = int(m_delimiter.size());
            if (!have(length)) {
                if (!m_finished && m_delimiter.startsWith(QByteArrayView(d + m_pos, n - m_pos)))
                    return false;
            } else if (std::memcmp(d + m_pos, m_delimiter.constData(), size_t(length)) == 0) {
                const QByteArray sql = m_start >= 0 ? m_buffer.mid(m_start, m_pos - m_start).trimmed() : QByteArray();
                m_pos += length;
                m_start = -1;
                if (sql.isEmpty())
                    continue;
                statement->sql = sql;
                statement->line = m_startLine;
                return true;
            }
        }

        if (m_start < 0) {
            m_start = m_pos;
            m_startLine = m_line;
        }
        if (c == '\'')
            m_state = State::SingleQuoted;
        else if (c == '"')
            m_state = State::DoubleQuoted;
        else if (c == '`')
            m_state = State::Backticked;
        else if (c == '\n')
            ++m_line;
        ++m_pos;
    }

    if (m_finished && m_start >= 0) {
        statement->sql = m_buffer.mid(m_start).trimmed();
        statement->line = m_startLine;
        m_start = -1;
        return !statement->sql.isEmpty();
    }
    return false;
}

} // namespace SqlDump
