#include "ui/WorkTabs.h"

#include "ui/AppMenu.h"

#include "core/SqlDialect.h"
#include "ui/CodeEditor.h"
#include "ui/SqlEditorTab.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"
#include "ui/WorkspaceContext.h"
#include "ui_MainWindow.h"

#include <QEvent>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QStyle>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>

WorkTabs::WorkTabs(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent) : QObject(parent), ui(ui), m_ctx(ctx)
{
    // query1Page in the .ui is only a design-time sample; real tabs are TableTab / SqlEditorTab.
    ui->workTabs->removeTab(ui->workTabs->indexOf(ui->query1Page));
    delete ui->query1Page;
    ui->query1Page = nullptr;
    ui->workTabs->setIconSize(QSize(12, 12));

    m_tabBar = ui->workTabs->tabBar();
    m_tabBar->setDrawBase(false);
    m_tabBar->installEventFilter(this);
    m_tabBar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabBar, &QTabBar::customContextMenuRequested, this, &WorkTabs::showTabMenu);

    // The mock places ＋ right after the last tab rather than at the far edge.
    m_addButton = new QToolButton(ui->workTabs);
    m_addButton->setObjectName(QStringLiteral("newQueryTabButton"));
    Theme::setIconButton(m_addButton, QStringLiteral("plus"), tr("新しいクエリタブ"));
    m_addButton->setIconSize(QSize(11, 11));
    m_addButton->setStyleSheet(QStringLiteral("QToolButton { min-height: 0; padding: 0; }"));
    m_addButton->setFixedSize(24, 24);
    connect(m_addButton, &QToolButton::clicked, this, [this] { addQueryTab({}); });

    connect(ui->workTabs, &QTabWidget::tabCloseRequested, this, &WorkTabs::closeTab);
    connect(m_ctx, &WorkspaceContext::tableRenamed, this, &WorkTabs::onTableRenamed);
    connect(m_ctx, &WorkspaceContext::tableDropped, this, [this](const QString &table) {
        for (TableTab *tab : tableTabs())
            if (tab->database() == m_ctx->database() && tab->table() == table && !tab->hasPendingChanges())
                removePage(tab);
    });
    connect(ui->workTabs, &QTabWidget::currentChanged, this, &WorkTabs::onCurrentChanged);
    connect(m_tabBar, &QTabBar::tabMoved, this, &WorkTabs::placeAddButton);
    placeAddButton();
}

bool WorkTabs::eventFilter(QObject *watched, QEvent *event)
{
    // Compare against the cached bar: MainWindow deletes `ui` before its widgets, and
    // the bar still sends events while being torn down.
    if (watched != m_tabBar)
        return QObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Move:
    case QEvent::LayoutRequest:
    case QEvent::Show:
    case QEvent::Hide:
        QTimer::singleShot(0, this, &WorkTabs::placeAddButton);
        break;
    case QEvent::MouseButtonRelease: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = m_tabBar->tabAt(mouse->position().toPoint());
            if (index >= 0) {
                closeTab(index);
                return true;
            }
        }
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void WorkTabs::placeAddButton()
{
    QTabBar *bar = ui->workTabs->tabBar();
    const int count = bar->count();
    const QRect barGeometry = bar->geometry();
    int x = barGeometry.left() + 6;
    int height = qMax(barGeometry.height(), m_addButton->height() + 4);
    if (count > 0)
        x = barGeometry.left() + bar->tabRect(count - 1).right() + 4;
    x = qMin(x, ui->workTabs->width() - m_addButton->width() - 2);
    m_addButton->move(x, barGeometry.top() + (height - m_addButton->height()) / 2);
    m_addButton->raise();
    m_addButton->show();
}

int WorkTabs::count() const
{
    return ui->workTabs->count();
}

TableTab *WorkTabs::currentTable() const
{
    return qobject_cast<TableTab *>(ui->workTabs->currentWidget());
}

