#include "core/StructureEditModel.h"

#include "core/TableEditModel.h"

#include <QAbstractTableModel>
#include <algorithm>

namespace {

int rowStateRoleValue(EditState state)
{
    switch (state) {
    case EditState::Clean: return int(TableEditModel::RowState::Clean);
    case EditState::Modified: return int(TableEditModel::RowState::Modified);
    case EditState::Inserted: return int(TableEditModel::RowState::Inserted);
    case EditState::Deleted: return int(TableEditModel::RowState::Deleted);
    }
    return int(TableEditModel::RowState::Clean);
}

const ColumnDef *originalColumn(const TableStructure &original, const StagedColumn &column)
{
    for (const ColumnDef &c : original.columns)
        if (!column.originalName.isEmpty() && c.name == column.originalName)
            return &c;
    return nullptr;
}

const IndexDef *originalIndex(const TableStructure &original, const StagedIndex &index)
{
    for (const IndexDef &i : original.indexes)
        if (!index.originalName.isEmpty() && i.name == index.originalName)
            return &i;
    return nullptr;
}

QString charsetOfCollation(const QString &collation)
{
    return collation.section('_', 0, 0);
}

QString columnText(const ColumnDef &c, int field)
{
    switch (field) {
    case StructureEditModel::Name: return c.name;
    case StructureEditModel::Type: return c.typeText();
    case StructureEditModel::Charset: return c.charset;
    case StructureEditModel::Collation: return c.collation;
    case StructureEditModel::Nullable: return c.nullable ? QStringLiteral("YES") : QStringLiteral("NO");
    case StructureEditModel::Default: return c.defaultValue.userText();
    case StructureEditModel::Extra: return c.extraText();
    case StructureEditModel::Comment: return c.comment;
    default: return {};
    }
}

// `quoted` is false where the grid is read-only (not MySQL): the backticks are MySQL
// syntax and would only be noise next to a SQL Server or PostgreSQL index.
QString indexText(const IndexDef &index, int field, bool quoted = true)
{
    switch (field) {
    case StructureEditModel::IndexName: return index.name;
    case StructureEditModel::IndexType: return IndexDef::kindName(index.kind);
    case StructureEditModel::IndexColumns: {
        if (quoted)
            return index.columnsText();
        QStringList names;
        for (const IndexColumn &c : index.columns)
            names << (c.name.isEmpty() ? c.expression : c.name) + (c.descending ? QStringLiteral(" DESC") : QString());
        return names.join(QStringLiteral(", "));
    }
    case StructureEditModel::IndexOptions: return index.options;
    default: return {};
    }
}

} // namespace

