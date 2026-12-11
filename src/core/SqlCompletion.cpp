#include "core/SqlCompletion.h"

#include "core/SqlText.h"

#include <QSet>

namespace SqlCompletion {

namespace {

using SqlText::Token;
using SqlText::TokenKind;

// The statement under the cursor, without whitespace and comments.
struct Statement {
    const QString &text;
    QList<Token> tokens;

    bool has(int i) const { return i >= 0 && i < tokens.size(); }
    bool isWord(int i) const { return has(i) && tokens[i].kind == TokenKind::Word; }
    bool isSymbol(int i, QChar c) const
    {
        return has(i) && tokens[i].kind == TokenKind::Symbol && text[tokens[i].start] == c;
    }
    // Upper-cased text of a bare word; empty for anything else, so a quoted `from` is never a keyword.
    QString keyword(int i) const
    {
        return isWord(i) ? text.mid(tokens[i].start, tokens[i].end - tokens[i].start).toUpper() : QString();
    }
    bool isName(int i) const
    {
        if (!has(i))
            return false;
        if (tokens[i].kind == TokenKind::Ident)
            return true;
        return isWord(i) && text[tokens[i].start] != '@';
    }
    QString name(int i) const
    {
        const Token &t = tokens[i];
        if (t.kind != TokenKind::Ident)
            return text.mid(t.start, t.end - t.start);
        QString inner = text.mid(t.start + 1, t.end - t.start - (t.closed ? 2 : 1));
        // A quote inside is doubled: `a``b`, "a""b". SQLite's [a] has no escape.
        const QChar quote = text[t.start];
        if (quote != QLatin1Char('['))
            inner.replace(QString(2, quote), QString(quote));
        return inner;
    }
};

struct TableRef {
    QString database;  // empty: the current one
    QString table;
    QString alias;
};

bool parseTableRef(const Statement &st, int &i, TableRef *ref)
{
    auto isTableName = [&](int at) { return st.isName(at) && !(st.isWord(at) && SqlText::isReserved(st.keyword(at))); };
    if (!isTableName(i))
        return false;
    ref->table = st.name(i++);
    if (st.isSymbol(i, '.') && isTableName(i + 1)) {
        ref->database = ref->table;
        ref->table = st.name(i + 1);
        i += 2;
    }
    if (st.keyword(i) == QLatin1String("AS")) {
        ++i;
        if (st.isName(i))
            ref->alias = st.name(i++);
    } else if (st.isName(i) && !SqlText::isKeyword(st.keyword(i)) && !SqlText::isFunction(st.keyword(i))) {
        ref->alias = st.name(i++);
    }
    return true;
}

// Every table the statement names, subqueries included.
QList<TableRef> tableRefs(const Statement &st)
{
    static const QSet<QString> introducers = {"FROM", "JOIN", "STRAIGHT_JOIN", "UPDATE", "INTO", "TABLE", "DESCRIBE", "DESC"};
    QList<TableRef> refs;
    for (int i = 0; i < st.tokens.size(); ++i) {
        const QString word = st.keyword(i);
        if (!introducers.contains(word) || (word.startsWith(QLatin1String("DESC")) && i != 0))
            continue;
        int j = i + 1;
        if (st.keyword(j) == QLatin1String("IF")) {
            ++j;
            if (st.keyword(j) == QLatin1String("NOT"))
                ++j;
            if (st.keyword(j) == QLatin1String("EXISTS"))
                ++j;
        }
        TableRef ref;
        while (parseTableRef(st, j, &ref)) {
            refs << ref;
            ref = {};
            if (!st.isSymbol(j, ','))
                break;
            ++j;
        }
    }
    return refs;
}

enum class Context {
    None,
    ColumnsOf,       // after table. or alias.
    TablesOf,        // after database.
    Tables,          // where a table name is expected
    Databases,       // where a database name is expected
    StatementStart,
    General,
};

enum class Source { Columns, Tables, Databases, Keywords, Functions };

// What each context offers, best first.
QList<Source> sourcesFor(Context context)
{
    switch (context) {
    case Context::None: return {};
    case Context::ColumnsOf: return {Source::Columns};
    case Context::TablesOf: return {Source::Tables};
    case Context::Tables: return {Source::Tables, Source::Databases};
    case Context::Databases: return {Source::Databases};
    case Context::StatementStart: return {Source::Keywords};
    case Context::General: return {Source::Columns, Source::Tables, Source::Keywords, Source::Functions};
    }
    return {};
}

struct Expectation {
    const char *keyword;
    Context context;
    bool onlyFirst;  // counts only as the first word of the statement (ORDER BY x DESC is not DESCRIBE)
    bool list;       // a comma continues it: FROM a, b
};

const Expectation kExpectations[] = {
    {"FROM", Context::Tables, false, true},
    {"JOIN", Context::Tables, false, false},
    {"STRAIGHT_JOIN", Context::Tables, false, false},
    {"UPDATE", Context::Tables, false, false},
    {"INTO", Context::Tables, false, false},
    {"TABLE", Context::Tables, false, true},
    {"TRUNCATE", Context::Tables, true, false},
    {"DESCRIBE", Context::Tables, true, false},
    {"DESC", Context::Tables, true, false},
    {"USE", Context::Databases, true, false},
    {"DATABASE", Context::Databases, false, false},
    {"SCHEMA", Context::Databases, false, false},
};

// Index of the clause keyword that governs position i, looking left past whole parenthesised groups.
int clauseBefore(const Statement &st, int i)
{
    static const QSet<QString> clauses = {"SELECT", "FROM",  "WHERE",  "JOIN",   "ON",    "SET",   "GROUP", "ORDER", "BY",
                                          "HAVING", "LIMIT", "VALUES", "UPDATE", "INTO",  "TABLE", "USING", "AND",   "OR"};
    int depth = 0;
    for (; i >= 0; --i) {
        if (st.isSymbol(i, ')')) {
            ++depth;
        } else if (st.isSymbol(i, '(')) {
            if (depth == 0)
                return -1;
            --depth;
        } else if (depth == 0 && clauses.contains(st.keyword(i))) {
            return i;
        }
    }
    return -1;
}

// The context for an unqualified name that follows the first `count` tokens.
Context contextAfter(const Statement &st, int count)
{
    if (count == 0)
        return Context::StatementStart;
    int i = count - 1;
    if (st.keyword(i) == QLatin1String("EXISTS")) {
        --i;
        if (st.keyword(i) == QLatin1String("NOT"))
            --i;
        if (st.keyword(i) != QLatin1String("IF"))
            return Context::General;
        --i;
    }
    const bool afterComma = st.isSymbol(i, ',');
    if (afterComma)
        i = clauseBefore(st, i - 1);
    const QString word = st.keyword(i);
    if (word.isEmpty())
        return Context::General;
    if (word == QLatin1String("UPDATE") && st.keyword(i - 1) == QLatin1String("KEY"))
        return Context::General;
    for (const Expectation &e : kExpectations) {
        if (word == QLatin1String(e.keyword) && (!e.onlyFirst || i == 0) && (!afterComma || e.list))
            return e.context;
    }
    return Context::General;
}

struct Resolver {
    const SchemaSnapshot &snapshot;
    const QString &currentDatabase;
    QStringList *missing;

