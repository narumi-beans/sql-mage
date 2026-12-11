#include "core/Filter.h"

#include "core/SqlDialect.h"
#include "core/SqlText.h"

using SqlText::escapeLike;
using SqlText::literal;
using SqlText::quoteIdent;

const QList<FilterOpInfo> &filterOps()
{
    static const QList<FilterOpInfo> table = {
        {FilterOp::Eq, "=", "比較", FilterArity::One},
        {FilterOp::Ne, "<>", "比較", FilterArity::One},
        {FilterOp::Lt, "<", "比較", FilterArity::One},
        {FilterOp::Gt, ">", "比較", FilterArity::One},
        {FilterOp::Le, "<=", "比較", FilterArity::One},
        {FilterOp::Ge, ">=", "比較", FilterArity::One},
        {FilterOp::In, "IN", "一覧", FilterArity::List},
        {FilterOp::NotIn, "NOT IN", "一覧", FilterArity::List},
        {FilterOp::IsNull, "IS NULL", "NULL", FilterArity::None},
        {FilterOp::IsNotNull, "IS NOT NULL", "NULL", FilterArity::None},
        {FilterOp::Between, "BETWEEN", "範囲", FilterArity::Range},
        {FilterOp::NotBetween, "NOT BETWEEN", "範囲", FilterArity::Range},
        {FilterOp::Like, "LIKE", "パターン", FilterArity::One},
        {FilterOp::Contains, "含む", "部分一致", FilterArity::One},
        {FilterOp::NotContains, "含まない", "部分一致", FilterArity::One},
        {FilterOp::ContainsCs, "含む（大文字小文字を区別）", "部分一致", FilterArity::One},
        {FilterOp::NotContainsCs, "含まない（大文字小文字を区別）", "部分一致", FilterArity::One},
        {FilterOp::StartsWith, "前方一致", "前方・後方一致", FilterArity::One},
        {FilterOp::EndsWith, "後方一致", "前方・後方一致", FilterArity::One},
        {FilterOp::StartsWithCs, "前方一致（大文字小文字を区別）", "前方・後方一致", FilterArity::One},
        {FilterOp::EndsWithCs, "後方一致（大文字小文字を区別）", "前方・後方一致", FilterArity::One},
    };
    return table;
}

const FilterOpInfo &filterOpInfo(FilterOp op)
{
    for (const auto &info : filterOps())
        if (info.op == op)
            return info;
    return filterOps().first();
}

namespace {

QStringList splitList(const QString &value)
{
    QStringList items;
    for (const QString &part : value.split(','))
        items << part.trimmed();
    return items;
}

QString listLiteral(const QString &value, DbType type)
{
    QStringList quoted;
    for (const QString &item : splitList(value))
        quoted << literal(item, type);
    return '(' + quoted.join(QLatin1String(", ")) + ')';
}

// SQLite's GLOB is its case-sensitive LIKE; * ? and [ match literally inside brackets.
QString globEscape(const QString &value)
{
    QString out;
    for (const QChar c : value) {
        if (c == '*' || c == '?' || c == '[')
            out += '[' + QString(c) + ']';
        else
            out += c;
    }
    return out;
}

// asText: compare the column's text. PostgreSQL has no LIKE for numbers and dates, and
// refuses to compare them with text that is not one, which matters when one value is
// tested against every column.
QString columnPredicate(const QString &column, FilterOp op, const QString &value, DbType type, bool asText)
{
    const QString name = quoteIdent(column, type);
    // `text` is the column as text, for LIKE; `c` is what the comparisons use.
    const QString text = type == DbType::PostgreSql ? QStringLiteral("CAST(%1 AS TEXT)").arg(name)
                         : type == DbType::SqlServer ? QStringLiteral("CAST(%1 AS NVARCHAR(MAX))").arg(name)
                                                     : name;
    const QString c = asText ? text : name;
    auto like = [&](const QString &pattern, bool negate, bool caseSensitive) {
        const QString no = negate ? QStringLiteral("NOT ") : QString();
        switch (type) {
        case DbType::MySql:
            return c + QLatin1Char(' ') + no + QStringLiteral("LIKE ") + (caseSensitive ? QLatin1String("BINARY ") : QLatin1String(""))
                   + literal(pattern, type);
        case DbType::PostgreSql:
            return text + QLatin1Char(' ') + no + (caseSensitive ? QStringLiteral("LIKE ") : QStringLiteral("ILIKE "))
                   + literal(pattern, type);
        case DbType::SqlServer: {
            // The collation decides case: name it, whatever the database's is. [ starts a character class.
            QString escaped = pattern;
            escaped.replace('[', QLatin1String("\\["));
            return text + QStringLiteral(" COLLATE ") + (caseSensitive ? QLatin1String("Latin1_General_100_CS_AS_SC") : QLatin1String("Latin1_General_100_CI_AS_SC"))
                   + QLatin1Char(' ') + no + QStringLiteral("LIKE ") + literal(escaped, type) + SqlDialect::likeEscape(type);
        }
        case DbType::Sqlite:
            break;
        }
        if (!caseSensitive)
            return c + QLatin1Char(' ') + no + QStringLiteral("LIKE ") + literal(pattern, type) + SqlDialect::likeEscape(type);
        // The pattern was written for LIKE: turn its wildcards and escapes into GLOB's.
        QString glob;
        for (int i = 0; i < pattern.size(); ++i) {
            const QChar ch = pattern[i];
            if (ch == '\\' && i + 1 < pattern.size())
                glob += globEscape(QString(pattern[++i]));
            else if (ch == '%')
                glob += '*';
            else if (ch == '_')
                glob += '?';
            else
                glob += globEscape(QString(ch));
        }
        return c + QLatin1Char(' ') + no + QStringLiteral("GLOB ") + literal(glob, type);
    };
    const QString v = escapeLike(value);
    switch (op) {
    case FilterOp::Eq: return c + " = " + literal(value, type);
    case FilterOp::Ne: return c + " <> " + literal(value, type);
    case FilterOp::Lt: return c + " < " + literal(value, type);
    case FilterOp::Gt: return c + " > " + literal(value, type);
    case FilterOp::Le: return c + " <= " + literal(value, type);
    case FilterOp::Ge: return c + " >= " + literal(value, type);
    case FilterOp::In: return c + " IN " + listLiteral(value, type);
    case FilterOp::NotIn: return c + " NOT IN " + listLiteral(value, type);
    case FilterOp::IsNull: return name + " IS NULL";
    case FilterOp::IsNotNull: return name + " IS NOT NULL";
    case FilterOp::Between:
    case FilterOp::NotBetween: {
        const QStringList range = splitList(value);
        const QString lo = range.value(0);
        const QString hi = range.value(1);
        return c + (op == FilterOp::NotBetween ? " NOT BETWEEN " : " BETWEEN ") + literal(lo, type) + " AND "
               + literal(hi, type);
    }
    case FilterOp::Like:
        return text + " LIKE " + literal(value, type) + SqlDialect::likeEscape(type);
    case FilterOp::Contains: return like('%' + v + '%', false, false);
    case FilterOp::NotContains: return like('%' + v + '%', true, false);
    case FilterOp::ContainsCs: return like('%' + v + '%', false, true);
    case FilterOp::NotContainsCs: return like('%' + v + '%', true, true);
    case FilterOp::StartsWith: return like(v + '%', false, false);
    case FilterOp::EndsWith: return like('%' + v, false, false);
    case FilterOp::StartsWithCs: return like(v + '%', false, true);
    case FilterOp::EndsWithCs: return like('%' + v, false, true);
    }
    return {};
}

} // namespace