class StructureEditModel::ColumnsModel : public QAbstractTableModel {
public:
    explicit ColumnsModel(StructureEditModel *owner) : QAbstractTableModel(owner), m(owner) {}

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(m->m_staged.columns.size());
    }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : ColumnFieldCount; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        static const char *const names[ColumnFieldCount] = {"#",           "column_name", "data_type", "character_set",
                                                            "collation",   "is_nullable", "default",   "extra",
                                                            "comment",     "foreign_key"};
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= ColumnFieldCount)
            return {};
        return QString::fromLatin1(names[section]);
    }

    bool isNullCell(const ColumnDef &c, int field) const
    {
        switch (field) {
        case Charset:
        case Collation: return !c.isTextType();
        case Default: return c.defaultValue.kind == ColumnDefault::Kind::Null;
        default: return false;
        }
    }

    QString foreignKeyText(const StagedColumn &column) const
    {
        QStringList parts;
        for (const ForeignKeyDef &key : m->m_original.foreignKeys)
            if (!column.originalName.isEmpty() && key.columns.contains(column.originalName))
                parts << key.references;
        return parts.join(QStringLiteral("; "));
    }

    QStringList choices(const ColumnDef &c, int field) const
    {
        switch (field) {
        case Type: return TableStructureSql::typeSuggestions();
        case Charset: return m->m_charsets;
        case Collation: {
            if (c.charset.isEmpty())
                return m->m_collations;
            QStringList matching;
            for (const QString &collation : m->m_collations)
                if (charsetOfCollation(collation) == c.charset)
                    matching << collation;
            return matching;
        }
        case Nullable: return {QStringLiteral("YES"), QStringLiteral("NO")};
        case Default:
            return {QStringLiteral("NULL"), QStringLiteral("''"), QStringLiteral("0"), QStringLiteral("CURRENT_TIMESTAMP")};
        case Extra:
            return {QString(), QStringLiteral("auto_increment"), QStringLiteral("on update CURRENT_TIMESTAMP")};
        default: return {};
        }
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        const StagedColumn &column = m->m_staged.columns.at(index.row());
        const ColumnDef &c = column.def;
        const int field = index.column();
        switch (role) {
        case Qt::DisplayRole:
            if (field == Position)
                return index.row() + 1;
            if (field == ForeignKey)
                return foreignKeyText(column);
            return isNullCell(c, field) ? QStringLiteral("NULL") : columnText(c, field);
        case Qt::EditRole:
            return columnText(c, field);
        case Qt::TextAlignmentRole:
            return field == Position ? int(Qt::AlignRight | Qt::AlignVCenter) : int(Qt::AlignLeft | Qt::AlignVCenter);
        case TableEditModel::RowStateRole:
            return rowStateRoleValue(m->m_changes.columns.at(index.row()));
        case TableEditModel::CellKindRole:
            return isNullCell(c, field) ? int(TableEditModel::Cell::Kind::Null) : int(TableEditModel::Cell::Kind::Value);
        case TableEditModel::CellDirtyRole: {
            const ColumnDef *before = originalColumn(m->m_original, column);
            if (!before || column.dropped)
                return false;
            return field == Position ? m->m_changes.columnMoved.at(index.row())
                                     : columnText(c, field) != columnText(*before, field)
                                           || isNullCell(c, field) != isNullCell(*before, field);
        }
        case ChoicesRole:
            return choices(c, field);
        case ChoicesStrictRole:
            return field == Nullable;
        default:
            return {};
        }
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        if (!index.isValid())
            return Qt::NoItemFlags;
        const StagedColumn &column = m->m_staged.columns.at(index.row());
        const ColumnDef &c = column.def;
        bool editable = m->m_editable && !column.dropped;
        switch (index.column()) {
        case Position:
        case ForeignKey: editable = false; break;
        case Charset:
        case Collation: editable = editable && c.isTextType(); break;
        case Nullable: editable = editable && !c.autoIncrement; break;
        case Default: editable = editable && !c.isGenerated() && !c.autoIncrement; break;
        case Extra: editable = editable && c.extraIsEditable(); break;
        default: break;
        }
        return Qt::ItemIsSelectable | Qt::ItemIsEnabled | (editable ? Qt::ItemIsEditable : Qt::NoItemFlags);
    }

    bool setData(const QModelIndex &index, const QVariant &value, int role) override
    {
        if (role != Qt::EditRole || !(flags(index) & Qt::ItemIsEditable))
            return false;
        const QString text = value.toString().trimmed();
        ColumnDef c = m->m_staged.columns.at(index.row()).def;
        switch (index.column()) {
        case Name:
            if (text.isEmpty())
                return false;
            c.name = text;
            break;
        case Type:
            if (text.isEmpty())
                return false;
            c.type = text;
            c.isUnsigned = c.zerofill = false;
            break;
        case Charset:
            if (text != c.charset)
                c.collation.clear();
            c.charset = text;
            break;
        case Collation:
            c.collation = text;
            if (!text.isEmpty())
                c.charset = charsetOfCollation(text);
            break;
        case Nullable:
            c.nullable = text.compare(QLatin1String("NO"), Qt::CaseInsensitive) != 0;
            break;
        case Default:
            c.defaultValue = ColumnDefault::fromUserText(text);
            break;
        case Extra:
            c.setExtraText(text);
            break;
        case Comment:
            c.comment = value.toString();
            break;
        default:
            return false;
        }
        m->setColumn(index.row(), c);
        return true;
    }

    void refresh(int rowsBefore)
    {
        if (rowsBefore != rowCount()) {
            beginResetModel();
            endResetModel();
        } else if (rowsBefore > 0) {
            emit dataChanged(index(0, 0), index(rowsBefore - 1, ColumnFieldCount - 1));
        }
    }

    using QAbstractTableModel::beginResetModel;
    using QAbstractTableModel::endResetModel;

private:
    StructureEditModel *m;
};

