#include "core/TableStructure.h"

#include "core/SqlText.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace {

struct Token {
    enum class Kind { Word, Ident, String, Paren, Comma };
    Kind kind = Kind::Word;
    QString text;  // Ident: the unquoted name. Everything else: the source text.
    int start = 0;
    int end = 0;   // exclusive

    bool is(const char *word) const
    {
        return kind == Kind::Word && text.compare(QLatin1String(word), Qt::CaseInsensitive) == 0;
    }
};

// Index just past the quoted run starting at s[i] (quote doubled or backslash-escaped inside).
int skipQuoted(const QString &s, int i)
{
    const QChar quote = s.at(i);
    for (++i; i < s.size(); ++i) {
        if (s.at(i) == '\\' && quote != '`') {
            ++i;
        } else if (s.at(i) == quote) {
            if (i + 1 < s.size() && s.at(i + 1) == quote)
                ++i;
            else
                return i + 1;
        }
    }
    return int(s.size());
}

int skipParens(const QString &s, int i)
{
    int depth = 0;
    while (i < s.size()) {
        const QChar c = s.at(i);
        if (c == '\'' || c == '"' || c == '`') {
            i = skipQuoted(s, i);
            continue;
        }
        if (c == '(')
            ++depth;
        else if (c == ')' && --depth == 0)
            return i + 1;
        ++i;
    }
    return int(s.size());
}

// Version comments (/*!80023 INVISIBLE */) are unwrapped: their content is ordinary tokens.
QList<Token> tokenize(const QString &s)
{
    QList<Token> tokens;
    int i = 0;
    while (i < s.size()) {
        const QChar c = s.at(i);
        if (c.isSpace()) {
            ++i;
        } else if (s.mid(i, 3) == QLatin1String("/*!")) {
            i += 3;
            while (i < s.size() && s.at(i).isDigit())
                ++i;
        } else if (s.mid(i, 2) == QLatin1String("*/")) {
            i += 2;
        } else if (c == ',') {
            tokens << Token{Token::Kind::Comma, QStringLiteral(","), i, i + 1};
            ++i;
        } else if (c == '`') {
            const int end = skipQuoted(s, i);
            tokens << Token{Token::Kind::Ident, s.mid(i + 1, end - i - 2).replace(QLatin1String("``"), QLatin1String("`")),
                            i, end};
            i = end;
        } else if (c == '\'' || c == '"') {
            const int end = skipQuoted(s, i);
            tokens << Token{Token::Kind::String, s.mid(i, end - i), i, end};
            i = end;
        } else if (c == '(') {
            const int end = skipParens(s, i);
            tokens << Token{Token::Kind::Paren, s.mid(i, end - i), i, end};
            i = end;
        } else {
            int end = i;
            while (end < s.size() && !s.at(end).isSpace() && !QStringLiteral(",('\"`").contains(s.at(end))
                   && s.mid(end, 2) != QLatin1String("*/") && s.mid(end, 3) != QLatin1String("/*!"))
                ++end;
            if (end == i)
                ++end;
            tokens << Token{Token::Kind::Word, s.mid(i, end - i), i, end};
            i = end;
        }
    }
    return tokens;
}

QList<QList<Token>> splitOnCommas(const QList<Token> &tokens)
{
    QList<QList<Token>> items;
    QList<Token> current;
    for (const Token &t : tokens) {
        if (t.kind == Token::Kind::Comma) {
            items << current;
            current.clear();
        } else {
            current << t;
        }
    }
    if (!current.isEmpty())
        items << current;
    return items;
}

QString inside(const QString &parenthesized)
{
    return parenthesized.mid(1, parenthesized.size() - 2);
}

QString unquoteString(const QString &raw)
{
    static const QHash<QChar, QChar> escapes{{'0', QChar(0)}, {'n', '\n'}, {'r', '\r'}, {'t', '\t'},
                                             {'b', '\b'},     {'Z', QChar(26)}};
    const QChar quote = raw.at(0);
    QString out;
    for (int i = 1; i < raw.size() - 1; ++i) {
        const QChar c = raw.at(i);
        if (c == '\\' && i + 1 < raw.size() - 1) {
            const QChar next = raw.at(++i);
            out += escapes.value(next, next);
        } else {
            if (c == quote && raw.at(i + 1) == quote)
                ++i;
            out += c;
        }
    }
    return out;
}

