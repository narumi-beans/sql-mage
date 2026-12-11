#pragma once

#include "core/QueryResult.h"
#include "core/RowFormat.h"

#include <QAbstractTableModel>
#include <QBitArray>

// Table data with pending (uncommitted) edits. SPEC §6.5: duplicate / NULL /
// DEFAULT / add / delete are kept pending until commit.
//
// Each row is a small state machine:
//   Clean    --edit-->   Modified --delete--> Deleted
//   Clean    --delete--> Deleted
//   (new)    Inserted --edit--> Inserted ; Inserted --delete--> (removed)
class TableEditModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum class RowState { Clean, Modified, Inserted, Deleted };

    struct Cell {
        enum class Kind { Null, Value, Default };
        Kind kind = Kind::Null;
        QVariant value;  // Kind::Value only

        static Cell from(const QVariant &v)
        {
            return (!v.isValid() || v.isNull()) ? Cell{Kind::Null, {}} : Cell{Kind::Value, v};
        }
        bool operator==(const Cell &o) const { return kind == o.kind && value == o.value; }
    };

    enum Roles {
        RowStateRole = Qt::UserRole + 1,  // int(RowState)
        CellKindRole,                     // int(Cell::Kind)
        CellDirtyRole,                    // bool
    };

    explicit TableEditModel(QObject *parent = nullptr);

    void setTable(const TableRef &table, const QList<ColumnInfo> &columns, const QList<Row> &rows,
                  const QStringList &keyColumns, int rowOffset);
    void clear();

    const TableRef &table() const { return m_table; }
    const QList<ColumnInfo> &columns() const { return m_columns; }
    QStringList columnNames() const;
    const QStringList &keyColumns() const { return m_keys; }
    int rowOffset() const { return m_offset; }

    RowState rowState(int row) const { return m_rows.at(row).state; }
    Row rowValues(int row) const;  // current values; DEFAULT shows as the string "DEFAULT"

    // Pending edit operations.
    void setCell(int row, int column, const Cell &cell);
    void duplicateRows(const QList<int> &rows);
    int addRow();  // all cells DEFAULT; returns the new row index
    void deleteRows(const QList<int> &rows);

    bool hasChanges() const;
    int pendingCount() const;
    QStringList pendingStatements() const;
    void discardChanges();

    // Every pending edit operation above is one undo step. Loading rows (setTable) and
    // discardChanges() clear the history, so nothing committed can be undone.
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    void undo();
    void redo();

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;

signals:
    void changesChanged(bool hasChanges);
    void undoStateChanged();

private:
    struct EditRow {
        Row original;          // empty for inserted rows
        QVector<Cell> cells;   // current values
        QBitArray dirty;
        RowState state = RowState::Clean;

        bool operator==(const EditRow &o) const
        {
            return state == o.state && cells == o.cells && dirty == o.dirty && original == o.original;
        }
    };
    // Undo is a list of earlier row lists: rows are implicitly shared, so a snapshot costs
    // one list of pointers, and restoring one cannot leave row states out of step.
    using Snapshot = QList<EditRow>;

    template <typename Edit>
    void edit(Edit &&change);
    void restore(QList<Snapshot> &from, QList<Snapshot> &to);
    void clearHistory();

    QString whereForOriginal(const EditRow &row) const;
    QString valueLiteral(int column, const QVariant &value) const;
    QString sqlValue(int column, const Cell &cell) const;
    void notifyChanges(bool before);

    TableRef m_table;
    QList<ColumnInfo> m_columns;
    QStringList m_keys;
    QList<EditRow> m_rows;
    QList<Snapshot> m_undo;
    QList<Snapshot> m_redo;
    int m_offset = 0;
};
