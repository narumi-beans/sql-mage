#include "core/SqlText.h"

#include "core/SqlDialect.h"

#include <QDateTime>
#include <QHash>
#include <QSet>

namespace SqlText {

namespace {

using Tok = TokenKind;

int scanQuoted(const QString &s, int i, QChar quote, bool *closed, bool backslashEscapes)
{
    const int n = s.size();
    ++i;
    while (i < n) {
        const QChar c = s[i];
        if (c == '\\' && backslashEscapes) {
            i += 2;
            continue;
        }
        if (c == quote) {
            if (i + 1 < n && s[i + 1] == quote) {
                i += 2;
                continue;
            }
            *closed = true;
            return i + 1;
        }
        ++i;
    }
    *closed = false;
    return n;
}

enum class WordKind { Keyword, Function };

struct WordInfo {
    WordKind kind;
    bool reserved;
};

const QHash<QString, WordInfo> &words()
{
    static const QHash<QString, WordInfo> table = [] {
        // Reserved in MySQL 8.4: unusable as an identifier without backticks.
        const char *reservedKeywords[] = {
            "ADD", "ALL", "ALTER", "ANALYZE", "AND", "AS", "ASC", "BETWEEN", "BIGINT", "BINARY", "BLOB", "BOTH",
            "BY", "CALL", "CASCADE", "CASE", "CHAR", "CHARACTER", "CHECK", "COLLATE", "COLUMN", "CONSTRAINT",
            "CONVERT", "CREATE", "CROSS", "CURRENT_DATE", "CURRENT_TIME", "CURRENT_TIMESTAMP", "CURRENT_USER",
            "DATABASE", "DATABASES", "DECIMAL", "DEFAULT", "DELETE", "DESC", "DESCRIBE", "DETERMINISTIC", "DISTINCT",
            "DIV", "DOUBLE", "DROP", "DUAL", "ELSE", "EXCEPT", "EXISTS", "EXPLAIN", "FALSE", "FLOAT", "FOR", "FORCE",
            "FOREIGN", "FROM", "FULLTEXT", "FUNCTION", "GENERATED", "GRANT", "GROUP", "HAVING", "IF", "IGNORE",
            "IN", "INDEX", "INNER", "INSERT", "INT", "INTEGER", "INTERSECT", "INTERVAL", "INTO", "IS", "JOIN",
            "KEY", "KEYS", "KILL", "LATERAL", "LEADING", "LEFT", "LIKE", "LIMIT", "LOCK", "LONGBLOB", "LONGTEXT",
            "MEDIUMBLOB", "MEDIUMINT", "MEDIUMTEXT", "MOD", "NATURAL", "NOT", "NULL", "NUMERIC", "ON", "OPTIMIZE",
            "OR", "ORDER", "OUTER", "OVER", "PARTITION", "PRIMARY", "PROCEDURE", "RANGE", "RECURSIVE",
            "REFERENCES", "REGEXP", "RENAME", "REPLACE", "REVOKE", "RIGHT", "RLIKE", "ROW", "ROWS", "SCHEMA",
            "SCHEMAS", "SELECT", "SEPARATOR", "SET", "SHOW", "SMALLINT", "SPATIAL", "STORED", "STRAIGHT_JOIN",
            "TABLE", "THEN", "TINYBLOB", "TINYINT", "TINYTEXT", "TO", "TRAILING", "TRIGGER", "TRUE", "UNION",
            "UNIQUE", "UNLOCK", "UNSIGNED", "UPDATE", "USE", "USING", "UTC_TIMESTAMP", "VALUES", "VARBINARY",
            "VARCHAR", "VIRTUAL", "WHEN", "WHERE", "WINDOW", "WITH", "XOR", "ZEROFILL",
        };
        const char *plainKeywords[] = {
            "AUTO_INCREMENT", "BEGIN", "BOOLEAN", "CHARSET", "COLUMNS", "COMMENT", "COMMIT", "DATE", "DATETIME",
            "DUPLICATE", "END", "ENGINE", "ENUM", "FULL", "GRANTS", "INDEXES", "ISOLATION",
            "JSON", "LOCAL", "MODIFY", "OFFSET", "PRIVILEGES", "PROCESSLIST", "RETURNS", "ROLLBACK", "SAVEPOINT",
            "START", "STATUS", "TABLES", "TEMPORARY", "TEXT", "TIMESTAMP", "TRANSACTION", "TRUNCATE",
            "VARIABLES", "VIEW", "WARNINGS",
        };
        const char *reservedFunctions[] = {
            "CUME_DIST", "DENSE_RANK", "FIRST_VALUE", "LAG", "LAST_VALUE", "LEAD", "NTH_VALUE", "NTILE",
            "PERCENT_RANK", "RANK", "ROW_NUMBER",
        };
        const char *plainFunctions[] = {
            "ABS", "AVG", "CAST", "CEIL", "CHAR_LENGTH", "COALESCE", "CONCAT", "CONCAT_WS", "COUNT", "CURDATE",
            "CURTIME", "DATEDIFF", "DATE_ADD", "DATE_FORMAT", "DATE_SUB", "DAY", "FLOOR", "FOUND_ROWS",
            "FROM_UNIXTIME", "GREATEST", "GROUP_CONCAT", "HOUR", "IFNULL", "JSON_ARRAY", "JSON_EXTRACT",
            "JSON_OBJECT", "JSON_UNQUOTE", "LAST_INSERT_ID", "LEAST", "LENGTH", "LOWER", "LPAD", "LTRIM", "MAX",
            "MD5", "MIN", "MINUTE", "MONTH", "NOW", "NULLIF", "RAND", "ROUND", "RPAD", "RTRIM", "SECOND", "SHA2",
            "STR_TO_DATE", "SUBSTRING", "SUBSTRING_INDEX", "SUM", "TIMESTAMPDIFF", "TRIM", "UNIX_TIMESTAMP",
            "UPPER", "UUID", "VERSION", "YEAR",
        };
        QHash<QString, WordInfo> t;
        for (const char *w : reservedKeywords)
            t.insert(QString::fromLatin1(w), {WordKind::Keyword, true});
        for (const char *w : plainKeywords)
            t.insert(QString::fromLatin1(w), {WordKind::Keyword, false});
        for (const char *w : reservedFunctions)
            t.insert(QString::fromLatin1(w), {WordKind::Function, true});
        for (const char *w : plainFunctions)
            t.insert(QString::fromLatin1(w), {WordKind::Function, false});
        return t;
    }();
    return table;
}

QStringList sortedWords(WordKind kind)
{
    QStringList out;
    for (auto it = words().begin(); it != words().end(); ++it)
        if (it.value().kind == kind)
            out << it.key();
    out.sort();
    return out;
}

bool hasKind(const QString &word, WordKind kind)
{
    const auto it = words().constFind(word.toUpper());
    return it != words().constEnd() && it.value().kind == kind;
}

bool isCall(const QString &sql, const QList<Token> &tokens, int index)
{
    int next = index + 1;
    if (next < tokens.size() && tokens[next].kind == Tok::Space)
        ++next;
    return next < tokens.size() && tokens[next].kind == Tok::Symbol && sql[tokens[next].start] == '(';
}

} // namespace

namespace {

// The length of the $tag$ opening a PostgreSQL dollar-quoted string at i, or 0.
int dollarTag(const QString &s, int i)
{
    if (i > 0 && (s[i - 1].isLetterOrNumber() || s[i - 1] == '_' || s[i - 1] == '$'))
        return 0;
    int j = i + 1;
    if (j < s.size() && s[j].isDigit())
        return 0;  // $1: a parameter
    while (j < s.size() && (s[j].isLetterOrNumber() || s[j] == '_'))
        ++j;
    return j < s.size() && s[j] == '$' ? j + 1 - i : 0;
}

// White space, and the invisible characters a paste can bring along (NUL, zero-width space,
// BOM): none of them is SQL.
bool isBlank(QChar c)
{
    return c.isSpace() || c.category() == QChar::Other_Control || c.category() == QChar::Other_Format;
}

QStringView trimmedBlank(QStringView s)
{
    while (!s.isEmpty() && isBlank(s.front()))
        s = s.sliced(1);
    while (!s.isEmpty() && isBlank(s.back()))
        s.chop(1);
    return s;
}

} // namespace

QList<Token> tokenize(const QString &s, DbType type)
{
    const bool mysql = type == DbType::MySql;
    QList<Token> out;
    const int n = s.size();
    int i = 0;
    while (i < n) {
        const QChar c = s[i];
        const int start = i;
        int tag = 0;
        if (isBlank(c)) {
            while (i < n && isBlank(s[i]))
                ++i;
            out << Token{Tok::Space, start, i};
        } else if (c == '\'' || c == '"' || c == '`') {
            bool closed = false;
            i = scanQuoted(s, i, c, &closed, mysql && c != '`');
            const bool ident = c == '`' || (c == '"' && !mysql);
            out << Token{ident ? Tok::Ident : Tok::String, start, i, closed};
        } else if (c == '[' && (type == DbType::Sqlite || type == DbType::SqlServer)) {
            int close = s.indexOf(']', i + 1);
            // SQL Server writes a ] inside a name as ]].
            while (type == DbType::SqlServer && close >= 0 && close + 1 < n && s[close + 1] == ']')
                close = s.indexOf(']', close + 2);
            i = close < 0 ? n : close + 1;
            out << Token{Tok::Ident, start, i, close >= 0};
        } else if (c == '$' && type == DbType::PostgreSql && (tag = dollarTag(s, i)) > 0) {
            const int close = s.indexOf(s.mid(i, tag), i + tag);
            i = close < 0 ? n : close + tag;
            out << Token{Tok::String, start, i, close >= 0};
        } else if ((c == '#' && mysql)
                   || (c == '-' && i + 1 < n && s[i + 1] == '-' && (!mysql || i + 2 >= n || s[i + 2].isSpace()))) {
            while (i < n && s[i] != '\n')
                ++i;
            out << Token{Tok::Comment, start, i, false};
        } else if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            const int close = s.indexOf(QLatin1String("*/"), i + 2);
            i = close < 0 ? n : close + 2;
            out << Token{Tok::Comment, start, i, close >= 0};
        } else if (c == ';') {
            ++i;
            out << Token{Tok::Semicolon, start, i};
        } else if (c.isDigit()) {
            while (i < n && (s[i].isLetterOrNumber() || s[i] == '.'))
                ++i;
            out << Token{Tok::Number, start, i};
        } else if (c.isLetter() || c == '_' || c == '@' || c == '$') {
            while (i < n && (s[i].isLetterOrNumber() || s[i] == '_' || s[i] == '$' || s[i] == '@'))
                ++i;
            out << Token{Tok::Word, start, i};
        } else {
            ++i;
            out << Token{Tok::Symbol, start, i};
        }
    }
    return out;
}