    // The server's spelling of a database name, or empty when there is no such database.
    QString databaseName(const QString &typed) const
    {
        for (const QString &d : snapshot.databases)
            if (d.compare(typed, Qt::CaseInsensitive) == 0)
                return d;
        return {};
    }

    const QList<Table> *tablesOf(const QString &database) const
    {
        QString name = database.isEmpty() ? currentDatabase : database;
        if (name.isEmpty())
            return nullptr;
        auto it = snapshot.tables.constFind(name);
        if (it == snapshot.tables.constEnd()) {
            const QString known = databaseName(name);
            if (known.isEmpty() && name != currentDatabase)
                return nullptr;
            if (!known.isEmpty())
                name = known;
            it = snapshot.tables.constFind(name);
        }
        if (it == snapshot.tables.constEnd()) {
            if (!missing->contains(name))
                missing->append(name);
            return nullptr;
        }
        return &it.value();
    }

    const Table *table(const QString &database, const QString &name) const
    {
        if (const QList<Table> *tables = tablesOf(database))
            for (const Table &t : *tables)
                if (t.name.compare(name, Qt::CaseInsensitive) == 0)
                    return &t;
        return nullptr;
    }
};

struct Scope {
    Context context = Context::None;
    QList<const Table *> columnTables;
    QString tablesDatabase;  // empty: the current one

