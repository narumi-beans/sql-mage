#pragma once

#include "core/DbType.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>

// Pure text helpers for SQL. No connection required. Without a DbType they write MySQL.
namespace SqlText {

QString quoteIdent(const QString &name, DbType type = DbType::MySql);  // `a``b`, "a""b"
// `db`.`t` (db may be empty)
QString qualified(const QString &database, const QString &table, DbType type = DbType::MySql);
// NULL, X'..' for QByteArray, otherwise a single-quoted string with the type's escapes.
QString literal(const QVariant &value, DbType type = DbType::MySql);
// UNIX_TIMESTAMP() of a server DATETIME (read in the session's time zone) as local "yyyy-MM-dd HH:mm:ss"; "-" for NULL.
QString localDateTime(const QVariant &epochSeconds);
// Escapes % _ and \ so the value matches literally inside a LIKE pattern.
QString escapeLike(const QString &value);

enum class TokenKind { Space, Word, Number, String, Ident, Comment, Semicolon, Symbol };

struct Token {
    TokenKind kind;
    int start;
    int end;  // exclusive
    // False when more input could still extend the token: an unterminated quote or
    // block comment, and any line comment (it runs to the end of its line).
    bool closed = true;
};

// Every character of sql belongs to exactly one token. The type decides the quote
// characters, comments and escapes: PostgreSQL has $tag$ strings, " quotes identifiers
// outside MySQL, and only MySQL escapes with a backslash or starts a comment with #.
QList<Token> tokenize(const QString &sql, DbType type = DbType::MySql);

struct Statement {
    int start = 0;  // offset into the source text
    int end = 0;    // exclusive, before the terminating ';'
    QString text;   // trimmed
};

// Splits on ';' outside quotes, backticks and comments. Empty statements are dropped.
QList<Statement> splitStatements(const QString &sql, DbType type = DbType::MySql);
// The statement containing (or immediately before) cursor; nullopt-like empty text when none.
Statement statementAt(const QString &sql, int cursor, DbType type = DbType::MySql);

// True for CREATE / ALTER / DROP / RENAME: afterwards a cached schema is out of date.
bool changesSchema(const QString &statement);

// Safe mode. Both judge one statement from its tokens, so comments and string literals never count.
// The verb is the first word, or for WITH the first SELECT/INSERT/UPDATE/DELETE/REPLACE outside
// parentheses. A WHERE counts as a guard when it is outside parentheses; one inside a subquery is
// not looked at, so UPDATE t SET a = (SELECT 1 WHERE 1) is reported and a statement with any
// top-level WHERE is not.
// What the statement destroys: "UPDATE" or "DELETE" without WHERE, "DROP", "TRUNCATE", "ALTER ... DROP";
// empty when it is none of these.
QString destructiveKind(const QString &statement);
// SELECT, SHOW, DESCRIBE, DESC, EXPLAIN, USE and SET only (also with WITH or a leading parenthesis).
bool isReadOnly(const QString &statement);

// Upper-cases keywords and breaks lines before major clauses. Leaves literals untouched.
// A clause inside parentheses (a subquery) is indented by one `indent` per level.
QString format(const QString &sql, const QString &indent = QStringLiteral("    "));
// Puts the statement on one line: whitespace outside strings, quoted identifiers and
// comments becomes a single space. A -- or # comment turns into a /* */ one so that it
// cannot swallow what follows.
QString compress(const QString &sql);

// The one word list behind highlighting, formatting and completion. Upper case, sorted.
const QStringList &keywords();
const QStringList &functions();
bool isKeyword(const QString &word);
// Function names are only treated as such where they are called: COUNT(…), not a column named count.
bool isFunction(const QString &word);
// Reserved words cannot be used as identifiers without backticks.
bool isReserved(const QString &word);
// True when name has to be written in backticks: a reserved word, a leading digit,
// or any character outside [A-Za-z0-9_$].
bool needsQuoting(const QString &name);

} // namespace SqlText