SqlEditorTab *WorkTabs::currentQuery() const
{
    return qobject_cast<SqlEditorTab *>(ui->workTabs->currentWidget());
}

QList<TableTab *> WorkTabs::tableTabs() const
{
    QList<TableTab *> tabs;
    for (int i = 0; i < ui->workTabs->count(); ++i)
        if (auto *tab = qobject_cast<TableTab *>(ui->workTabs->widget(i)))
            tabs << tab;
    return tabs;
}

int WorkTabs::addPage(QWidget *page, const QIcon &icon, const QString &title)
{
    const int index = ui->workTabs->addTab(page, icon, title);

    QTabBar *bar = ui->workTabs->tabBar();
    auto *close = new QToolButton(bar);
    Theme::setIconButton(close, QStringLiteral("close"), tr("タブを閉じる"));
    close->setIconSize(QSize(8, 8));
    close->setStyleSheet(QStringLiteral("QToolButton { min-height: 0; padding: 0; }"));
    close->setFixedSize(16, 16);
    connect(close, &QToolButton::clicked, this, [this, page] { closeTab(ui->workTabs->indexOf(page)); });
    const auto side =
        QTabBar::ButtonPosition(bar->style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, bar));
    bar->setTabButton(index, side, close);

    ui->workTabs->setCurrentIndex(index);
    placeAddButton();
    return index;
}

// A tab with pending edits is kept: closing it would drop edits nobody confirmed.
void WorkTabs::onTableRenamed(const QString &table, const QString &name, QWidget *origin)
{
    for (TableTab *tab : tableTabs()) {
        if (tab->database() != m_ctx->database() || tab->table() != table || (tab->hasPendingChanges() && tab != origin))
            continue;
        const bool current = tab == currentTable();
        removePage(tab);
        if (current)
            openTable(name);
    }
}

TableTab *WorkTabs::openTable(const QString &table)
{
    if (table.isEmpty())
        return nullptr;
    const QString database = m_ctx->database();
    for (TableTab *tab : tableTabs()) {
        if (tab->database() == database && tab->table() == table) {
            ui->workTabs->setCurrentWidget(tab);
            return tab;
        }
    }
    auto *tab = new TableTab(m_ctx, database, table, ui->workTabs);
    connect(tab, &TableTab::pendingChangesChanged, this, &WorkTabs::pendingChangesChanged);
    connect(tab, &TableTab::undoStateChanged, this, [] { AppMenu::instance().refresh(); });
    const int index = addPage(tab, Theme::icon(QStringLiteral("table")), table);
    ui->workTabs->setTabToolTip(index, SqlDialect::qualified(m_ctx->dbType(), database, table));
    return tab;
}

void WorkTabs::focusEditor(SqlEditorTab *tab)
{
    // The center stack raises workPage only after the current tab changed; focusing
    // a hidden widget is a no-op.
    QTimer::singleShot(0, tab->editor(), [editor = tab->editor()] { editor->setFocus(); });
}

SqlEditorTab *WorkTabs::addQueryTab(const QString &sql, int cursor, const QString &title)
{
    auto *tab = new SqlEditorTab(m_ctx, ui->workTabs);
    if (!sql.isEmpty())
        tab->editor()->setSql(sql);
    if (cursor >= 0) {
        QTextCursor at = tab->editor()->textCursor();
        at.setPosition(cursor);
        tab->editor()->setTextCursor(at);
    }
    addPage(tab, QIcon(), title.isEmpty() ? tr("クエリ %1").arg(m_nextQueryNumber++) : title);
    focusEditor(tab);
    return tab;
}

void WorkTabs::openSql(const QString &sql, int cursor)
{
    if (!sql.isEmpty()) {
        addQueryTab(sql, cursor);
        return;
    }
    SqlEditorTab *tab = currentQuery();
    if (!tab && m_lastQuery) {
        tab = m_lastQuery;
        ui->workTabs->setCurrentWidget(tab);
    }
    if (tab)
        focusEditor(tab);
    else
        addQueryTab({});
}