// Changes case outside quotes and collapses whitespace, so a type compares equal however the
// user typed it while enum('A','b') keeps its values.
QString recased(const QString &text, bool upper)
{
    QString out;
    int i = 0;
    while (i < text.size()) {
        const QChar c = text.at(i);
        if (c == '\'' || c == '"' || c == '`') {
            const int end = skipQuoted(text, i);
            out += text.mid(i, end - i);
            i = end;
        } else if (c.isSpace()) {
            if (!out.isEmpty() && !out.endsWith(' '))
                out += ' ';
            ++i;
        } else {
            out += upper ? c.toUpper() : c.toLower();
            ++i;
        }
    }
    return out.trimmed();
}

QString baseType(const QString &type)
{
    static const QRegularExpression word(QStringLiteral("^[a-z]+"));
    return word.match(type).captured(0);
}

// The source text of a value that starts at tokens[i]: a word with what is glued to it
// (CURRENT_TIMESTAMP(3), b'101'), or a single string / parenthesized expression.
QString takeValue(const QString &source, const QList<Token> &tokens, int &i)
{
    const int start = tokens.at(i).start;
    int end = tokens.at(i).end;
    if (tokens.at(i).kind == Token::Kind::Word)
        while (i + 1 < tokens.size() && tokens.at(i + 1).start == end
               && (tokens.at(i + 1).kind == Token::Kind::Paren || tokens.at(i + 1).kind == Token::Kind::String))
            end = tokens.at(++i).end;
    return source.mid(start, end - start);
}

ColumnDef parseColumn(const QString &source, const QList<Token> &t)
{
    ColumnDef c;
    c.name = t.at(0).text;
    c.nullable = true;
    int i = 1;
    if (i < t.size())
        c.type = t.at(i++).text;
    if (i < t.size() && t.at(i).kind == Token::Kind::Paren)
        c.type += t.at(i++).text;
    QStringList other;
    for (; i < t.size(); ++i) {
        const Token &tok = t.at(i);
        const bool hasNext = i + 1 < t.size();
        if (tok.is("unsigned")) {
            c.isUnsigned = true;
        } else if (tok.is("zerofill")) {
            c.zerofill = true;
        } else if (tok.is("character") && hasNext && t.at(i + 1).is("set") && i + 2 < t.size()) {
            c.charset = t.at(i += 2).text;
        } else if (tok.is("collate") && hasNext) {
            c.collation = t.at(++i).text;
        } else if (tok.is("generated") && hasNext && t.at(i + 1).is("always")) {
            ++i;
        } else if (tok.is("as") && hasNext && t.at(i + 1).kind == Token::Kind::Paren) {
            c.generatedExpression = t.at(++i).text;
        } else if (tok.is("virtual")) {
            c.generatedStored = false;
        } else if (tok.is("stored")) {
            c.generatedStored = true;
        } else if (tok.is("not") && hasNext && t.at(i + 1).is("null")) {
            c.nullable = false;
            ++i;
        } else if (tok.is("null")) {
            c.nullable = true;
        } else if (tok.is("default") && hasNext) {
            const Token &value = t.at(++i);
            if (value.kind == Token::Kind::String)
                c.defaultValue = {ColumnDefault::Kind::Literal, unquoteString(value.text)};
            else if (value.is("null"))
                c.defaultValue = {ColumnDefault::Kind::Null, {}};
            else
                c.defaultValue = {ColumnDefault::Kind::Expression, takeValue(source, t, i)};
        } else if (tok.is("on") && hasNext && t.at(i + 1).is("update") && i + 2 < t.size()) {
            i += 2;
            c.onUpdate = takeValue(source, t, i);
        } else if (tok.is("auto_increment")) {
            c.autoIncrement = true;
        } else if (tok.is("invisible")) {
            c.invisible = true;
        } else if (tok.is("visible")) {
            c.invisible = false;
        } else if (tok.is("comment") && hasNext && t.at(i + 1).kind == Token::Kind::String) {
            c.comment = unquoteString(t.at(++i).text);
        } else {
            other << source.mid(tok.start, tok.end - tok.start);
        }
    }
    c.otherAttributes = other.join(' ');
    return TableStructureSql::normalized(c);
}