namespace FilterSql {

QString predicate(const FilterCondition &condition, const QStringList &allColumns, DbType type)
{
    switch (condition.target) {
    case FilterTarget::RawSql:
        return condition.value.trimmed().isEmpty() ? QString() : '(' + condition.value.trimmed() + ')';
    case FilterTarget::Column:
        return condition.column.isEmpty() ? QString()
                                          : columnPredicate(condition.column, condition.op, condition.value, type, false);
    case FilterTarget::AnyColumn: {
        QStringList parts;
        for (const QString &column : allColumns)
            parts << columnPredicate(column, condition.op, condition.value, type, true);
        return parts.isEmpty() ? QString() : '(' + parts.join(QLatin1String(" OR ")) + ')';
    }
    }
    return {};
}

QString whereClause(const QList<FilterCondition> &conditions, const QStringList &allColumns, DbType type)
{
    QStringList parts;
    for (const FilterCondition &c : conditions) {
        if (!c.enabled)
            continue;
        const QString p = predicate(c, allColumns, type);
        if (!p.isEmpty())
            parts << p;
    }
    return parts.join(QLatin1String(" AND "));
}

QString select(const SelectSpec &spec)
{
    QString sql = QStringLiteral("SELECT * FROM ") + SqlText::qualified(spec.database, spec.table, spec.type);
    if (!spec.where.isEmpty())
        sql += QStringLiteral(" WHERE ") + spec.where;
    if (!spec.orderBy.isEmpty()) {
        sql += QStringLiteral(" ORDER BY ") + quoteIdent(spec.orderBy, spec.type);
        if (spec.descending)
            sql += QStringLiteral(" DESC");
        if (!spec.thenBy.isEmpty() && spec.thenBy != spec.orderBy)
            sql += QStringLiteral(", ") + quoteIdent(spec.thenBy, spec.type);
    }
    if (spec.limit <= 0)
        return sql + ';';
    if (spec.type == DbType::SqlServer) {
        // OFFSET needs an ORDER BY; any order will do when the table has no key.
        if (spec.orderBy.isEmpty())
            sql += QStringLiteral(" ORDER BY (SELECT NULL)");
        sql += QStringLiteral(" OFFSET %1 ROWS FETCH NEXT %2 ROWS ONLY;").arg(spec.offset).arg(spec.limit);
        return sql;
    }
    sql += QStringLiteral(" LIMIT %1 OFFSET %2;").arg(spec.limit).arg(spec.offset);
    return sql;
}

QString count(const SelectSpec &spec)
{
    QString sql = QStringLiteral("SELECT COUNT(*) FROM ") + SqlText::qualified(spec.database, spec.table, spec.type);
    if (!spec.where.isEmpty())
        sql += QStringLiteral(" WHERE ") + spec.where;
    return sql + ';';
}

} // namespace FilterSql
