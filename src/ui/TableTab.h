#pragma once

#include "core/Filter.h"
#include "core/RowFormat.h"

#include <QWidget>
#include <QSet>
#include <QStringList>
#include <functional>
#include <optional>

class FilterRowWidget;
class QAbstractItemModel;
class QAction;
class QDialog;
class QModelIndex;
class QPoint;
class StructureEditor;
class TableEditModel;
class WorkspaceContext;
namespace Ui { class TableTab; }

// SPEC §6.5 / §6.6: one center tab showing one table with データ / 構造 / インデックス,
// filter bar, record context menu and pending edits. Row edits and structure edits are
// both pending changes of the tab: one commit, one discard.
class TableTab : public QWidget {
    Q_OBJECT
public:
    enum class Tab { Data, Structure, Indexes };

    // database is fixed for the tab's life: the tab keeps working (fully qualified
    // queries) after a USE in the SQL editor moves the session elsewhere.
    TableTab(WorkspaceContext *ctx, const QString &database, const QString &table, QWidget *parent = nullptr);
    ~TableTab() override;

    QString database() const { return m_database; }
    QString table() const { return m_table; }
    // Only the current tab publishes its row selection to the right pane.
    void setActive(bool active);

    void showStructure() { setTab(Tab::Structure); }
    // Shows the rows where `column` matches. Columns arrive with the first load, so a tab that
    // has not loaded yet applies the filter when it has.
    void filterBy(const QString &column, FilterOp op, const QString &value);

    bool hasPendingChanges() const;
    QStringList pendingStatements() const;
    // Row edits run in one transaction, then the structure's ALTER TABLE (DDL cannot be
    // part of it). Asks first when the ALTER drops a column or an index.
    void commitChanges();
    void discardChanges();

    // Of the sub-tab that is showing: the data grid and the structure have separate histories.
    // Undo and redo are reached through the Edit menu, which owns the keys and finds
    // these by name on the focused widget's ancestors (see EditCommands).
    Q_INVOKABLE bool canUndo() const;
    Q_INVOKABLE bool canRedo() const;

public slots:
    void undo();
    void redo();

signals:
    void pendingChangesChanged(bool hasChanges);
    void undoStateChanged();

private:
    void setupHeader();
    void setupDataTable();
    void setupFooter();
    void setupFilterBar();
    void setupShortcuts();

    bool confirmDiscard();
    void setTab(Tab tab);
    void setTableModel(QAbstractItemModel *model);
    void reloadCurrentTab();
    void withKeys(const std::function<void()> &then);
    void loadData();
    void loadCount();
    void commitStructure(bool dataCommitted);
    void updateRowCount();
    void updateStructureActions();
    void applyHiddenColumns();
    void onSelectionChanged();

    QList<int> selectedRows() const;
    void copyRows(RowFormat format);
    void copyCell(const QModelIndex &index);
    void duplicateSelected();
    void deleteSelected();
    void addRow();
    void setCellKind(const QModelIndex &index, bool toNull);
    void pasteCells(const QModelIndex &index);
    void quickFilter(const QModelIndex &index, FilterOp op);
    void applyPendingFilter();
    void copyColumnValues(int column);
    void showCellValue(const QModelIndex &index);
    void exportPage();
    void showContextMenu(const QPoint &pos);
    void sortByColumn(int section);
    void setSort(const QString &column, Qt::SortOrder order);
    void showHeaderMenu(const QPoint &pos);
    void updateSortIndicator();
    void showColumnsMenu();
    void renameFromHeader();
    void showTriggers();
    void reloadTriggers(QDialog *dialog);
    void showDdl();

    void setFilterBarVisible(bool visible);
    FilterRowWidget *insertFilterRow(int index);
    void removeFilterRow(FilterRowWidget *row);
    void resetFilterRows();
    void deleteFilterRows();
    QList<FilterCondition> filterConditions() const;
    void applyFilters();
    void clearFilters();
    int focusedFilterRow() const;
    void showFilterSql();
    void exportFiltered();
    FilterSql::SelectSpec selectSpec() const;

    Ui::TableTab *ui;
    WorkspaceContext *m_ctx;
    const QString m_database;
    const QString m_table;
    bool m_active = false;
    TableEditModel *m_data = nullptr;
    StructureEditor *m_structureEditor = nullptr;
    QList<FilterRowWidget *> m_filterRows;
    Tab m_tab = Tab::Data;
    int m_offset = 0;
    qint64 m_totalRows = -1;
    int m_pageRows = 0;
    QString m_where;
    // Sorting chosen by clicking a column header; empty column = the key order.
    QString m_sortColumn;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    std::optional<FilterCondition> m_pendingFilter;
    QStringList m_keys;
    bool m_keysLoaded = false;
    QSet<QString> m_hiddenColumns;
    // Bumped on every request; a callback whose id is stale is dropped.
    quint64 m_requestId = 0;
    quint64 m_dataRequest = 0;
    quint64 m_countRequest = 0;
    quint64 m_keysRequest = 0;
    bool m_committing = false;
    QAction *m_copyAction = nullptr;
    QAction *m_duplicateAction = nullptr;
    QAction *m_deleteAction = nullptr;
};
