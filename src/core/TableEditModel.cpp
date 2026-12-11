#include "core/TableEditModel.h"

#include "core/SqlDialect.h"
#include "core/SqlText.h"

#include <QRegularExpression>
#include <algorithm>

TableEditModel::TableEditModel(QObject *parent) : QAbstractTableModel(parent) {}

template <typename Edit>
void TableEditModel::edit(Edit &&change)
{
    const bool before = hasChanges();
    const Snapshot snapshot = m_rows;
    change();
    if (m_rows != snapshot) {
        m_undo << snapshot;
        m_redo.clear();
        emit undoStateChanged();
    }
    notifyChanges(before);
}

void TableEditModel::restore(QList<Snapshot> &from, QList<Snapshot> &to)
{
    if (from.isEmpty())
        return;
    const bool before = hasChanges();
    beginResetModel();
    to << m_rows;
    m_rows = from.takeLast();
    endResetModel();
    notifyChanges(before);
    emit undoStateChanged();
}

void TableEditModel::undo()
{
    restore(m_undo, m_redo);
}

void TableEditModel::redo()
{
    restore(m_redo, m_undo);
}

void TableEditModel::clearHistory()
{
    if (m_undo.isEmpty() && m_redo.isEmpty())
        return;
    m_undo.clear();
    m_redo.clear();
    emit undoStateChanged();
}

void TableEditModel::setTable(const TableRef &table, const QList<ColumnInfo> &columns, const QList<Row> &rows,
                              const QStringList &keyColumns, int rowOffset)
{
    const bool before = hasChanges();
    beginResetModel();
    m_table = table;
    m_columns = columns;
    m_keys = keyColumns;
    m_offset = rowOffset;
    m_rows.clear();
    m_rows.reserve(rows.size());
    for (const Row &r : rows) {
        EditRow e;
        e.original = r;
        for (const QVariant &v : r)
            e.cells << Cell::from(v);
        e.dirty = QBitArray(columns.size());
        m_rows << e;
    }
    endResetModel();
    clearHistory();
    notifyChanges(before);
}

void TableEditModel::clear()
{
    setTable({}, {}, {}, {}, 0);
}

QStringList TableEditModel::columnNames() const
{
    QStringList names;
    for (const auto &c : m_columns)
        names << c.name;
    return names;
}

Row TableEditModel::rowValues(int row) const
{
    Row out;
    for (const Cell &c : m_rows.at(row).cells)
        out << (c.kind == Cell::Kind::Value ? c.value
                : c.kind == Cell::Kind::Default ? QVariant(QStringLiteral("DEFAULT"))
                                                : QVariant());
    return out;
}

void TableEditModel::setCell(int row, int column, const Cell &cell)
{
    if (row < 0 || row >= m_rows.size() || column < 0 || column >= m_columns.size())
        return;
    if (m_rows.at(row).state == RowState::Deleted)
        return;
    edit([&] {
        EditRow &r = m_rows[row];
        r.cells[column] = cell;
        if (r.state == RowState::Inserted) {
            r.dirty.setBit(column, true);
        } else {
            r.dirty.setBit(column, !(cell == Cell::from(r.original.value(column))));
            r.state = r.dirty.count(true) > 0 ? RowState::Modified : RowState::Clean;
        }
        emit dataChanged(index(row, 0), index(row, m_columns.size() - 1));
    });
}

void TableEditModel::duplicateRows(const QList<int> &rows)
{
    edit([&] {
        QList<int> sorted = rows;
        std::sort(sorted.begin(), sorted.end());
        for (int src : sorted) {
            if (src < 0 || src >= m_rows.size())
                continue;
            EditRow copy;
            copy.cells = m_rows.at(src).cells;
            // Generated keys must not be copied verbatim or the INSERT collides.
            // Other key values are kept so the user can see and change them before commit.
            for (int c = 0; c < m_columns.size(); ++c)
                if (m_columns[c].autoIncrement)
                    copy.cells[c] = Cell{Cell::Kind::Default, {}};
            copy.dirty = QBitArray(m_columns.size(), true);
            copy.state = RowState::Inserted;
            const int at = m_rows.size();
            beginInsertRows({}, at, at);
            m_rows << copy;
            endInsertRows();
        }
    });
}