IndexDef parseIndex(const QString &source, const QList<Token> &t)
{
    IndexDef index;
    int i = 0;
    if (t.at(0).is("primary")) {
        index.kind = IndexDef::Kind::Primary;
        index.name = QStringLiteral("PRIMARY");
        ++i;
    } else if (t.at(0).is("unique")) {
        index.kind = IndexDef::Kind::Unique;
        ++i;
    } else if (t.at(0).is("fulltext")) {
        index.kind = IndexDef::Kind::Fulltext;
        ++i;
    } else if (t.at(0).is("spatial")) {
        index.kind = IndexDef::Kind::Spatial;
        ++i;
    }
    if (i < t.size() && (t.at(i).is("key") || t.at(i).is("index")))
        ++i;
    if (i < t.size() && t.at(i).kind == Token::Kind::Ident)
        index.name = t.at(i++).text;
    if (i < t.size() && t.at(i).kind == Token::Kind::Paren) {
        const QString parts = inside(t.at(i++).text);
        for (const QList<Token> &part : splitOnCommas(tokenize(parts))) {
            IndexColumn column;
            for (const Token &p : part) {
                if (p.kind == Token::Kind::Ident)
                    column.name = p.text;
                else if (p.kind == Token::Kind::Paren && column.name.isEmpty())
                    column.expression = p.text;
                else if (p.kind == Token::Kind::Paren)
                    column.prefixLength = inside(p.text).toInt();
                else if (p.is("desc"))
                    column.descending = true;
            }
            index.columns << column;
        }
    }
    if (i < t.size())
        index.options = source.mid(t.at(i).start, t.last().end - t.at(i).start)
                            .remove(QRegularExpression(QStringLiteral("/\\*!\\d*\\s*|\\s*\\*/")));
    return index;
}

const QRegularExpression &expressionDefaultPattern()
{
    static const QRegularExpression re(
        QStringLiteral("^(\\(.*\\)|(CURRENT_TIMESTAMP|NOW|LOCALTIME|LOCALTIMESTAMP)(\\(\\d*\\))?|TRUE|FALSE"
                       "|[BX]'[0-9A-F]*')$"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    return re;
}

// Indexes of a longest increasing subsequence of `values`.
QSet<int> longestIncreasing(const QList<int> &values)
{
    const int n = int(values.size());
    QList<int> length(n, 1), previous(n, -1);
    int best = -1;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < i; ++j)
            if (values.at(j) < values.at(i) && length.at(j) + 1 > length.at(i)) {
                length[i] = length.at(j) + 1;
                previous[i] = j;
            }
        if (best < 0 || length.at(i) > length.at(best))
            best = i;
    }
    QSet<int> kept;
    for (int i = best; i >= 0; i = previous.at(i))
        kept.insert(i);
    return kept;
}

template <typename T>
int indexOfName(const QList<T> &list, const QString &name)
{
    for (int i = 0; i < list.size(); ++i)
        if (list.at(i).name == name)
            return i;
    return -1;
}

IndexDef withoutMissingColumns(IndexDef index, const QList<ColumnDef> &columns)
{
    index.columns.erase(std::remove_if(index.columns.begin(), index.columns.end(),
                                       [&](const IndexColumn &c) {
                                           return !c.name.isEmpty() && indexOfName(columns, c.name) < 0;
                                       }),
                        index.columns.end());
    return index;
}

QString dropIndexClause(const IndexDef &index)
{
    return index.kind == IndexDef::Kind::Primary
               ? QStringLiteral("DROP PRIMARY KEY")
               : QStringLiteral("DROP INDEX %1").arg(SqlText::quoteIdent(index.name));
}

} // namespace