class StructureEditModel::IndexesModel : public QAbstractTableModel {
public:
    explicit IndexesModel(StructureEditModel *owner) : QAbstractTableModel(owner), m(owner) {}

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(m->m_staged.indexes.size() + m->m_original.foreignKeys.size());
    }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : IndexFieldCount; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        static const char *const names[IndexFieldCount] = {"index_name", "index_type", "column_name", "options"};
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= IndexFieldCount)
            return {};
        return QString::fromLatin1(names[section]);
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        const int row = index.row();
        if (!m->isIndexRow(row)) {
            const ForeignKeyDef &key = m->m_original.foreignKeys.at(row - m->m_staged.indexes.size());
            if (role != Qt::DisplayRole)
                return {};
            switch (index.column()) {
            case IndexName: return key.name;
            case IndexType: return QStringLiteral("FOREIGN KEY");
            case IndexColumns: return key.columns.join(QStringLiteral(", "));
            default: return QStringLiteral("REFERENCES ") + key.references;
            }
        }
        const StagedIndex &staged = m->m_staged.indexes.at(row);
        const EditState state = m->m_changes.indexes.at(row);
        // A dropped index keeps showing what is being dropped.
        const IndexDef &shown = state == EditState::Deleted ? staged.def : m->m_changes.effectiveIndexes.at(row);
        switch (role) {
        case Qt::DisplayRole:
            return indexText(shown, index.column(), m->m_editable);
        case TableEditModel::RowStateRole:
            return rowStateRoleValue(state);
        case TableEditModel::CellDirtyRole: {
            const IndexDef *before = originalIndex(m->m_original, staged);
            return before && state == EditState::Modified
                   && indexText(shown, index.column(), m->m_editable) != indexText(*before, index.column(), m->m_editable);
        }
        default:
            return {};
        }
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        return index.isValid() ? Qt::ItemIsSelectable | Qt::ItemIsEnabled : Qt::NoItemFlags;
    }

    void refresh(int rowsBefore)
    {
        if (rowsBefore != rowCount()) {
            beginResetModel();
            endResetModel();
        } else if (rowsBefore > 0) {
            emit dataChanged(index(0, 0), index(rowsBefore - 1, IndexFieldCount - 1));
        }
    }

private:
    StructureEditModel *m;
};

StructureEditModel::StructureEditModel(QObject *parent)
    : QObject(parent), m_columns(new ColumnsModel(this)), m_indexes(new IndexesModel(this))
{
}

QAbstractItemModel *StructureEditModel::columnsModel() const
{
    return m_columns;
}

QAbstractItemModel *StructureEditModel::indexesModel() const
{
    return m_indexes;
}

void StructureEditModel::setStructure(const TableRef &table, const TableStructure &structure, bool editable)
{
    m_table = table;
    m_editable = editable;
    // Foreign keys are rows of the index grid, so the row count can change with the original.
    const int indexRows = m_indexes->rowCount();
    m_original = structure;
    m_undo.clear();
    m_redo.clear();
    const int columnRows = m_columns->rowCount();
    const bool before = hasChanges();
    m_staged = StagedStructure::from(structure);
    m_changes = TableStructureSql::changes(m_original, m_staged);
    if (!editable) {
        // Nothing can be edited here, so nothing is pending. Without this, columns read
        // from a database whose definitions are not normalized (anything but MySQL) differ
        // from their own normalized copy and show up as changes nobody made.
        m_changes.columns.fill(EditState::Clean);
        m_changes.columnMoved.fill(false);
        m_changes.indexes.fill(EditState::Clean);
        m_changes.clauses.clear();
        m_changes.droppedColumns.clear();
        m_changes.droppedIndexes.clear();
    }
    m_columns->refresh(columnRows);
    m_indexes->refresh(indexRows);
    if (before != hasChanges())
        emit changesChanged(hasChanges());
    emit changed();
}

void StructureEditModel::setCharsets(const QStringList &charsets, const QStringList &collations)
{
    m_charsets = charsets;
    m_collations = collations;
}

QString StructureEditModel::alterSql() const
{
    return TableStructureSql::alterTable(m_table.database, m_table.table, m_original, m_staged);
}

void StructureEditModel::replace(const StagedStructure &next)
{
    const bool before = hasChanges();
    const int columnRows = m_columns->rowCount();
    const int indexRows = m_indexes->rowCount();
    m_staged = next;
    m_changes = TableStructureSql::changes(m_original, m_staged);
    m_columns->refresh(columnRows);
    m_indexes->refresh(indexRows);
    if (before != hasChanges())
        emit changesChanged(hasChanges());
    emit changed();
}

void StructureEditModel::apply(const StagedStructure &next)
{
    if (!m_editable || next == m_staged)
        return;
    m_undo << m_staged;
    m_redo.clear();
    replace(next);
}

void StructureEditModel::restore(QList<StagedStructure> &from, QList<StagedStructure> &to)
{
    if (from.isEmpty())
        return;
    to << m_staged;
    replace(from.takeLast());
}