    void addColumnsOf(const Table *table)
    {
        if (table && !columnTables.contains(table))
            columnTables << table;
    }
};

Scope qualifiedScope(const QStringList &qualifier, const QList<TableRef> &refs, const Resolver &resolver)
{
    Scope scope;
    scope.context = Context::ColumnsOf;
    if (qualifier.size() == 2) {
        scope.addColumnsOf(resolver.table(qualifier[0], qualifier[1]));
        return scope;
    }
    const QString &q = qualifier[0];
    for (QString TableRef::*field : {&TableRef::alias, &TableRef::table}) {
        for (const TableRef &ref : refs) {
            if ((ref.*field).compare(q, Qt::CaseInsensitive) != 0)
                continue;
            // "FROM stats." reads as a table named stats until the name after the dot is typed.
            if (const Table *table = resolver.table(ref.database, ref.table)) {
                scope.addColumnsOf(table);
                return scope;
            }
        }
    }
    if (const Table *table = resolver.table(QString(), q)) {
        scope.addColumnsOf(table);
        return scope;
    }
    const QString database = resolver.databaseName(q);
    if (database.isEmpty())
        return {};
    scope.context = Context::TablesOf;
    scope.tablesDatabase = database;
    return scope;
}

struct Collector {
    QString prefix;
    DbType type = DbType::MySql;
    bool quoted;  // typed inside backticks: only identifiers fit, and they keep their backticks
    QList<Candidate> prefixMatches;
    QList<Candidate> substringMatches;

    void addIdentifier(const QString &name, Kind kind, const QString &detail = {})
    {
        const bool starts = name.startsWith(prefix, Qt::CaseInsensitive);
        if (!starts && !name.contains(prefix, Qt::CaseInsensitive))
            return;
        const QString insert = quoted || SqlText::needsQuoting(name) ? SqlText::quoteIdent(name, type) : name;
        (starts ? prefixMatches : substringMatches) << Candidate{name, kind, detail, insert};
    }