ColumnDefault ColumnDefault::fromUserText(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return {Kind::None, {}};
    if (t.compare(QLatin1String("NULL"), Qt::CaseInsensitive) == 0)
        return {Kind::Null, {}};
    if (t.size() >= 2 && t.startsWith('\'') && skipQuoted(t, 0) == t.size() && t.endsWith('\''))
        return {Kind::Literal, unquoteString(t)};
    if (expressionDefaultPattern().match(t).hasMatch())
        return {Kind::Expression, t};
    return {Kind::Literal, t};
}

QString ColumnDefault::userText() const
{
    switch (kind) {
    case Kind::None: return {};
    case Kind::Null: return QStringLiteral("NULL");
    case Kind::Expression: return text;
    case Kind::Literal: return fromUserText(text) == *this ? text : SqlText::literal(text);
    }
    return {};
}

bool ColumnDef::supportsUnsigned() const
{
    static const QSet<QString> numeric{"tinyint", "smallint", "mediumint", "int",   "integer", "bigint", "decimal",
                                       "dec",     "numeric",  "fixed",     "float", "double",  "real"};
    return numeric.contains(baseType(type));
}

bool ColumnDef::isTextType() const
{
    static const QSet<QString> text{"char", "varchar", "tinytext", "text", "mediumtext", "longtext", "enum", "set"};
    return text.contains(baseType(type));
}

QString ColumnDef::typeText() const
{
    return type + (isUnsigned ? QStringLiteral(" unsigned") : QString())
           + (zerofill ? QStringLiteral(" zerofill") : QString());
}

QString ColumnDef::extraText() const
{
    QStringList parts;
    if (autoIncrement)
        parts << QStringLiteral("auto_increment");
    if (!onUpdate.isEmpty())
        parts << QStringLiteral("on update ") + onUpdate;
    if (isGenerated())
        parts << QStringLiteral("GENERATED ALWAYS AS %1 %2")
                     .arg(generatedExpression, generatedStored ? QStringLiteral("STORED") : QStringLiteral("VIRTUAL"));
    if (invisible)
        parts << QStringLiteral("INVISIBLE");
    if (!otherAttributes.isEmpty())
        parts << otherAttributes;
    return parts.join(' ');
}

void ColumnDef::setExtraText(const QString &text)
{
    static const QRegularExpression onUpdatePattern(QStringLiteral("\\bon\\s+update\\s+(\\S+)"),
                                                    QRegularExpression::CaseInsensitiveOption);
    autoIncrement = text.contains(QLatin1String("auto_increment"), Qt::CaseInsensitive);
    onUpdate = onUpdatePattern.match(text).captured(1);
}

bool ColumnDef::operator==(const ColumnDef &o) const
{
    return name == o.name && type == o.type && isUnsigned == o.isUnsigned && zerofill == o.zerofill
           && charset == o.charset && collation == o.collation && nullable == o.nullable
           && defaultValue == o.defaultValue && onUpdate == o.onUpdate && autoIncrement == o.autoIncrement
           && generatedExpression == o.generatedExpression && generatedStored == o.generatedStored
           && invisible == o.invisible && comment == o.comment && otherAttributes == o.otherAttributes;
}

QString IndexDef::kindName(Kind kind)
{
    switch (kind) {
    case Kind::Primary: return QStringLiteral("PRIMARY");
    case Kind::Unique: return QStringLiteral("UNIQUE");
    case Kind::Index: return QStringLiteral("INDEX");
    case Kind::Fulltext: return QStringLiteral("FULLTEXT");
    case Kind::Spatial: return QStringLiteral("SPATIAL");
    }
    return {};
}

QString IndexDef::columnsText() const
{
    QStringList parts;
    for (const IndexColumn &c : columns) {
        QString part = c.name.isEmpty() ? c.expression : SqlText::quoteIdent(c.name);
        if (c.prefixLength > 0)
            part += QStringLiteral("(%1)").arg(c.prefixLength);
        if (c.descending)
            part += QStringLiteral(" DESC");
        parts << part;
    }
    return parts.join(QStringLiteral(", "));
}

