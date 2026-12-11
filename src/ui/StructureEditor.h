#pragma once

#include <QObject>
#include <QStringList>
#include <functional>

class QAbstractItemModel;
class QPoint;
class QSortFilterProxyModel;
class QTableView;
class StructureEditModel;
class WorkspaceContext;

// The 構造 and インデックス sub-tabs of a table tab: loads the table's structure, stages
// edits made in the grid and commits them as one ALTER TABLE. TableTab owns the view and
// decides which of the two grids it shows; this class acts on whichever is showing.
class StructureEditor : public QObject {
    Q_OBJECT
public:
    StructureEditor(WorkspaceContext *ctx, const QString &database, const QString &table, QTableView *view,
                    QObject *parent = nullptr);

    QAbstractItemModel *columnsGrid() const;
    QAbstractItemModel *indexesGrid() const;
    void setColumnFilter(const QString &text);
    void setIndexFilter(const QString &text);
    int columnCount() const;  // unfiltered
    int indexCount() const;

    // Reads the structure from the server. Staged edits are dropped.
    void load();

    bool hasPendingChanges() const;
    int pendingCount() const;
    QString pendingSql() const;
    void discardChanges();
    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();

    // Asks before a commit that drops columns or indexes. True when the commit may run.
    bool confirmCommit();
    // Runs the ALTER TABLE. On an error the server's message is shown and the edits stay staged.
    void commit(const std::function<void(bool ok)> &done);

    void addColumn();
    void addIndex();
    void editIndex(int gridRow);
    void deleteSelected();
    void moveSelected(int delta);
    bool canMoveSelected(int delta) const;
    void showContextMenu(const QPoint &pos);

signals:
    void pendingChangesChanged(bool hasChanges);
    void changed();  // content, pending count or undo availability

private:
    bool showsColumns() const;
    QList<int> selectedSourceRows() const;
    void selectSourceRow(int row, int column);
    void setSelectedDropped(bool dropped);
    void copySelected(int column, bool wholeRow);
    void loadReadOnlyColumns(quint64 request);
    void loadCharsetLists();
    void openIndexDialog(int sourceRow);

    WorkspaceContext *m_ctx;
    const QString m_database;
    const QString m_table;
    QTableView *m_view;
    StructureEditModel *m_model;
    QSortFilterProxyModel *m_columns;
    QSortFilterProxyModel *m_indexes;
    // Bumped on every load; a callback whose id is stale is dropped.
    quint64 m_request = 0;
    bool m_charsetsRequested = false;
    bool m_committing = false;
};