    void addWords(const QStringList &words, Kind kind)
    {
        if (quoted)
            return;
        for (const QString &word : words)
            if (word.startsWith(prefix, Qt::CaseInsensitive))
                prefixMatches << Candidate{word, kind, {}, word};
    }
};

} // namespace

QList<Table> tablesFromRows(const QList<Row> &tables, const QList<Row> &columns)
{
    QList<Table> out;
    out.reserve(tables.size());
    QHash<QString, int> index;
    for (const Row &row : tables) {
        Table table;
        table.name = row.value(0).toString();
        table.view = row.value(1).toString().contains(QLatin1String("VIEW"));
        index.insert(table.name, int(out.size()));
        out << table;
    }
    // Rows arrive grouped by table, so the lookup is only repeated when the table changes.
    QString currentName;
    int current = -1;
    for (const Row &row : columns) {
        const QString name = row.value(0).toString();
        if (current < 0 || name != currentName) {
            currentName = name;
            current = index.value(name, -1);
        }
        if (current >= 0)
            out[current].columns << Column{row.value(1).toString(), row.value(2).toString()};
    }
    return out;
}

Completion complete(const QString &text, int cursor, const SchemaSnapshot &snapshot, const QString &currentDatabase,
                    Trigger trigger)
{
    Completion out;
    out.replaceStart = out.replaceEnd = cursor;

    Statement st{text, {}};
    int target = -1;  // the name being typed, as an index into st.tokens
    int before = 0;   // tokens that end at or before the cursor
    for (const Token &t : SqlText::tokenize(text, snapshot.type)) {
        if (t.kind == TokenKind::Semicolon) {
            if (t.end > cursor)
                break;
            st.tokens.clear();
            before = 0;
            continue;
        }
        if (t.kind == TokenKind::Space)
            continue;
        const bool growsAtEnd = !t.closed || t.kind == TokenKind::Word || t.kind == TokenKind::Number;
        const bool cursorInside = cursor > t.start && (cursor < t.end || (cursor == t.end && growsAtEnd));
        if (cursorInside) {
            if (t.kind == TokenKind::String || t.kind == TokenKind::Comment || t.kind == TokenKind::Number)
                return out;
            if (t.kind == TokenKind::Word || t.kind == TokenKind::Ident)
                target = int(st.tokens.size());
        }
        if (t.kind == TokenKind::Comment)
            continue;
        if (t.end <= cursor && !cursorInside)
            ++before;
        st.tokens << t;
    }

    Collector collector;
    collector.quoted = false;
    collector.type = snapshot.type;
    if (target >= 0) {
        const Token &t = st.tokens[target];
        collector.quoted = t.kind == TokenKind::Ident;
        if (collector.quoted) {
            const QChar quote = text[t.start];
            collector.prefix = text.mid(t.start + 1, cursor - t.start - 1);
            if (quote != QLatin1Char('['))
                collector.prefix.replace(QString(2, quote), QString(quote));
            out.replaceEnd = t.closed ? t.end : cursor;
        } else {
            collector.prefix = text.mid(t.start, cursor - t.start);
            if (collector.prefix.startsWith('@'))
                return out;
        }
        out.replaceStart = t.start;
    }

    QStringList qualifier;
    if (st.isSymbol(before - 1, '.')) {
        if (!st.isName(before - 2))
            return out;
        qualifier << st.name(before - 2);
        if (st.isSymbol(before - 3, '.') && st.isName(before - 4))
            qualifier.prepend(st.name(before - 4));
    }
    if (trigger == Trigger::Typing && qualifier.isEmpty() && collector.prefix.size() < 2)
        return out;

    const Resolver resolver{snapshot, currentDatabase, &out.missingDatabases};
    const QList<TableRef> refs = tableRefs(st);
    Scope scope;
    if (!qualifier.isEmpty()) {
        scope = qualifiedScope(qualifier, refs, resolver);
    } else {
        scope.context = contextAfter(st, before);
        if (scope.context == Context::General)
            for (const TableRef &ref : refs)
                scope.addColumnsOf(resolver.table(ref.database, ref.table));
    }

    for (Source source : sourcesFor(scope.context)) {
        switch (source) {
        case Source::Columns: {
            QSet<QString> seen;
            for (const Table *table : scope.columnTables) {
                for (const Column &column : table->columns) {
                    const QString key = column.name.toLower();
                    if (seen.contains(key))
                        continue;
                    seen.insert(key);
                    collector.addIdentifier(column.name, Kind::Column, column.type);
                }
            }
            break;
        }
        case Source::Tables:
            if (const QList<Table> *tables = resolver.tablesOf(scope.tablesDatabase))
                for (const Table &table : *tables)
                    collector.addIdentifier(table.name, table.view ? Kind::View : Kind::Table);
            break;
        case Source::Databases:
            for (const QString &database : snapshot.databases)
                collector.addIdentifier(database, Kind::Database);
            break;
        case Source::Keywords:
            collector.addWords(SqlText::keywords(), Kind::Keyword);
            break;
        case Source::Functions:
            collector.addWords(SqlText::functions(), Kind::Function);
            break;
        }
    }
    out.candidates = collector.prefixMatches + collector.substringMatches;
    return out;
}

} // namespace SqlCompletion