QStringList TableStructure::primaryKey() const
{
    QStringList names;
    for (const IndexDef &index : indexes)
        if (index.kind == IndexDef::Kind::Primary)
            for (const IndexColumn &c : index.columns)
                names << c.name;
    return names;
}

StagedStructure StagedStructure::from(const TableStructure &structure)
{
    StagedStructure staged;
    for (const ColumnDef &c : structure.columns)
        staged.columns << StagedColumn{c.name, c, false};
    for (const IndexDef &i : structure.indexes)
        staged.indexes << StagedIndex{i.name, i, false};
    return staged;
}

void StagedStructure::renameColumn(int column, const QString &name)
{
    const QString before = columns.at(column).def.name;
    columns[column].def.name = name;
    for (StagedIndex &index : indexes)
        for (IndexColumn &c : index.def.columns)
            if (!c.name.isEmpty() && c.name == before)
                c.name = name;
}

TableStructure StagedStructure::result() const
{
    TableStructure out;
    for (const StagedColumn &c : columns)
        if (!c.dropped)
            out.columns << TableStructureSql::normalized(c.def);
    for (const StagedIndex &index : indexes) {
        if (index.dropped)
            continue;
        const IndexDef def = withoutMissingColumns(index.def, out.columns);
        if (!def.columns.isEmpty())
            out.indexes << def;
    }
    return out;
}

int StructureChanges::pendingCount() const
{
    const auto pending = [](EditState s) { return s != EditState::Clean; };
    return int(std::count_if(columns.begin(), columns.end(), pending)
               + std::count_if(indexes.begin(), indexes.end(), pending));
}

