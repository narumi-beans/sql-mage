#pragma once

#include "core/QueryResult.h"
#include "core/RowFormat.h"

#include <QObject>
#include <QStringList>
#include <functional>

class QMenu;
class QSortFilterProxyModel;
class QStandardItemModel;
class WorkspaceContext;
namespace Ui { class MainWindow; }

// SPEC §6.3: アイテム / クエリ / 履歴 tabs, table list, table context menu.
class LeftPane : public QObject {
    Q_OBJECT
public:
    LeftPane(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent = nullptr);

    void reload();                       // re-reads tables/functions of ctx->database()
    QStringList selectedTables() const;
    QStringList allTables() const;       // tables and views, pinned ones first

    // One CSV or JSON file per table of the current database, written while the rows arrive.
    void exportTablesAsRows(const QStringList &tables, RowFormat format, const QStringList &paths,
                            const ExportOptions &options = {});
    // One .sql file with these tables and views of the current database; none: the whole
    // database with its routines.
    void exportSql(const QStringList &objects, const QString &path);
    // Runs a .sql file against the current database, then reloads the object tree.
    void importSqlFile(const QString &path);
    void importSql(const QString &path = {});  // asks for the file when none is given, then confirms
    void exportDatabase();

private:
    void setupTabs();
    void setupObjectTree();
    void setupQueryLists();
    void showTableMenu(const QPoint &pos);
    void runTableAction(const QString &action, const QStringList &tables);

    void switchTab(int index);
    void rebuildObjects(const QueryResult &routines, const QueryResult &tables);
    void selectTables(const QStringList &names);
    QStringList viewNames() const;
    void reloadSavedQueries();
    void reloadHistory();
    void importTable(const QString &table);
    void addDatabaseActions(QMenu *menu);
    void exportTables(const QStringList &tables);
    void copyCreateStatements(const QStringList &tables);
    void copyScript(const QString &kind, const QStringList &tables);
    void setPinned(const QStringList &tables, bool pinned);
    void showOverview(const QString &table);
    void duplicateTables(const QStringList &tables);
    void renameTable(const QString &table);                        // asks for the new name
    void renameTableTo(const QString &table, const QString &name, QWidget *origin = nullptr);  // refuses a taken name, runs RENAME TABLE
    void runDestructive(const QString &action, const QStringList &tables);
    void runChange(const QStringList &statements, const QStringList &reselect, const std::function<void()> &onOk = {});
    void showNewObjectMenu();

    Ui::MainWindow *ui;
    quint64 m_generation = 0;
    int m_activeTab = 0;
    QString m_searchText[3];
    QStringList m_reselect;  // selection to apply after the next reload (e.g. a renamed table)
    QueryResult m_pendingRoutines;
    WorkspaceContext *m_ctx;
    QStandardItemModel *m_objects = nullptr;
    QSortFilterProxyModel *m_objectsProxy = nullptr;
    QStandardItemModel *m_saved = nullptr;
    QSortFilterProxyModel *m_savedProxy = nullptr;
    QStandardItemModel *m_history = nullptr;
    QSortFilterProxyModel *m_historyProxy = nullptr;
};
