#pragma once

#include "core/RowFormat.h"
#include "core/TableStructure.h"

#include <QObject>

class QAbstractItemModel;

// A table's structure with pending (uncommitted) edits: the 構造 and インデックス grids
// are two views of one StagedStructure, so a column rename is seen by its indexes at once.
//
// Rows use TableEditModel's roles (RowStateRole, CellDirtyRole, CellKindRole), which makes
// them paint like pending data rows. Every edit operation is one undo step.
class StructureEditModel : public QObject {
    Q_OBJECT
public:
    enum ColumnField { Position, Name, Type, Charset, Collation, Nullable, Default, Extra, Comment, ForeignKey,
                       ColumnFieldCount };
    enum IndexField { IndexName, IndexType, IndexColumns, IndexOptions, IndexFieldCount };
    enum Roles {
        ChoicesRole = Qt::UserRole + 50,  // QStringList offered by the cell's editor
        ChoicesStrictRole,                // bool: only the offered values are valid
    };

    explicit StructureEditModel(QObject *parent = nullptr);

    // editable == false shows the structure without accepting edits (views).
    void setStructure(const TableRef &table, const TableStructure &structure, bool editable = true);
    void setCharsets(const QStringList &charsets, const QStringList &collations);

    const TableRef &table() const { return m_table; }
    bool isEditable() const { return m_editable; }
    const TableStructure &original() const { return m_original; }
    const StagedStructure &staged() const { return m_staged; }
    const StructureChanges &changes() const { return m_changes; }

    QAbstractItemModel *columnsModel() const;
    // One row per index, then one read-only row per foreign key.
    QAbstractItemModel *indexesModel() const;
    bool isIndexRow(int row) const { return row >= 0 && row < m_staged.indexes.size(); }

    bool hasChanges() const { return !m_changes.clauses.isEmpty(); }
    int pendingCount() const { return m_changes.pendingCount(); }
    QString alterSql() const;
    void discardChanges();

    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    void undo();
    void redo();

    // afterRow < 0 appends. Returns the new row.
    int addColumn(int afterRow = -1);
    // A staged copy of the column right below it, named name_copy; -1 when it cannot be copied.
    int duplicateColumn(int row);
    // A dropped new column disappears; a dropped existing one stays, struck out, until commit.
    void setColumnsDropped(const QList<int> &rows, bool dropped);
    // Returns the row's position afterwards (unchanged when it cannot move).
    int moveColumn(int row, int delta);
    void setColumn(int row, const ColumnDef &def);
    void setColumnDefault(int row, const ColumnDefault &value);

    int addIndex(const IndexDef &def);
    void setIndex(int row, const IndexDef &def);
    void setIndexesDropped(const QList<int> &rows, bool dropped);

    // Names of the columns that exist after the staged edits, in order.
    QStringList columnNames() const;

signals:
    void changesChanged(bool hasChanges);
    void changed();  // staged content, row states or undo availability

private:
    class ColumnsModel;
    class IndexesModel;

    void apply(const StagedStructure &next);
    void replace(const StagedStructure &next);
    void restore(QList<StagedStructure> &from, QList<StagedStructure> &to);

    TableRef m_table;
    bool m_editable = false;
    TableStructure m_original;
    StagedStructure m_staged;
    StructureChanges m_changes;
    QStringList m_charsets;
    QStringList m_collations;
    // Undo is a list of earlier staged structures; states are derived from the structure,
    // so restoring one cannot leave them out of step.
    QList<StagedStructure> m_undo;
    QList<StagedStructure> m_redo;
    ColumnsModel *m_columns;
    IndexesModel *m_indexes;
};
