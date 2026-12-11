#pragma once

#include <QList>
#include <QObject>
#include <QPoint>
#include <QPointer>

class QIcon;
class QTabBar;
class QToolButton;
class QWidget;
class SqlEditorTab;
class TableTab;
class WorkspaceContext;
namespace Ui { class MainWindow; }

// The center tab bar (SPEC §6.5 / §6.7): table tabs and query tabs share one
// QTabWidget (workTabs), e.g. `orders ✕ | customers ✕ | クエリ 1 ✕ | ＋`.
class WorkTabs : public QObject {
    Q_OBJECT
public:
    WorkTabs(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent = nullptr);

    // Switches to the tab of this table in the current database, or opens one.
    TableTab *openTable(const QString &table);
    // Non-empty sql: a new query tab. Empty: focus a query tab, creating one if needed.
    void openSql(const QString &sql, int cursor = -1);
    // A new query tab named after the file.
    void openSqlFile(const QString &path, const QString &sql);
    void newQueryTab();
    void closeCurrentTab();

    int count() const;
    TableTab *currentTable() const;
    SqlEditorTab *currentQuery() const;
    QList<TableTab *> tableTabs() const;

    // Closes every table tab, asking once if any has pending edits.
    // Returns false (and closes nothing) when the user cancels.
    bool closeTableTabs();
    // For closing the window: asks once if any table tab has pending edits.
    bool confirmCloseAll();

signals:
    void currentChanged();
    void pendingChangesChanged();  // of any table tab

private:
    int addPage(QWidget *page, const QIcon &icon, const QString &title);
    SqlEditorTab *addQueryTab(const QString &sql, int cursor = -1, const QString &title = {});
    void onTableRenamed(const QString &table, const QString &name, QWidget *origin);
    bool closeTab(int index);  // false when the tab is kept
    void showTabMenu(const QPoint &pos);
    void removePage(QWidget *page);
    bool confirmDiscard(const QList<TableTab *> &tabs, const QString &question);
    void onCurrentChanged();
    void placeAddButton();
    static void focusEditor(SqlEditorTab *tab);
    bool eventFilter(QObject *watched, QEvent *event) override;

    Ui::MainWindow *ui;
    WorkspaceContext *m_ctx;
    QToolButton *m_addButton = nullptr;
    QTabBar *m_tabBar = nullptr;
    QPointer<TableTab> m_activeTable;
    QPointer<SqlEditorTab> m_lastQuery;
    QPointer<SqlEditorTab> m_activeQuery;
    int m_nextQueryNumber = 1;
};