void StructureEditModel::undo()
{
    restore(m_undo, m_redo);
}

void StructureEditModel::redo()
{
    restore(m_redo, m_undo);
}

void StructureEditModel::discardChanges()
{
    m_undo.clear();
    m_redo.clear();
    replace(StagedStructure::from(m_original));
}

QStringList StructureEditModel::columnNames() const
{
    QStringList names;
    for (const StagedColumn &c : m_staged.columns)
        if (!c.dropped)
            names << c.def.name;
    return names;
}

int StructureEditModel::addColumn(int afterRow)
{
    if (!m_editable)
        return -1;
    QStringList taken;
    for (const StagedColumn &c : m_staged.columns)
        taken << c.def.name;
    ColumnDef def;
    def.name = QStringLiteral("new_column");
    for (int n = 2; taken.contains(def.name, Qt::CaseInsensitive); ++n)
        def.name = QStringLiteral("new_column_%1").arg(n);
    def.type = QStringLiteral("varchar(255)");
    StagedStructure next = m_staged;
    const int at = afterRow < 0 || afterRow >= next.columns.size() ? int(next.columns.size()) : afterRow + 1;
    next.columns.insert(at, StagedColumn{QString(), TableStructureSql::normalized(def), false});
    apply(next);
    return at;
}

int StructureEditModel::duplicateColumn(int row)
{
    if (!m_editable || row < 0 || row >= m_staged.columns.size() || m_staged.columns.at(row).dropped
        || m_staged.columns.at(row).def.isGenerated())
        return -1;
    StagedStructure next = m_staged;
    ColumnDef def = next.columns.at(row).def;
    const QString base = def.name + QStringLiteral("_copy");
    def.name = base;
    for (int n = 2; columnNames().contains(def.name, Qt::CaseInsensitive); ++n)
        def.name = base + QStringLiteral("_%1").arg(n);
    def.autoIncrement = false;  // a table has one
    next.columns.insert(row + 1, StagedColumn{QString(), def, false});
    apply(next);
    return row + 1;
}

void StructureEditModel::setColumnsDropped(const QList<int> &rows, bool dropped)
{
    StagedStructure next = m_staged;
    QList<int> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    for (int row : sorted) {
        if (row < 0 || row >= next.columns.size())
            continue;
        if (dropped && next.columns.at(row).originalName.isEmpty())
            next.columns.removeAt(row);
        else
            next.columns[row].dropped = dropped;
    }
    apply(next);
}

int StructureEditModel::moveColumn(int row, int delta)
{
    const int to = row + delta;
    if (!m_editable || row < 0 || row >= m_staged.columns.size() || to < 0 || to >= m_staged.columns.size())
        return row;
    StagedStructure next = m_staged;
    next.columns.move(row, to);
    apply(next);
    return to;
}

void StructureEditModel::setColumn(int row, const ColumnDef &def)
{
    if (row < 0 || row >= m_staged.columns.size() || m_staged.columns.at(row).dropped)
        return;
    const ColumnDef normalized = TableStructureSql::normalized(def);
    StagedStructure next = m_staged;
    next.renameColumn(row, normalized.name);
    next.columns[row].def = normalized;
    apply(next);
}

void StructureEditModel::setColumnDefault(int row, const ColumnDefault &value)
{
    if (row < 0 || row >= m_staged.columns.size())
        return;
    ColumnDef def = m_staged.columns.at(row).def;
    def.defaultValue = value;
    setColumn(row, def);
}

int StructureEditModel::addIndex(const IndexDef &def)
{
    if (!m_editable)
        return -1;
    StagedStructure next = m_staged;
    next.indexes << StagedIndex{QString(), def, false};
    apply(next);
    return int(next.indexes.size()) - 1;
}

void StructureEditModel::setIndex(int row, const IndexDef &def)
{
    if (!isIndexRow(row))
        return;
    StagedStructure next = m_staged;
    next.indexes[row].def = def;
    next.indexes[row].dropped = false;
    apply(next);
}

void StructureEditModel::setIndexesDropped(const QList<int> &rows, bool dropped)
{
    StagedStructure next = m_staged;
    QList<int> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    for (int row : sorted) {
        if (!isIndexRow(row))
            continue;
        if (dropped && next.indexes.at(row).originalName.isEmpty())
            next.indexes.removeAt(row);
        else
            next.indexes[row].dropped = dropped;
    }
    apply(next);
}
