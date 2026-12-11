#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

// A table's columns and indexes as data, read from SHOW CREATE TABLE, plus the staged
// (uncommitted) version of them and the ALTER TABLE that turns one into the other.

struct ColumnDefault {
    enum class Kind { None, Null, Literal, Expression };
    Kind kind = Kind::None;
    QString text;  // Literal: the value itself. Expression: SQL emitted verbatim, e.g. CURRENT_TIMESTAMP or (uuid()).

    // What the user types in the default cell: empty = no default, NULL, 'quoted' or bare
    // text = literal, (…) / CURRENT_TIMESTAMP / TRUE / b'01' = expression.
    static ColumnDefault fromUserText(const QString &text);
    QString userText() const;  // fromUserText(userText()) == *this

    bool operator==(const ColumnDefault &o) const { return kind == o.kind && text == o.text; }
    bool operator!=(const ColumnDefault &o) const { return !(*this == o); }
};

struct ColumnDef {
    QString name;
    QString type;  // lower case as the server prints it, without unsigned / zerofill: bigint, varchar(50)
    bool isUnsigned = false;
    bool zerofill = false;
    QString charset;    // empty: not stated, the server picks the table's (or the collation's)
    QString collation;  // empty: not stated, the server picks the character set's default
    bool nullable = true;
    ColumnDefault defaultValue;
    QString onUpdate;             // CURRENT_TIMESTAMP(3); empty for none
    bool autoIncrement = false;
    QString generatedExpression;  // with its parentheses; empty for a regular column
    bool generatedStored = false;
    bool invisible = false;
    QString comment;
    QString otherAttributes;      // attributes MAGE does not model (SRID, COLUMN_FORMAT, …), kept verbatim

    bool isGenerated() const { return !generatedExpression.isEmpty(); }
    bool supportsUnsigned() const;
    bool isTextType() const;  // may carry CHARACTER SET / COLLATE
    QString typeText() const;  // "bigint unsigned"; assign the user's text to `type` and normalize to set it
    // auto_increment / on update … / GENERATED … / INVISIBLE / other attributes, as the grid shows them.
    QString extraText() const;
    // Only auto_increment and on update are editable as text; the rest must survive untouched.
    bool extraIsEditable() const { return !isGenerated() && !invisible && otherAttributes.isEmpty(); }
    void setExtraText(const QString &text);

    bool operator==(const ColumnDef &o) const;
    bool operator!=(const ColumnDef &o) const { return !(*this == o); }
};

struct IndexColumn {
    QString name;        // empty for a functional key part
    int prefixLength = 0;
    bool descending = false;
    QString expression;  // functional key part with its parentheses

    bool operator==(const IndexColumn &o) const
    {
        return name == o.name && prefixLength == o.prefixLength && descending == o.descending
               && expression == o.expression;
    }
};

struct IndexDef {
    enum class Kind { Primary, Unique, Index, Fulltext, Spatial };
    QString name;  // "PRIMARY" for the primary key
    Kind kind = Kind::Index;
    QList<IndexColumn> columns;
    QString options;  // USING BTREE, COMMENT '…', INVISIBLE, WITH PARSER …; kept verbatim

    static QString kindName(Kind kind);  // PRIMARY, UNIQUE, INDEX, FULLTEXT, SPATIAL
    QString columnsText() const;         // `a`(10) DESC, `b` — for display

    bool operator==(const IndexDef &o) const
    {
        return name == o.name && kind == o.kind && columns == o.columns && options == o.options;
    }
    bool operator!=(const IndexDef &o) const { return !(*this == o); }
};

struct ForeignKeyDef {
    QString name;
    QStringList columns;
    QString references;  // `t` (`id`) ON DELETE CASCADE
};

struct TableStructure {
    QList<ColumnDef> columns;
    QList<IndexDef> indexes;
    QList<ForeignKeyDef> foreignKeys;  // shown, not edited

    QStringList primaryKey() const;
};

// originalName ties a staged entry to the entry it came from; empty for a new one.
struct StagedColumn {
    QString originalName;
    ColumnDef def;
    bool dropped = false;

    bool operator==(const StagedColumn &o) const
    {
        return originalName == o.originalName && def == o.def && dropped == o.dropped;
    }
};

struct StagedIndex {
    QString originalName;
    IndexDef def;
    bool dropped = false;

    bool operator==(const StagedIndex &o) const
    {
        return originalName == o.originalName && def == o.def && dropped == o.dropped;
    }
};

// List order is the wanted column order; dropped entries keep their place for display.
struct StagedStructure {
    QList<StagedColumn> columns;
    QList<StagedIndex> indexes;

    static StagedStructure from(const TableStructure &structure);
    // Sets the column's name; index key parts that named the column follow it.
    void renameColumn(int column, const QString &name);
    // The structure the table has once the staged edits are applied.
    TableStructure result() const;

    bool operator==(const StagedStructure &o) const { return columns == o.columns && indexes == o.indexes; }
};

enum class EditState { Clean, Modified, Inserted, Deleted };

// Everything derived from (original, staged). States are computed, never stored, so an
// edit that is changed back is clean again by construction.
struct StructureChanges {
    QList<EditState> columns;   // one per staged column
    QList<bool> columnMoved;    // the column's ALTER clause carries FIRST / AFTER
    QList<EditState> indexes;   // one per staged index
    // Staged indexes without the columns being dropped; MySQL removes those from indexes
    // implicitly, the generated SQL does it explicitly.
    QList<IndexDef> effectiveIndexes;
    QStringList clauses;        // ALTER TABLE clauses in execution order
    QStringList droppedColumns;  // what the ALTER removes for good
    QStringList droppedIndexes;

    int pendingCount() const;
};

namespace TableStructureSql {

// Parses the text SHOW CREATE TABLE returns. False (with *error set) when it is not a table.
bool parseCreateTable(const QString &ddl, TableStructure *out, QString *error = nullptr);

// Canonical form: type upper-cased, flags that the type cannot carry cleared, "no default"
// and DEFAULT NULL unified. parseCreateTable returns normalized columns.
ColumnDef normalized(ColumnDef column);

QString columnDefinition(const ColumnDef &column);  // `name` TYPE … COMMENT '…'
QString indexDefinition(const IndexDef &index);      // UNIQUE INDEX `name` (`a`, `b`(10))

StructureChanges changes(const TableStructure &original, const StagedStructure &staged);
// One ALTER TABLE for all staged edits; empty when nothing changes.
QString alterTable(const QString &database, const QString &table, const TableStructure &original,
                   const StagedStructure &staged);

// Types offered when editing a column's type.
QStringList typeSuggestions();

// SHOW CREATE TABLE leaves out a column's character set and collation when they equal the
// table's. This query and applyColumnCharsets fill them in so every text column states both.
QString columnCharsetsQuery(const QString &database, const QString &table);
void applyColumnCharsets(TableStructure *structure, const QList<QVector<QVariant>> &rows);

} // namespace TableStructureSql