namespace TableStructureSql {

bool parseCreateTable(const QString &ddl, TableStructure *out, QString *error)
{
    const QList<Token> top = tokenize(ddl);
    int body = -1;
    for (int i = 0; i < top.size() && body < 0; ++i)
        if (top.at(i).kind == Token::Kind::Paren)
            body = i;
    const bool isTable = top.size() > 2 && top.at(0).is("create")
                         && (top.at(1).is("table") || (top.at(1).is("temporary") && top.at(2).is("table")));
    if (!isTable || body < 0) {
        if (error)
            *error = QStringLiteral("not a CREATE TABLE statement");
        return false;
    }
    const QString source = inside(top.at(body).text);
    TableStructure structure;
    for (const QList<Token> &item : splitOnCommas(tokenize(source))) {
        const Token &first = item.first();
        if (first.kind == Token::Kind::Ident) {
            structure.columns << parseColumn(source, item);
        } else if (first.is("constraint")) {
            int fk = -1;
            for (int i = 1; i + 1 < item.size() && fk < 0; ++i)
                if (item.at(i).is("foreign") && item.at(i + 1).is("key"))
                    fk = i;
            if (fk < 0 || fk + 4 >= item.size() || item.at(fk + 2).kind != Token::Kind::Paren)
                continue;
            ForeignKeyDef key;
            if (item.at(1).kind == Token::Kind::Ident)
                key.name = item.at(1).text;
            for (const Token &column : tokenize(inside(item.at(fk + 2).text)))
                if (column.kind == Token::Kind::Ident)
                    key.columns << column.text;
            key.references = source.mid(item.at(fk + 4).start, item.last().end - item.at(fk + 4).start);
            structure.foreignKeys << key;
        } else if (first.is("primary") || first.is("unique") || first.is("key") || first.is("index")
                   || first.is("fulltext") || first.is("spatial")) {
            structure.indexes << parseIndex(source, item);
        }
    }
    *out = structure;
    return true;
}

ColumnDef normalized(ColumnDef c)
{
    c.name = c.name.trimmed();
    c.type = recased(c.type, false);
    static const QRegularExpression flag(QStringLiteral("\\s+(unsigned|zerofill)$"));
    for (QRegularExpressionMatch m = flag.match(c.type); m.hasMatch(); m = flag.match(c.type)) {
        (m.captured(1) == QLatin1String("unsigned") ? c.isUnsigned : c.zerofill) = true;
        c.type.chop(m.capturedLength());
    }
    if (!c.supportsUnsigned())
        c.isUnsigned = c.zerofill = false;
    if (c.zerofill)
        c.isUnsigned = true;
    if (!c.isTextType()) {
        c.charset.clear();
        c.collation.clear();
    }
    if (c.isGenerated()) {
        c.defaultValue = {};
        c.onUpdate.clear();
        c.autoIncrement = false;
    }
    if (c.autoIncrement) {
        c.nullable = false;
        c.defaultValue = {};
    }
    // For a nullable column "no default" and DEFAULT NULL are the same thing; a NOT NULL
    // column cannot default to NULL.
    if (c.defaultValue.kind == ColumnDefault::Kind::None && c.nullable && !c.isGenerated())
        c.defaultValue.kind = ColumnDefault::Kind::Null;
    else if (c.defaultValue.kind == ColumnDefault::Kind::Null && !c.nullable)
        c.defaultValue.kind = ColumnDefault::Kind::None;
    return c;
}

QString columnDefinition(const ColumnDef &column)
{
    const ColumnDef c = normalized(column);
    QStringList parts{SqlText::quoteIdent(c.name), recased(c.typeText(), true)};
    if (!c.charset.isEmpty())
        parts << QStringLiteral("CHARACTER SET ") + c.charset;
    if (!c.collation.isEmpty())
        parts << QStringLiteral("COLLATE ") + c.collation;
    if (c.isGenerated())
        parts << QStringLiteral("GENERATED ALWAYS AS ") + c.generatedExpression
              << (c.generatedStored ? QStringLiteral("STORED") : QStringLiteral("VIRTUAL"));
    parts << (c.nullable ? QStringLiteral("NULL") : QStringLiteral("NOT NULL"));
    switch (c.defaultValue.kind) {
    case ColumnDefault::Kind::None: break;
    case ColumnDefault::Kind::Null: parts << QStringLiteral("DEFAULT NULL"); break;
    case ColumnDefault::Kind::Literal: parts << QStringLiteral("DEFAULT ") + SqlText::literal(c.defaultValue.text); break;
    case ColumnDefault::Kind::Expression: parts << QStringLiteral("DEFAULT ") + c.defaultValue.text; break;
    }
    if (!c.onUpdate.isEmpty())
        parts << QStringLiteral("ON UPDATE ") + c.onUpdate;
    if (c.autoIncrement)
        parts << QStringLiteral("AUTO_INCREMENT");
    if (c.invisible)
        parts << QStringLiteral("INVISIBLE");
    if (!c.comment.isEmpty())
        parts << QStringLiteral("COMMENT ") + SqlText::literal(c.comment);
    if (!c.otherAttributes.isEmpty())
        parts << c.otherAttributes;
    return parts.join(' ');
}

QString indexDefinition(const IndexDef &index)
{
    QString head;
    switch (index.kind) {
    case IndexDef::Kind::Primary: head = QStringLiteral("PRIMARY KEY"); break;
    case IndexDef::Kind::Unique: head = QStringLiteral("UNIQUE INDEX"); break;
    case IndexDef::Kind::Index: head = QStringLiteral("INDEX"); break;
    case IndexDef::Kind::Fulltext: head = QStringLiteral("FULLTEXT INDEX"); break;
    case IndexDef::Kind::Spatial: head = QStringLiteral("SPATIAL INDEX"); break;
    }
    if (index.kind != IndexDef::Kind::Primary && !index.name.isEmpty())
        head += ' ' + SqlText::quoteIdent(index.name);
    QString sql = QStringLiteral("%1 (%2)").arg(head, index.columnsText());
    if (!index.options.isEmpty())
        sql += ' ' + index.options;
    return sql;
}

StructureChanges changes(const TableStructure &original, const StagedStructure &staged)
{
    StructureChanges out;
    QStringList indexDrops, columnDrops, inPlace, positioned, indexAdds;

    // Columns that exist after the ALTER, in the wanted order.
    QList<int> target;
    QHash<QString, QString> renamed;  // original name -> new name
    QSet<QString> seenOriginals;
    QList<int> originalOf(staged.columns.size(), -1);
    for (int i = 0; i < staged.columns.size(); ++i) {
        const StagedColumn &c = staged.columns.at(i);
        originalOf[i] = c.originalName.isEmpty() ? -1 : indexOfName(original.columns, c.originalName);
        if (originalOf.at(i) >= 0)
            seenOriginals.insert(c.originalName);
        if (c.dropped)
            continue;
        target << i;
        if (originalOf.at(i) >= 0)
            renamed.insert(c.originalName, c.def.name.trimmed());
    }

    for (int i = 0; i < staged.columns.size(); ++i)
        if (staged.columns.at(i).dropped && originalOf.at(i) >= 0)
            out.droppedColumns << staged.columns.at(i).originalName;
    for (const ColumnDef &c : original.columns)
        if (!seenOriginals.contains(c.name))
            out.droppedColumns << c.name;
    for (const QString &name : std::as_const(out.droppedColumns))
        columnDrops << QStringLiteral("DROP COLUMN %1").arg(SqlText::quoteIdent(name));

    // Existing columns that keep their relative order stay where they are; the others and
    // the new ones get FIRST / AFTER. New columns at the very end are simply appended.
    QList<int> existingTargets, originalPositions;
    for (int t = 0; t < target.size(); ++t)
        if (originalOf.at(target.at(t)) >= 0) {
            existingTargets << t;
            originalPositions << originalOf.at(target.at(t));
        }
    const QSet<int> keptOrder = longestIncreasing(originalPositions);
    QSet<int> needsPosition;
    for (int k = 0; k < existingTargets.size(); ++k)
        if (!keptOrder.contains(k))
            needsPosition.insert(existingTargets.at(k));
    int trailingNew = int(target.size());
    while (trailingNew > 0 && originalOf.at(target.at(trailingNew - 1)) < 0)
        --trailingNew;
    for (int t = 0; t < trailingNew; ++t)
        if (originalOf.at(target.at(t)) < 0)
            needsPosition.insert(t);

    out.columns = QList<EditState>(staged.columns.size(), EditState::Clean);
    out.columnMoved = QList<bool>(staged.columns.size(), false);
    for (int i = 0; i < staged.columns.size(); ++i)
        if (staged.columns.at(i).dropped)
            out.columns[i] = originalOf.at(i) >= 0 ? EditState::Deleted : EditState::Clean;

    for (int t = 0; t < target.size(); ++t) {
        const int i = target.at(t);
        const ColumnDef def = normalized(staged.columns.at(i).def);
        QString position;
        if (needsPosition.contains(t))
            position = t == 0 ? QStringLiteral(" FIRST")
                              : QStringLiteral(" AFTER %1")
                                    .arg(SqlText::quoteIdent(staged.columns.at(target.at(t - 1)).def.name.trimmed()));
        if (originalOf.at(i) < 0) {
            out.columns[i] = EditState::Inserted;
            positioned << QStringLiteral("ADD COLUMN %1%2").arg(columnDefinition(def), position);
            continue;
        }
        const ColumnDef &before = original.columns.at(originalOf.at(i));
        const bool isRenamed = def.name != before.name;
        ColumnDef sameName = def;
        sameName.name = before.name;
        const bool isChanged = sameName != before;
        const bool isMoved = !position.isEmpty();
        out.columnMoved[i] = isMoved;
        if (!isRenamed && !isChanged && !isMoved)
            continue;
        out.columns[i] = EditState::Modified;
        QString clause;
        if (isRenamed && !isChanged && !isMoved)
            clause = QStringLiteral("RENAME COLUMN %1 TO %2").arg(SqlText::quoteIdent(before.name), SqlText::quoteIdent(def.name));
        else if (isRenamed)
            clause = QStringLiteral("CHANGE COLUMN %1 %2%3").arg(SqlText::quoteIdent(before.name), columnDefinition(def), position);
        else
            clause = QStringLiteral("MODIFY COLUMN %1%2").arg(columnDefinition(def), position);
        (isMoved ? positioned : inPlace) << clause;
    }

    const TableStructure result = staged.result();
    QSet<QString> seenIndexes;
    out.indexes = QList<EditState>(staged.indexes.size(), EditState::Clean);
    for (int i = 0; i < staged.indexes.size(); ++i) {
        const StagedIndex &s = staged.indexes.at(i);
        const IndexDef effective = withoutMissingColumns(s.def, result.columns);
        out.effectiveIndexes << effective;
        const int originalIndex = s.originalName.isEmpty() ? -1 : indexOfName(original.indexes, s.originalName);
        const bool gone = s.dropped || effective.columns.isEmpty();
        if (originalIndex < 0) {
            if (!gone) {
                out.indexes[i] = EditState::Inserted;
                indexAdds << QStringLiteral("ADD ") + indexDefinition(effective);
            }
            continue;
        }
        seenIndexes.insert(s.originalName);
        IndexDef before = original.indexes.at(originalIndex);
        if (gone) {
            out.indexes[i] = EditState::Deleted;
            indexDrops << dropIndexClause(before);
            out.droppedIndexes << before.name;
            continue;
        }
        const QString originalName = before.name;
        for (IndexColumn &c : before.columns)
            c.name = renamed.value(c.name, c.name);
        if (effective == before)
            continue;
        out.indexes[i] = EditState::Modified;
        before.name = effective.name;
        if (effective == before && effective.kind != IndexDef::Kind::Primary) {
            indexAdds << QStringLiteral("RENAME INDEX %1 TO %2")
                             .arg(SqlText::quoteIdent(originalName), SqlText::quoteIdent(effective.name));
        } else {
            before.name = originalName;
            indexDrops << dropIndexClause(before);
            indexAdds << QStringLiteral("ADD ") + indexDefinition(effective);
        }
    }
    for (const IndexDef &index : original.indexes)
        if (!seenIndexes.contains(index.name)) {
            indexDrops << dropIndexClause(index);
            out.droppedIndexes << index.name;
        }
    out.clauses = indexDrops + columnDrops + inPlace + positioned + indexAdds;
    return out;
}

QString alterTable(const QString &database, const QString &table, const TableStructure &original,
                   const StagedStructure &staged)
{
    const QStringList clauses = changes(original, staged).clauses;
    if (clauses.isEmpty())
        return {};
    return QStringLiteral("ALTER TABLE %1\n  %2;")
        .arg(SqlText::qualified(database, table), clauses.join(QStringLiteral(",\n  ")));
}

QStringList typeSuggestions()
{
    return {QStringLiteral("int"),             QStringLiteral("int unsigned"), QStringLiteral("bigint"),
            QStringLiteral("bigint unsigned"), QStringLiteral("tinyint(1)"),   QStringLiteral("smallint"),
            QStringLiteral("decimal(10,2)"),   QStringLiteral("double"),       QStringLiteral("varchar(255)"),
            QStringLiteral("char(36)"),        QStringLiteral("text"),         QStringLiteral("mediumtext"),
            QStringLiteral("longtext"),        QStringLiteral("date"),         QStringLiteral("datetime"),
            QStringLiteral("timestamp"),       QStringLiteral("time"),         QStringLiteral("json"),
            QStringLiteral("blob"),            QStringLiteral("longblob"),     QStringLiteral("binary(16)"),
            QStringLiteral("varbinary(255)"),  QStringLiteral("enum('a','b')")};
}

QString columnCharsetsQuery(const QString &database, const QString &table)
{
    return QStringLiteral("SELECT COLUMN_NAME, CHARACTER_SET_NAME, COLLATION_NAME FROM information_schema.COLUMNS "
                          "WHERE TABLE_SCHEMA = %1 AND TABLE_NAME = %2;")
        .arg(SqlText::literal(database), SqlText::literal(table));
}

void applyColumnCharsets(TableStructure *structure, const QList<QVector<QVariant>> &rows)
{
    for (const QVector<QVariant> &row : rows) {
        const int i = indexOfName(structure->columns, row.value(0).toString());
        if (i < 0 || !structure->columns.at(i).isTextType())
            continue;
        structure->columns[i].charset = row.value(1).toString();
        structure->columns[i].collation = row.value(2).toString();
    }
}

} // namespace TableStructureSql