void WorkTabs::openSqlFile(const QString &path, const QString &sql)
{
    const int index = ui->workTabs->indexOf(addQueryTab(sql, -1, QFileInfo(path).fileName()));
    ui->workTabs->setTabToolTip(index, path);
}

void WorkTabs::newQueryTab()
{
    addQueryTab({});
}

void WorkTabs::closeCurrentTab()
{
    closeTab(ui->workTabs->currentIndex());
}

bool WorkTabs::closeTab(int index)
{
    QWidget *page = ui->workTabs->widget(index);
    if (!page)
        return false;
    if (auto *table = qobject_cast<TableTab *>(page);
        table && !confirmDiscard({table}, tr("未確定の変更があります。破棄して閉じますか？")))
        return false;
    removePage(page);
    return true;
}

void WorkTabs::showTabMenu(const QPoint &pos)
{
    const int index = m_tabBar->tabAt(pos);
    if (index < 0)
        return;
    const int last = ui->workTabs->count() - 1;
    // Pages, not indexes: closing one shifts the rest. The first kept tab stops the sweep.
    auto closeWhere = [this](auto closes) {
        QList<QPointer<QWidget>> pages;
        for (int i = 0; i < ui->workTabs->count(); ++i)
            if (closes(i))
                pages << ui->workTabs->widget(i);
        for (const QPointer<QWidget> &page : std::as_const(pages))
            if (page && !closeTab(ui->workTabs->indexOf(page)))
                return;
    };
    QMenu menu(m_tabBar);
    menu.addAction(tr("閉じる"), this, [=] { closeWhere([=](int i) { return i == index; }); });
    menu.addAction(tr("他を閉じる"), this, [=] { closeWhere([=](int i) { return i != index; }); })->setEnabled(last > 0);
    menu.addAction(tr("右側を閉じる"), this, [=] { closeWhere([=](int i) { return i > index; }); })->setEnabled(index < last);
    menu.addAction(tr("すべて閉じる"), this, [=] { closeWhere([](int) { return true; }); });
    menu.exec(m_tabBar->mapToGlobal(pos));
}

void WorkTabs::removePage(QWidget *page)
{
    page->disconnect(this);
    ui->workTabs->removeTab(ui->workTabs->indexOf(page));
    page->deleteLater();
    placeAddButton();
}

bool WorkTabs::confirmDiscard(const QList<TableTab *> &tabs, const QString &question)
{
    QList<TableTab *> pending;
    for (TableTab *tab : tabs)
        if (tab->hasPendingChanges())
            pending << tab;
    if (pending.isEmpty())
        return true;
    const auto answer = QMessageBox::question(ui->workTabs, tr("未確定の変更"), question,
                                              QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Discard)
        return false;
    for (TableTab *tab : std::as_const(pending))
        tab->discardChanges();
    return true;
}

bool WorkTabs::closeTableTabs()
{
    const QList<TableTab *> tabs = tableTabs();
    if (!confirmDiscard(tabs, tr("コミットしていない変更があります。破棄してテーブルのタブを閉じますか？")))
        return false;
    for (TableTab *tab : tabs)
        removePage(tab);
    return true;
}

bool WorkTabs::confirmCloseAll()
{
    return confirmDiscard(tableTabs(), tr("コミットしていない変更があります。破棄して閉じますか？"));
}

void WorkTabs::onCurrentChanged()
{
    TableTab *table = currentTable();
    if (m_activeTable && m_activeTable != table)
        m_activeTable->setActive(false);
    m_activeTable = table;
    SqlEditorTab *query = currentQuery();
    if (m_activeQuery && m_activeQuery != query)
        m_activeQuery->setActive(false);
    m_activeQuery = query;
    if (query)
        m_lastQuery = query;

    emit m_ctx->tableShown(table ? table->database() : QString(), table ? table->table() : QString());
    emit m_ctx->selectionCleared();
    if (table)
        table->setActive(true);
    if (query)
        query->setActive(true);
    emit currentChanged();
}