int TableEditModel::addRow()
{
    const int at = m_rows.size();
    edit([&] {
        EditRow r;
        r.cells = QVector<Cell>(m_columns.size(), Cell{Cell::Kind::Default, {}});
        r.dirty = QBitArray(m_columns.size(), true);
        r.state = RowState::Inserted;
        beginInsertRows({}, at, at);
        m_rows << r;
        endInsertRows();
    });
    return at;
}

void TableEditModel::deleteRows(const QList<int> &rows)
{
    edit([&] {
        QList<int> sorted = rows;
        std::sort(sorted.begin(), sorted.end(), std::greater<int>());
        for (int r : sorted) {
            if (r < 0 || r >= m_rows.size())
                continue;
            if (m_rows[r].state == RowState::Inserted) {
                beginRemoveRows({}, r, r);
                m_rows.removeAt(r);
                endRemoveRows();
            } else {
                m_rows[r].state = RowState::Deleted;
                emit dataChanged(index(r, 0), index(r, m_columns.size() - 1));
            }
        }
    });
}

bool TableEditModel::hasChanges() const
{
    return pendingCount() > 0;
}

int TableEditModel::pendingCount() const
{
    return int(std::count_if(m_rows.begin(), m_rows.end(),
                             [](const EditRow &r) { return r.state != RowState::Clean; }));
}

QString TableEditModel::valueLiteral(int column, const QVariant &value) const
{
    // A number in a numeric column is written bare (`id` = 19), so that the server compares
    // numbers and can use the index as it is, as other clients do.
    static const QRegularExpression number(QStringLiteral("^-?(\\d+(\\.\\d*)?|\\.\\d+)([eE][-+]?\\d+)?$"));
    if (m_columns.value(column).numeric && value.typeId() == QMetaType::QString
        && number.match(value.toString()).hasMatch())
        return value.toString();
    return SqlText::literal(value, m_table.type);
}

QString TableEditModel::sqlValue(int column, const Cell &cell) const
{
    switch (cell.kind) {
    case Cell::Kind::Null: return QStringLiteral("NULL");
    case Cell::Kind::Default: return QStringLiteral("DEFAULT");
    case Cell::Kind::Value: return valueLiteral(column, cell.value);
    }
    return {};
}

QString TableEditModel::whereForOriginal(const EditRow &row) const
{
    QStringList parts;
    for (int c = 0; c < m_columns.size(); ++c) {
        const QString &name = m_columns[c].name;
        if (!m_keys.isEmpty() && !m_keys.contains(name))
            continue;
        const QVariant v = row.original.value(c);
        parts << SqlText::quoteIdent(name, m_table.type)
                     + ((!v.isValid() || v.isNull()) ? QStringLiteral(" IS NULL") : " = " + valueLiteral(c, v));
    }
    return parts.join(QLatin1String(" AND "));
}

QStringList TableEditModel::pendingStatements() const
{
    const DbType type = m_table.type;
    const QString target = SqlText::qualified(m_table.database, m_table.table, type);
    // A primary key matches one row. Without one every column is compared, and the condition
    // is narrowed to one row so that an edit to one of several identical rows leaves the others.
    const auto where = [&](const EditRow &r, QString *suffix) {
        const QString condition = whereForOriginal(r);
        if (!m_keys.isEmpty()) {
            suffix->clear();
            return condition;
        }
        return SqlDialect::oneRowWhere(type, target, condition, suffix);
    };
    QStringList deletes, updates, inserts;
    for (const EditRow &r : m_rows) {
        QString suffix;
        switch (r.state) {
        case RowState::Clean:
            break;
        case RowState::Deleted: {
            const QString condition = where(r, &suffix);
            deletes << QStringLiteral("DELETE FROM %1 WHERE %2%3;").arg(target, condition, suffix);
            break;
        }
        case RowState::Modified: {
            QStringList sets;
            for (int c = 0; c < m_columns.size(); ++c)
                if (r.dirty.testBit(c))
                    sets << SqlText::quoteIdent(m_columns[c].name, type) + " = " + sqlValue(c, r.cells[c]);
            const QString condition = where(r, &suffix);
            updates << QStringLiteral("UPDATE %1 SET %2 WHERE %3%4;").arg(target, sets.join(", "), condition, suffix);
            break;
        }
        case RowState::Inserted: {
            QStringList cols, vals;
            for (int c = 0; c < m_columns.size(); ++c) {
                if (r.cells[c].kind == Cell::Kind::Default)
                    continue;
                cols << SqlText::quoteIdent(m_columns[c].name, type);
                vals << sqlValue(c, r.cells[c]);
            }
            // A row of nothing but defaults.
            if (cols.isEmpty()) {
                inserts << SqlDialect::insertDefaults(type, target);
                break;
            }
            inserts << QStringLiteral("INSERT INTO %1 (%2) VALUES (%3);").arg(target, cols.join(", "), vals.join(", "));
            break;
        }
        }
    }
    return deletes + updates + inserts;
}