const QStringList &keywords()
{
    static const QStringList list = sortedWords(WordKind::Keyword);
    return list;
}

const QStringList &functions()
{
    static const QStringList list = sortedWords(WordKind::Function);
    return list;
}

bool isKeyword(const QString &word)
{
    return hasKind(word, WordKind::Keyword);
}

bool isFunction(const QString &word)
{
    return hasKind(word, WordKind::Function);
}

bool isReserved(const QString &word)
{
    const auto it = words().constFind(word.toUpper());
    return it != words().constEnd() && it.value().reserved;
}

bool needsQuoting(const QString &name)
{
    if (name.isEmpty() || name[0].isDigit() || isReserved(name))
        return true;
    for (const QChar c : name) {
        const ushort u = c.unicode();
        const bool plain = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == '$';
        if (!plain)
            return true;
    }
    return false;
}

QString quoteIdent(const QString &name, DbType type)
{
    return SqlDialect::quoteIdent(type, name);
}

QString qualified(const QString &database, const QString &table, DbType type)
{
    return SqlDialect::qualified(type, database, table);
}

QString localDateTime(const QVariant &epochSeconds)
{
    if (!epochSeconds.isValid() || epochSeconds.isNull())
        return QStringLiteral("-");
    return QDateTime::fromSecsSinceEpoch(epochSeconds.toLongLong()).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString literal(const QVariant &value, DbType type)
{
    return SqlDialect::literal(type, value);
}

QString escapeLike(const QString &value)
{
    QString out;
    for (const QChar c : value) {
        if (c == '\\' || c == '%' || c == '_')
            out += '\\';
        out += c;
    }
    return out;
}

QList<Statement> splitStatements(const QString &sql, DbType type)
{
    QList<Statement> out;
    int start = 0;
    bool content = false;  // a token since `start` other than space and comments
    // A statement of nothing but space and comments is not sent.
    auto flush = [&](int end) {
        if (content)
            out << Statement{start, end, trimmedBlank(QStringView(sql).sliced(start, end - start)).toString()};
        content = false;
    };
    // A ; inside BEGIN ... END of an SQLite trigger belongs to the trigger.
    int blockDepth = 0;
    bool trigger = false;
    bool first = true;
    for (const Token &t : tokenize(sql, type)) {
        if (type == DbType::Sqlite && t.kind == Tok::Word) {
            const QStringView word = QStringView(sql).sliced(t.start, t.end - t.start);
            const auto is = [&word](const char *keyword) { return word.compare(QLatin1String(keyword), Qt::CaseInsensitive) == 0; };
            if (first)
                trigger = false;
            if (is("TRIGGER"))
                trigger = true;
            else if (trigger && (is("BEGIN") || is("CASE")))
                ++blockDepth;
            else if (trigger && is("END") && blockDepth > 0)
                --blockDepth;
            first = false;
        }
        if (t.kind != Tok::Space && t.kind != Tok::Comment && t.kind != Tok::Semicolon)
            content = true;
        if (t.kind == Tok::Semicolon && blockDepth == 0) {
            flush(t.start);
            start = t.end;
            trigger = false;
            first = true;
        }
    }
    flush(sql.size());
    return out;
}

Statement statementAt(const QString &sql, int cursor, DbType type)
{
    const QList<Statement> all = splitStatements(sql, type);
    Statement best;
    for (const Statement &s : all) {
        if (s.start <= cursor)
            best = s;
        // cursor inside or right after the statement (before the next one starts)
        if (cursor >= s.start && cursor <= s.end + 1)
            return s;
    }
    return best;
}

bool changesSchema(const QString &statement)
{
    static const QSet<QString> ddl = {"CREATE", "ALTER", "DROP", "RENAME"};
    for (const Token &t : tokenize(statement)) {
        if (t.kind != Tok::Space && t.kind != Tok::Comment)
            return t.kind == Tok::Word && ddl.contains(statement.mid(t.start, t.end - t.start).toUpper());
    }
    return false;
}

namespace {

struct Words {
    QString verb;
    bool where = false;
    bool drop = false;  // a DROP outside parentheses after the verb
};

Words classify(const QString &statement)
{
    static const QSet<QString> dml = {"SELECT", "INSERT", "UPDATE", "DELETE", "REPLACE"};
    Words w;
    bool with = false;
    int depth = 0;
    for (const Token &t : tokenize(statement)) {
        const QString text = statement.mid(t.start, t.end - t.start);
        if (t.kind == Tok::Symbol) {
            depth += text == QLatin1String("(") ? 1 : text == QLatin1String(")") ? -1 : 0;
            continue;
        }
        if (t.kind != Tok::Word)
            continue;
        const QString word = text.toUpper();
        if (w.verb.isEmpty()) {
            w.verb = word;
            with = word == QLatin1String("WITH");
        } else if (with && depth == 0 && dml.contains(word)) {
            w.verb = word;
            with = false;
        } else if (depth == 0) {
            w.where = w.where || word == QLatin1String("WHERE");
            w.drop = w.drop || word == QLatin1String("DROP");
        }
    }
    return w;
}

} // namespace

QString destructiveKind(const QString &statement)
{
    const Words w = classify(statement);
    if ((w.verb == QLatin1String("UPDATE") || w.verb == QLatin1String("DELETE")) && !w.where)
        return w.verb;
    if (w.verb == QLatin1String("DROP") || w.verb == QLatin1String("TRUNCATE"))
        return w.verb;
    if (w.verb == QLatin1String("ALTER") && w.drop)
        return QStringLiteral("ALTER ... DROP");
    return {};
}

bool isReadOnly(const QString &statement)
{
    static const QSet<QString> verbs = {"SELECT", "SHOW", "DESCRIBE", "DESC", "EXPLAIN", "USE", "SET"};
    const QString verb = classify(statement).verb;
    return verbs.contains(verb);
}

QString format(const QString &sql, const QString &indent)
{
    static const QSet<QString> breakBefore = {
        "SELECT", "FROM", "WHERE", "GROUP", "ORDER", "HAVING", "LIMIT", "UNION", "VALUES", "SET",
        "LEFT", "RIGHT", "INNER", "CROSS", "JOIN", "INSERT", "UPDATE", "DELETE",
    };
    static const QSet<QString> joinPrefixes = {"LEFT", "RIGHT", "INNER", "CROSS", "OUTER"};

    QString out;
    QString prevWord;
    bool pendingSpace = false;
    int depth = 0;
    const QList<Token> tokens = tokenize(sql);
    for (int index = 0; index < tokens.size(); ++index) {
        const Token &t = tokens[index];
        const QString text = sql.mid(t.start, t.end - t.start);
        if (t.kind == Tok::Space) {
            pendingSpace = !out.isEmpty();
            continue;
        }
        if (t.kind == Tok::Word) {
            const QString upper = text.toUpper();
            const bool kw = isKeyword(upper) || (isFunction(upper) && isCall(sql, tokens, index));
            const bool joinAfterPrefix = upper == QLatin1String("JOIN") && joinPrefixes.contains(prevWord);
            if (kw && breakBefore.contains(upper) && !out.isEmpty() && !joinAfterPrefix
                && !(upper == QLatin1String("SET") && prevWord == QLatin1String("CHARACTER"))) {
                while (out.endsWith(' '))
                    out.chop(1);
                out += '\n' + indent.repeated(depth);
                pendingSpace = false;
            } else if (pendingSpace) {
                out += ' ';
            }
            out += kw ? upper : text;
            prevWord = kw ? upper : QString();
            pendingSpace = false;
            continue;
        }
        if (t.kind == Tok::Semicolon) {
            out += QLatin1String(";\n");
            pendingSpace = false;
            prevWord.clear();
            depth = 0;
            continue;
        }
        if (t.kind == Tok::Symbol && (text == "(" || text == ")"))
            depth = qMax(0, depth + (text == "(" ? 1 : -1));
        if (pendingSpace && !(t.kind == Tok::Symbol && (text == "," || text == ")"))
            && !out.endsWith('\n') && !out.endsWith('('))
            out += ' ';
        out += text;
        pendingSpace = false;
        if (t.kind == Tok::Comment && text.startsWith('#'))
            out += '\n';
        if (t.kind == Tok::Comment && text.startsWith(QLatin1String("--")))
            out += '\n';
    }
    return out.trimmed();
}

QString compress(const QString &sql)
{
    QString out;
    const QList<Token> tokens = tokenize(sql);
    for (const Token &t : tokens) {
        const QString text = sql.mid(t.start, t.end - t.start);
        if (t.kind == Tok::Space) {
            if (!out.isEmpty())
                out += ' ';
        } else if (t.kind == Tok::Comment && !text.startsWith(QLatin1String("/*"))) {
            const QString body = text.mid(text.startsWith('#') ? 1 : 2).trimmed();
            out += QLatin1String("/* ") + QString(body).replace(QLatin1String("*/"), QLatin1String("* /")) + QLatin1String(" */");
        } else {
            out += text;
        }
    }
    if (!tokens.isEmpty() && tokens.last().kind == Tok::Space && out.endsWith(' '))
        out.chop(1);
    return out;
}

} // namespace SqlText