void TableEditModel::discardChanges()
{
    const bool before = hasChanges();
    beginResetModel();
    m_rows.erase(std::remove_if(m_rows.begin(), m_rows.end(),
                                [](const EditRow &r) { return r.state == RowState::Inserted; }),
                 m_rows.end());
    for (EditRow &r : m_rows) {
        r.cells.clear();
        for (const QVariant &v : r.original)
            r.cells << Cell::from(v);
        r.dirty.fill(false);
        r.state = RowState::Clean;
    }
    endResetModel();
    clearHistory();
    notifyChanges(before);
}

void TableEditModel::notifyChanges(bool before)
{
    const bool now = hasChanges();
    if (before != now)
        emit changesChanged(now);
}

int TableEditModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

int TableEditModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_columns.size());
}

QVariant TableEditModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const EditRow &r = m_rows.at(index.row());
    const Cell &cell = r.cells.at(index.column());
    switch (role) {
    case Qt::DisplayRole: {
        if (cell.kind == Cell::Kind::Null)
            return QStringLiteral("NULL");
        if (cell.kind == Cell::Kind::Default)
            return QStringLiteral("DEFAULT");
        const QString placeholder = RowFormatter::placeholder(cell.value);
        if (!placeholder.isEmpty())
            return placeholder;
        return RowFormatter::displayText(cell.value).left(1000).replace('\n', QChar(0x21B5));
    }
    case Qt::EditRole:
        return cell.kind == Cell::Kind::Value ? RowFormatter::displayText(cell.value) : QString();
    case Qt::TextAlignmentRole:
        return m_columns.at(index.column()).numeric ? int(Qt::AlignRight | Qt::AlignVCenter)
                                                    : int(Qt::AlignLeft | Qt::AlignVCenter);
    case RowStateRole:
        return int(r.state);
    case CellKindRole:
        return int(cell.kind);
    case CellDirtyRole:
        return r.dirty.size() > index.column() && r.dirty.testBit(index.column());
    default:
        return {};
    }
}

bool TableEditModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || !index.isValid())
        return false;
    const Cell &current = m_rows.at(index.row()).cells.at(index.column());
    if (current.kind == Cell::Kind::Value && RowFormatter::displayText(current.value) == value.toString())
        return false;
    if (current.kind != Cell::Kind::Value && value.toString().isEmpty())
        return false;
    setCell(index.row(), index.column(), Cell{Cell::Kind::Value, value.toString()});
    return true;
}

QVariant TableEditModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole)
        return {};
    if (orientation == Qt::Horizontal)
        return section < m_columns.size() ? m_columns.at(section).name : QVariant();
    if (section < m_rows.size() && m_rows.at(section).state == RowState::Inserted)
        return QStringLiteral("+");
    return m_offset + section + 1;
}

Qt::ItemFlags TableEditModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
    const bool binary = m_columns.at(index.column()).binary;
    if (m_rows.at(index.row()).state != RowState::Deleted && !binary)
        f |= Qt::ItemIsEditable;
    return f;
}
