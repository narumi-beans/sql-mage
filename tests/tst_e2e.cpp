// End-to-end through the real windows: S3 → S1 → S4 (table tabs, filter, edit, commit, SQL editor).
// MAGE_TEST_MYSQL=host:port:user:password (skipped when unset).
// MAGE_E2E_SHOTS=<dir> additionally saves screenshots there.
#include "core/ConnectionStore.h"
#include "core/QueryStore.h"
#include "core/TableEditModel.h"
#include "core/SqlCompletion.h"
#include "db/DbSession.h"
#include "ui/ConnectionDialogs.h"
#include "ui/CodeEditor.h"
#include "ui/CompletionPopup.h"
#include "ui/ConnectionItemDelegate.h"
#include "ui/FilterRowWidget.h"
#include "ui/MainWindow.h"
#include "ui/SqlEditorTab.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"
#include "ui/WorkTabs.h"
#include "ui/WorkspaceContext.h"
#include "core/AppSettings.h"
#include "ui/LeftPane.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <functional>
#include <QMimeData>
#include <memory>
#include <QTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest>
#include <QSettings>

namespace {

template <typename T>
T *child(QWidget *root, const char *name)
{
    T *w = root->findChild<T *>(QString::fromLatin1(name));
    if (!w)
        qFatal("missing widget %s", name);
    return w;
}

template <typename T>
T *visibleChild(QWidget *root, const char *name)
{
    for (T *w : root->findChildren<T *>(QString::fromLatin1(name)))
        if (w->isVisible())
            return w;
    qFatal("no visible widget %s", name);
    return nullptr;
}

// The ✕ button WorkTabs puts on a tab.
QAbstractButton *closeButton(QTabWidget *tabs, int index)
{
    for (auto side : {QTabBar::LeftSide, QTabBar::RightSide})
        if (auto *b = qobject_cast<QAbstractButton *>(tabs->tabBar()->tabButton(index, side)))
            return b;
    qFatal("tab %d has no close button", index);
    return nullptr;
}

bool modelContains(const QAbstractItemModel *model, const QString &text, const QModelIndex &parent = {})
{
    for (int r = 0; r < model->rowCount(parent); ++r) {
        const QModelIndex i = model->index(r, 0, parent);
        if (i.data().toString() == text || modelContains(model, text, i))
            return true;
    }
    return false;
}

} // namespace

class TestE2E : public QObject {
    Q_OBJECT
private:
    QStringList m_server;
    QTemporaryDir m_dir;

    void shot(QWidget *w, const QString &name)
    {
        const QString dir = qEnvironmentVariable("MAGE_E2E_SHOTS");
        if (dir.isEmpty())
            return;
        QTest::qWait(100);  // let pending layout requests settle before grabbing
        w->grab().save(dir + '/' + name + ".png");
    }

    struct EditorWorkspace {
        DbSession *session = nullptr;
        MainWindow *window = nullptr;
        WorkspaceContext *ctx = nullptr;
        SqlEditorTab *tab = nullptr;
    };

    // A window on the scratch database mage_e2e_editor with one focused query tab.
    void openEditorWorkspace(EditorWorkspace *out)
    {
        ConnectionConfig config;
        config.name = "E2E editor";
        config.host = m_server[0];
        config.port = m_server[1].toInt();
        config.user = m_server[2];
        config.password = m_server.mid(3).join(':');
        auto *session = new DbSession(config);
        QString openError = "pending";
        session->open(this, [&](const QString &e) { openError = e; });
        QTRY_VERIFY_WITH_TIMEOUT(openError != "pending", 15000);
        QVERIFY2(openError.isEmpty(), qPrintable(openError));

        QList<QueryResult> fixture;
        session->execBatch(
            {"DROP DATABASE IF EXISTS mage_e2e_editor;", "CREATE DATABASE mage_e2e_editor;",
             "CREATE TABLE mage_e2e_editor.items (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(20), `order` INT);",
             "CREATE TABLE mage_e2e_editor.item_tags (item_id INT, tag VARCHAR(20));",
             "CREATE TABLE mage_e2e_editor.users (id INT PRIMARY KEY, email VARCHAR(50));",
             "CREATE VIEW mage_e2e_editor.v_items AS SELECT id, name FROM mage_e2e_editor.items;"},
            false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY2(fixture.last().ok(), qPrintable(fixture.last().error));

        auto *window = new MainWindow(session);
        window->show();
        bool used = false;
        session->useDatabase("mage_e2e_editor", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);
        auto *ctx = window->findChild<WorkspaceContext *>();
        QVERIFY(ctx);
        emit ctx->openSqlRequested(QString());
        auto *tab = qobject_cast<SqlEditorTab *>(child<QTabWidget>(window, "workTabs")->currentWidget());
        QVERIFY(tab);
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));
        tab->editor()->setFocus();
        *out = {session, window, ctx, tab};
    }

    void closeEditorWorkspace(const EditorWorkspace &w)
    {
        if (!w.window)
            return;
        // Tabs first: a table tab that can no longer load its rows says so in a modal box.
        auto *tabs = child<QTabWidget>(w.window, "workTabs");
        while (tabs->count() > 0)
            closeButton(tabs, 0)->click();
        w.session->exec("DROP DATABASE mage_e2e_editor;", this, {});
        QTRY_VERIFY_WITH_TIMEOUT(!w.session->isBusy(), 15000);
        w.window->close();
    }

private slots:
    void initTestCase()
    {
        m_server = qEnvironmentVariable("MAGE_TEST_MYSQL").split(':');
        if (m_server.size() < 4)
            QSKIP("MAGE_TEST_MYSQL is not set");
        QStandardPaths::setTestModeEnabled(true);
        Theme::instance().apply(Theme::Mode::Dark);
    }

    void fullFlow()
    {
        ConnectionStore store(m_dir.filePath("connections.json"));

        // S3: register a connection and choose 接続.
        MySqlConnectionDialog s3(&store, ConnectionConfig{});
        s3.show();
        child<QLineEdit>(&s3, "nameEdit")->setText("E2E");
        child<QToolButton>(&s3, "labelStagingButton")->click();
        child<QLineEdit>(&s3, "hostEdit")->setText(m_server[0]);
        child<QLineEdit>(&s3, "portEdit")->setText(m_server[1]);
        child<QLineEdit>(&s3, "userEdit")->setText(m_server[2]);
        child<QLineEdit>(&s3, "passwordEdit")->setText(m_server.mid(3).join(':'));
        shot(&s3, "s3");
        child<QPushButton>(&s3, "connectButton")->click();
        QCOMPARE(s3.outcome(), MySqlConnectionDialog::Outcome::SavedAndConnect);
        QCOMPARE(store.connections().size(), 1);
        QCOMPARE(store.connections().first().label, EnvLabel::Staging);
        QCOMPARE(store.connections().first().port, m_server[1].toInt());

        // S1: the connection is listed; Enter on it requests a connection.
        ConnectionListWindow s1(&store);
        s1.show();
        auto *tree = child<QTreeView>(&s1, "connectionTree");
        // No group: the connection sits directly at the top level (there is no 未分類 folder).
        QCOMPARE(tree->model()->rowCount(), 1);
        const QModelIndex conn = tree->model()->index(0, 0);
        QCOMPARE(conn.data().toString(), QString("E2E"));
        tree->setCurrentIndex(conn);
        QSignalSpy requested(&s1, &ConnectionListWindow::connectRequested);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(requested.count(), 1);
        const auto listed = requested.first().first().value<ConnectionConfig>();
        QCOMPARE(listed.password, QString());
        const auto config = *store.withSecrets(listed.id);
        QCOMPARE(config.password, m_server.mid(3).join(':'));
        shot(&s1, "s1");

        // F2 on a group renames it.
        QVERIFY(store.addGroup("Tmp"));
        const QModelIndex group = tree->model()->index(0, 0);
        QCOMPARE(group.data().toString(), QString("Tmp"));
        tree->setCurrentIndex(group);
        QTimer::singleShot(0, this, [] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->setTextValue("Team");
            dialog->accept();
        });
        QTest::keyClick(tree, Qt::Key_F2);
        QCOMPARE(store.groups(), QStringList({"Team", ""}));
        QVERIFY(modelContains(tree->model(), "Team"));
        // Drag and drop is exercised below; here the connection is put into the group directly.
        QVERIFY(store.moveConnection(store.connections().first().id, "Team", QString()));

        // 複製 from the connection's context menu adds a copy and selects it.
        const QModelIndex e2e = tree->model()->index(0, 0, tree->model()->index(0, 0));
        QCOMPARE(e2e.data().toString(), QString("E2E"));
        QTimer::singleShot(0, this, [] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            QVERIFY(menu);
            for (QAction *action : menu->actions())
                if (action->text() == QString("複製"))
                    action->trigger();
            menu->close();
        });
        emit tree->customContextMenuRequested(tree->visualRect(e2e).center());
        QCOMPARE(store.connections().size(), 2);
        QCOMPARE(store.connections().at(1).name, QString("E2E (コピー)"));
        QCOMPARE(store.withSecrets(store.connections().at(1).id)->password, config.password);
        QCOMPARE(tree->currentIndex().data().toString(), QString("E2E (コピー)"));

        // F2 on a connection renames it.
        QTimer::singleShot(0, this, [] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QCOMPARE(dialog->textValue(), QString("E2E (コピー)"));
            dialog->setTextValue("E2E-2");
            dialog->accept();
        });
        QTest::keyClick(tree, Qt::Key_F2);
        QCOMPARE(store.connections().at(1).name, QString("E2E-2"));
        QCOMPARE(store.withSecrets(store.connections().at(1).id)->password, config.password);
        QCOMPARE(tree->currentIndex().data().toString(), QString("E2E-2"));

        // Drag and drop: the tree calls the model's dropMimeData; moves are applied by the store.
        QVERIFY(store.addGroup("Other"));
        auto *proxy = tree->model();
        auto groupIndex = [&](const QString &name) {
            for (int r = 0; r < proxy->rowCount(); ++r)
                if (proxy->index(r, 0).data().toString() == name)
                    return proxy->index(r, 0);
            return QModelIndex();
        };
        auto connectionIndex = [&](const QString &name) {
            for (int g = 0; g < proxy->rowCount(); ++g)
                for (int r = 0; r < proxy->rowCount(proxy->index(g, 0)); ++r)
                    if (proxy->index(r, 0, proxy->index(g, 0)).data().toString() == name)
                        return proxy->index(r, 0, proxy->index(g, 0));
            return QModelIndex();
        };
        auto drop = [&](const QModelIndex &dragged, int row, const QModelIndex &parent) {
            std::unique_ptr<QMimeData> data(proxy->mimeData({dragged}));
            // Like QTreeView: a drop onto an item passes row = column = -1.
            const int column = row < 0 ? -1 : 0;
            QVERIFY(proxy->canDropMimeData(data.get(), Qt::MoveAction, row, column, parent));
            proxy->dropMimeData(data.get(), Qt::MoveAction, row, column, parent);
        };
        drop(connectionIndex("E2E-2"), -1, groupIndex("Other"));
        QTRY_COMPARE_WITH_TIMEOUT(store.find(store.connections().at(1).id)->group, QString("Other"), 5000);
        QCOMPARE(connectionIndex("E2E-2").parent().data().toString(), QString("Other"));
        drop(connectionIndex("E2E-2"), 0, groupIndex("Team"));
        QTRY_COMPARE_WITH_TIMEOUT(connectionIndex("E2E-2").parent().data().toString(), QString("Team"), 5000);
        QCOMPARE(connectionIndex("E2E-2").row(), 0);
        QCOMPARE(store.groups(), QStringList({"Team", "Other"}));
        drop(connectionIndex("E2E-2"), -1, QModelIndex());
        QTRY_COMPARE_WITH_TIMEOUT(store.connections().at(1).group, QString(), 5000);
        QCOMPARE(proxy->index(proxy->rowCount() - 1, 0).data().toString(), QString("E2E-2"));
        QCOMPARE(store.groups(), QStringList({"Team", "Other", ""}));
        drop(proxy->index(proxy->rowCount() - 1, 0), -1, groupIndex("Team"));
        QTRY_COMPARE_WITH_TIMEOUT(store.connections().at(1).group, QString("Team"), 5000);
        drop(groupIndex("Other"), 0, QModelIndex());
        QTRY_COMPARE_WITH_TIMEOUT(store.groups(), QStringList({"Other", "Team"}), 5000);
        QCOMPARE(proxy->index(0, 0).data().toString(), QString("Other"));
        {
            std::unique_ptr<QMimeData> data(proxy->mimeData({connectionIndex("E2E")}));
            QVERIFY(!proxy->canDropMimeData(data.get(), Qt::MoveAction, -1, -1, connectionIndex("E2E-2")));
        }

        // グループ追加 in S2 adds the group, closes S2 and selects the group in S1.
        QTimer::singleShot(0, this, [this] {
            auto *chooser = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(chooser);
            QTimer::singleShot(0, this, [] {
                auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                QVERIFY(input);
                input->setTextValue("Fresh");
                input->accept();
            });
            child<QPushButton>(chooser, "addGroupButton")->click();
        });
        child<QToolButton>(&s1, "addButton")->click();
        QVERIFY(!QApplication::activeModalWidget());
        QVERIFY(store.groups().contains("Fresh"));
        QCOMPARE(tree->currentIndex().data().toString(), QString("Fresh"));

        // S4: open the session the way Launcher does.
        auto *session = new DbSession(config);
        QString openError = "pending";
        session->open(this, [&](const QString &e) { openError = e; });
        QTRY_VERIFY_WITH_TIMEOUT(openError != "pending", 15000);
        QVERIFY2(openError.isEmpty(), qPrintable(openError));

        QList<QueryResult> fixture;
        session->execBatch({"DROP DATABASE IF EXISTS mage_e2e;", "CREATE DATABASE mage_e2e;",
                            "CREATE TABLE mage_e2e.items (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(20));",
                            "INSERT INTO mage_e2e.items (name) VALUES ('a'), ('b'), ('c');",
                            "CREATE TABLE mage_e2e.tags (id INT AUTO_INCREMENT PRIMARY KEY, label VARCHAR(20));",
                            "INSERT INTO mage_e2e.tags (label) VALUES ('red'), ('blue');"},
                           false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY(fixture.last().ok());

        auto *window = new MainWindow(session);
        window->show();
        auto *ctx = window->findChild<WorkspaceContext *>();
        QVERIFY(ctx);

        bool used = false;
        session->useDatabase("mage_e2e", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);
        auto *objectTree = child<QTreeView>(window, "objectTree");
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(objectTree->model(), "items"), 15000);

        auto *status = child<QLabel>(window, "statusLabel");
        auto *centerStack = child<QStackedWidget>(window, "centerStack");
        auto *workTabs = child<QTabWidget>(window, "workTabs");
        auto *work = window->findChild<WorkTabs *>();
        QVERIFY(work);
        auto *commit = child<QToolButton>(window, "commitButton");
        QCOMPARE(centerStack->currentWidget()->objectName(), QString("emptyPage"));

        // Table tab.
        emit ctx->openTableRequested("items");
        QCOMPARE(workTabs->count(), 1);
        QCOMPARE(centerStack->currentWidget()->objectName(), QString("workPage"));
        auto *items = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(items);
        QCOMPARE(workTabs->tabText(0), QString("items"));
        auto *itemsTable = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(itemsTable->model()->rowCount(), 3, 15000);
        QVERIFY(status->text().endsWith("mage_e2e : items"));
        QVERIFY(status->text().startsWith("STAGING | MySQL"));
        QVERIFY(!items->findChild<QWidget *>("backButton"));
        QVERIFY(!items->findChild<QWidget *>("forwardButton"));

        // Filter: name = 'b'.
        child<QToolButton>(items, "toggleFilterButton")->click();
        QVERIFY(child<QWidget>(items, "filterBar")->isVisible());
        auto *row = items->findChild<FilterRowWidget *>();
        QVERIFY(row);
        row->setColumn("name");
        child<QLineEdit>(row, "valueEdit")->setText("b");
        child<QPushButton>(row, "applyButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(itemsTable->model()->rowCount(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(child<QLabel>(items, "rowCountLabel")->text().contains("絞り込み中"), 15000);
        shot(window, "s4-filter");
        child<QPushButton>(items, "filterClearButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(itemsTable->model()->rowCount(), 3, 15000);

        // A second table opens a second tab; asking for items again switches back to it.
        emit ctx->openTableRequested("tags");
        QCOMPARE(workTabs->count(), 2);
        auto *tags = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(tags && tags != items);
        QCOMPARE(work->currentTable(), tags);
        auto *tagsTable = child<QTableView>(tags, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(tagsTable->model()->rowCount(), 2, 15000);
        QVERIFY(status->text().endsWith("mage_e2e : tags"));
        emit ctx->openTableRequested("items");
        QCOMPARE(workTabs->count(), 2);
        QCOMPARE(workTabs->currentWidget(), items);
        QVERIFY(status->text().endsWith("mage_e2e : items"));

        // Pending edits in both tabs; commit follows the current tab only.
        QVERIFY(!commit->isEnabled());
        itemsTable->model()->setData(itemsTable->model()->index(0, 1), "z", Qt::EditRole);
        QVERIFY(commit->isEnabled());
        shot(window, "s4-pending");
        workTabs->setCurrentWidget(tags);
        QVERIFY(!commit->isEnabled());
        tagsTable->model()->setData(tagsTable->model()->index(0, 1), "red2", Qt::EditRole);
        QVERIFY(commit->isEnabled());
        workTabs->setCurrentWidget(items);
        QVERIFY(commit->isEnabled());
        commit->click();
        QTRY_VERIFY_WITH_TIMEOUT(!items->hasPendingChanges(), 15000);
        QVERIFY(!commit->isEnabled());
        QVERIFY(tags->hasPendingChanges());
        auto queryValue = [&](const QString &sql) {
            QueryResult r;
            session->exec(sql, this, [&](const QueryResult &result) { r = result; });
            if (!QTest::qWaitFor([&] { return r.hasResultSet || !r.ok(); }, 15000))
                return QString("<timeout>");
            return r.rows.isEmpty() ? QString("<no rows>") : r.rows.first().first().toString();
        };
        QCOMPARE(queryValue("SELECT name FROM mage_e2e.items WHERE id = 1"), QString("z"));
        QCOMPARE(queryValue("SELECT label FROM mage_e2e.tags WHERE id = 1"), QString("red"));
        workTabs->setCurrentWidget(tags);
        QVERIFY(commit->isEnabled());
        QVERIFY(status->text().endsWith("mage_e2e : tags"));

        // × discards the current tab's edits when no query is running.
        auto *discard = child<QToolButton>(window, "stopButton");
        QVERIFY(discard->isEnabled());
        QCOMPARE(discard->toolTip(), QString("変更を取り消す"));
        discard->click();
        QVERIFY(!tags->hasPendingChanges());
        QTRY_VERIFY_WITH_TIMEOUT(!discard->isEnabled(), 15000);
        QCOMPARE(tagsTable->model()->index(0, 1).data().toString(), QString("red"));

        // Cmd+S (macOS) / Ctrl+S commits; Qt maps ControlModifier to Cmd on macOS.
        tagsTable->model()->setData(tagsTable->model()->index(0, 1), "red2", Qt::EditRole);
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));
        tagsTable->setFocus();
        QTest::keyClick(tagsTable, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(!tags->hasPendingChanges(), 15000);
        QVERIFY(!commit->isEnabled());
        QCOMPARE(queryValue("SELECT label FROM mage_e2e.tags WHERE id = 1"), QString("red2"));

        // SQL editor: a third tab in the same tab widget. The USE moves the session, which
        // closes the (clean) table tabs but keeps the editor.
        emit ctx->openSqlRequested("SELECT COUNT(*) AS n FROM items;\nUSE mysql;");
        QCOMPARE(workTabs->count(), 3);
        auto *query = qobject_cast<SqlEditorTab *>(workTabs->currentWidget());
        QVERIFY(query);
        QCOMPARE(workTabs->tabText(2), QString("クエリ 1"));
        QVERIFY(!commit->isEnabled());
        QVERIFY(status->text().endsWith("mage_e2e : SQL"));
        workTabs->setCurrentWidget(items);
        QVERIFY(status->text().endsWith("mage_e2e : items"));
        shot(window, "s4-tabs-table");
        workTabs->setCurrentWidget(query);
        QVERIFY(status->text().endsWith("mage_e2e : SQL"));
        shot(window, "s4-tabs-query");
        visibleChild<QPushButton>(window, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(session->database(), QString("mysql"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(workTabs->count(), 1, 15000);
        QCOMPARE(workTabs->currentWidget(), query);
        QCOMPARE(centerStack->currentWidget()->objectName(), QString("workPage"));
        QTRY_VERIFY_WITH_TIMEOUT(!ctx->queries()->history().isEmpty(), 15000);
        QVERIFY(status->text().endsWith("mysql : SQL"));
        shot(window, "s4-sql");

        // Empty sql focuses the existing query tab instead of adding one.
        emit ctx->openSqlRequested(QString());
        QCOMPARE(workTabs->count(), 1);

        Theme::instance().apply(Theme::Mode::Light);
        shot(window, "s4-sql-light");
        Theme::instance().apply(Theme::Mode::Dark);
        shot(window, "s4-sql-dark-again");

        // Closing the last tab shows the empty page again.
        closeButton(workTabs, 0)->click();
        QCOMPARE(workTabs->count(), 0);
        QCOMPARE(centerStack->currentWidget()->objectName(), QString("emptyPage"));
        QVERIFY(status->text().endsWith(" : mysql"));

        session->exec("DROP DATABASE mage_e2e;", this, {});
        QTRY_VERIFY_WITH_TIMEOUT(!session->isBusy(), 15000);
        window->close();
    }

    // 構造 / インデックス: edit in place, undo, commit through the Cmd+S shortcut, discard.
    void structureEditing()
    {
        ConnectionConfig config;
        config.id = "e2e-structure";
        config.name = "E2E";
        config.host = m_server[0];
        config.port = m_server[1].toInt();
        config.user = m_server[2];
        config.password = m_server.mid(3).join(':');
        auto *session = new DbSession(config);
        QString openError = "pending";
        session->open(this, [&](const QString &e) { openError = e; });
        QTRY_VERIFY_WITH_TIMEOUT(openError != "pending", 15000);
        QVERIFY2(openError.isEmpty(), qPrintable(openError));

        QList<QueryResult> fixture;
        session->execBatch(
            {"DROP DATABASE IF EXISTS mage_e2e_s;", "CREATE DATABASE mage_e2e_s;",
             "CREATE TABLE mage_e2e_s.members ("
             " id INT UNSIGNED NOT NULL AUTO_INCREMENT,"
             " name VARCHAR(100) CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci NOT NULL,"
             " email VARCHAR(255) CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci NOT NULL,"
             " status TINYINT UNSIGNED NOT NULL DEFAULT 0,"
             " legacy_code VARCHAR(20) DEFAULT NULL,"
             " memo TEXT,"
             " created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,"
             " updated_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,"
             " PRIMARY KEY (id), KEY idx_status (status));",
             "INSERT INTO mage_e2e_s.members (name, email) VALUES ('a', 'a@example.com'), ('b', 'b@example.com');"},
            false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY2(fixture.last().ok(), qPrintable(fixture.last().error));

        auto *window = new MainWindow(session);
        window->show();
        auto *ctx = window->findChild<WorkspaceContext *>();
        bool used = false;
        session->useDatabase("mage_e2e_s", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto queryValue = [&](const QString &sql) {
            QueryResult r;
            session->exec(sql, this, [&](const QueryResult &result) { r = result; });
            if (!QTest::qWaitFor([&] { return r.hasResultSet || !r.ok(); }, 15000))
                return QString("<timeout>");
            return r.rows.isEmpty() ? QString("<no rows>") : r.rows.first().first().toString();
        };
        const QString columnsSql = "SELECT GROUP_CONCAT(COLUMN_NAME ORDER BY ORDINAL_POSITION) FROM "
                                   "information_schema.COLUMNS WHERE TABLE_SCHEMA = 'mage_e2e_s' AND TABLE_NAME = 'members'";
        // Runs `act` on the next modal dialog, which opens inside someone else's event loop.
        auto onNextModal = [this](std::function<void(QWidget *)> act) {
            auto *poll = new QTimer(this);
            connect(poll, &QTimer::timeout, this, [poll, act] {
                QWidget *modal = QApplication::activeModalWidget();
                if (!modal)
                    return;
                poll->stop();
                poll->deleteLater();
                act(modal);
            });
            poll->start(20);
        };

        emit ctx->openTableRequested("members");
        auto *workTabs = child<QTabWidget>(window, "workTabs");
        auto *tab = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(tab);
        auto *view = child<QTableView>(tab, "dataTable");
        auto *commit = child<QToolButton>(window, "commitButton");
        auto *discard = child<QToolButton>(window, "stopButton");
        auto *count = child<QLabel>(tab, "rowCountLabel");
        auto *add = child<QPushButton>(tab, "addRowButton");
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 2, 15000);

        // Data grid: one edit, undone with the undo key.
        view->model()->setData(view->model()->index(0, 1), "zzz", Qt::EditRole);
        QVERIFY(commit->isEnabled());
        QVERIFY(tab->canUndo());
        view->setFocus();
        QTest::keySequence(view, QKeySequence(QKeySequence::Undo));
        QCOMPARE(view->model()->index(0, 1).data().toString(), QString("a"));
        QVERIFY(!tab->hasPendingChanges());
        QVERIFY(!commit->isEnabled());
        QTest::keySequence(view, QKeySequence(QKeySequence::Redo));
        QCOMPARE(view->model()->index(0, 1).data().toString(), QString("zzz"));
        QVERIFY(QMetaObject::invokeMethod(tab, "undo"));
        QVERIFY(!tab->hasPendingChanges());

        child<QToolButton>(tab, "structureTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 8, 15000);
        QAbstractItemModel *grid = view->model();
        const auto header = [&](int c) { return grid->headerData(c, Qt::Horizontal).toString(); };
        QCOMPARE(header(1), QString("column_name"));
        const auto cellText = [&](int row, const QString &column) {
            for (int c = 0; c < view->model()->columnCount(); ++c)
                if (view->model()->headerData(c, Qt::Horizontal).toString() == column)
                    return view->model()->index(row, c).data().toString();
            return QString("<no such column>");
        };
        const auto columnIndex = [&](const QString &column) {
            for (int c = 0; c < view->model()->columnCount(); ++c)
                if (view->model()->headerData(c, Qt::Horizontal).toString() == column)
                    return c;
            return -1;
        };
        QCOMPARE(cellText(0, "data_type"), QString("int unsigned"));
        QCOMPARE(cellText(0, "extra"), QString("auto_increment"));
        QCOMPARE(cellText(1, "collation"), QString("utf8mb4_unicode_ci"));
        QCOMPARE(cellText(1, "is_nullable"), QString("NO"));
        QCOMPARE(cellText(6, "default"), QString("CURRENT_TIMESTAMP"));
        QCOMPARE(cellText(7, "extra"), QString("on update CURRENT_TIMESTAMP"));
        QCOMPARE(count->text(), QString("8 列"));
        QVERIFY(!commit->isEnabled());

        // Rename in place through the cell's own editor.
        const auto typeInto = [&](int row, const QString &column, const QString &text) {
            const QModelIndex cell = view->model()->index(row, columnIndex(column));
            view->setCurrentIndex(cell);
            view->edit(cell);
            QLineEdit *editor = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((editor = view->viewport()->findChild<QLineEdit *>()) != nullptr, 5000);
            editor->selectAll();
            QTest::keyClicks(editor, text);
            QTest::keyClick(editor, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(!view->viewport()->findChild<QLineEdit *>(), 5000);
        };
        typeInto(1, "column_name", "full_name");
        QCOMPARE(cellText(1, "column_name"), QString("full_name"));
        QCOMPARE(count->text(), QString("8 列（変更 1 件）"));
        QVERIFY(commit->isEnabled());

        view->setFocus();
        QTest::keySequence(view, QKeySequence(QKeySequence::Undo));
        QCOMPARE(cellText(1, "column_name"), QString("name"));
        QCOMPARE(count->text(), QString("8 列"));
        QVERIFY(!tab->hasPendingChanges());
        QVERIFY(!commit->isEnabled());
        QTest::keySequence(view, QKeySequence(QKeySequence::Redo));
        QCOMPARE(cellText(1, "column_name"), QString("full_name"));

        // With a cell editor open the undo key belongs to the editor's text.
        {
            const QModelIndex cell = view->model()->index(2, columnIndex("column_name"));
            view->setCurrentIndex(cell);
            view->edit(cell);
            QLineEdit *editor = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((editor = view->viewport()->findChild<QLineEdit *>()) != nullptr, 5000);
            editor->selectAll();
            QTest::keyClicks(editor, "typo");
            QCOMPARE(editor->text(), QString("typo"));
            QTest::keySequence(editor, QKeySequence(QKeySequence::Undo));
            QCOMPARE(editor->text(), QString("email"));
            QVERIFY(view->viewport()->findChild<QLineEdit *>());
            QCOMPARE(cellText(1, "column_name"), QString("full_name"));
            QTest::keyClick(editor, Qt::Key_Escape);
            QTRY_VERIFY_WITH_TIMEOUT(!view->viewport()->findChild<QLineEdit *>(), 5000);
        }

        // ＋ 列 appends a row and starts editing its name.
        add->click();
        QCOMPARE(view->model()->rowCount(), 9);
        QCOMPARE(cellText(8, "column_name"), QString("new_column"));
        QCOMPARE(cellText(8, "data_type"), QString("varchar(255)"));
        {
            QLineEdit *editor = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((editor = view->viewport()->findChild<QLineEdit *>()) != nullptr, 5000);
            editor->selectAll();
            QTest::keyClicks(editor, "nickname");
            QTest::keyClick(editor, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(!view->viewport()->findChild<QLineEdit *>(), 5000);
        }
        QCOMPARE(cellText(8, "column_name"), QString("nickname"));

        // Delete key stages the deletion; the row stays, struck out.
        view->selectRow(4);
        view->setFocus();
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(view->model()->rowCount(), 9);
        QCOMPARE(view->model()->index(4, 1).data(TableEditModel::RowStateRole).toInt(), int(TableEditModel::RowState::Deleted));
        QCOMPARE(view->model()->index(8, 1).data(TableEditModel::RowStateRole).toInt(), int(TableEditModel::RowState::Inserted));
        QVERIFY(view->model()->index(1, 1).data(TableEditModel::CellDirtyRole).toBool());

        // ＋ インデックス: a unique index on email, chosen in the dialog.
        child<QToolButton>(tab, "indexTabButton")->click();
        QCOMPARE(view->model()->rowCount(), 2);
        onNextModal([&](QWidget *dialog) {
            auto *columns = child<QTableWidget>(dialog, "indexColumnsTable");
            QCOMPARE(columns->rowCount(), 8);
            for (int r = 0; r < columns->rowCount(); ++r)
                if (columns->item(r, 0)->text() == QString("email"))
                    columns->item(r, 0)->setCheckState(Qt::Checked);
            auto *kind = child<QComboBox>(dialog, "indexKindCombo");
            kind->setCurrentIndex(kind->findText("UNIQUE"));
            QCOMPARE(child<QLineEdit>(dialog, "indexNameField")->text(), QString("idx_email"));
            child<QLineEdit>(dialog, "indexNameField")->selectAll();
            QTest::keyClicks(child<QLineEdit>(dialog, "indexNameField"), "uq_email");
            shot(dialog, "structure-index-dialog");
            qobject_cast<QDialog *>(dialog)->accept();
        });
        add->click();
        QCOMPARE(view->model()->rowCount(), 3);
        QCOMPARE(view->model()->index(2, 0).data().toString(), QString("uq_email"));
        QCOMPARE(view->model()->index(2, 1).data().toString(), QString("UNIQUE"));
        QCOMPARE(view->model()->index(2, 2).data().toString(), QString("`email`"));
        QCOMPARE(count->text(), QString("3 件（変更 4 件）"));
        shot(window, "structure-indexes-staged-dark");

        child<QToolButton>(tab, "structureTabButton")->click();
        QCOMPARE(count->text(), QString("9 列（変更 4 件）"));
        view->clearSelection();
        shot(window, "structure-staged-dark");
        Theme::instance().apply(Theme::Mode::Light);
        shot(window, "structure-staged-light");

        QCOMPARE(tab->pendingStatements(),
                 QStringList({"ALTER TABLE `mage_e2e_s`.`members`\n"
                              "  DROP COLUMN `legacy_code`,\n"
                              "  RENAME COLUMN `name` TO `full_name`,\n"
                              "  ADD COLUMN `nickname` VARCHAR(255) NULL DEFAULT NULL,\n"
                              "  ADD UNIQUE INDEX `uq_email` (`email`)"
                              ";"}));

        // Cmd+S / Ctrl+S: dropping a column asks first. Cancel leaves everything staged.
        QSignalSpy tablesChanged(ctx, &WorkspaceContext::tablesChanged);
        QString question;
        onNextModal([&](QWidget *dialog) {
            auto *box = qobject_cast<QMessageBox *>(dialog);
            QVERIFY(box);
            question = box->text();
            shot(box, "structure-drop-confirm-light");
            box->button(QMessageBox::Cancel)->click();
        });
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));
        view->setFocus();
        QTest::keyClick(view, Qt::Key_S, Qt::ControlModifier);
        QVERIFY(question.contains("列: legacy_code"));
        QVERIFY(tab->hasPendingChanges());
        QCOMPARE(queryValue(columnsSql), QString("id,name,email,status,legacy_code,memo,created_at,updated_at"));

        Theme::instance().apply(Theme::Mode::Dark);
        onNextModal([&](QWidget *dialog) {
            auto *box = qobject_cast<QMessageBox *>(dialog);
            QVERIFY(box);
            shot(box, "structure-drop-confirm-dark");
            for (QAbstractButton *button : box->buttons())
                if (box->buttonRole(button) == QMessageBox::DestructiveRole)
                    button->click();
        });
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));
        view->setFocus();
        QTest::keyClick(view, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(!tab->hasPendingChanges(), 15000);
        QCOMPARE(queryValue(columnsSql), QString("id,full_name,email,status,memo,created_at,updated_at,nickname"));
        QCOMPARE(queryValue("SELECT CONCAT(INDEX_NAME, ':', NON_UNIQUE, ':', COLUMN_NAME) FROM information_schema.STATISTICS "
                            "WHERE TABLE_SCHEMA = 'mage_e2e_s' AND TABLE_NAME = 'members' AND INDEX_NAME = 'uq_email'"),
                 QString("uq_email:0:email"));
        QCOMPARE(tablesChanged.count(), 1);
        QVERIFY(!commit->isEnabled());
        QVERIFY(!tab->canUndo());
        QTRY_COMPARE_WITH_TIMEOUT(count->text(), QString("8 列"), 15000);
        QCOMPARE(cellText(1, "column_name"), QString("full_name"));
        QCOMPARE(cellText(7, "collation"), QString("utf8mb4_0900_ai_ci"));
        QVERIFY(child<QPlainTextEdit>(window, "consoleLog")->toPlainText().contains("RENAME COLUMN `name` TO `full_name`"));

        // The data grid follows the new structure.
        child<QToolButton>(tab, "dataTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->headerData(1, Qt::Horizontal).toString(), QString("full_name"), 15000);
        QCOMPARE(view->model()->columnCount(), 8);
        child<QToolButton>(tab, "structureTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 8, 15000);

        // A change the server rejects: its message is shown and the edit stays staged.
        QVERIFY(view->model()->setData(view->model()->index(3, columnIndex("data_type")), "notatype", Qt::EditRole));
        QString serverError;
        onNextModal([&](QWidget *dialog) {
            auto *box = qobject_cast<QMessageBox *>(dialog);
            QVERIFY(box);
            serverError = box->text();
            box->button(QMessageBox::Ok)->click();
        });
        commit->click();
        QTRY_VERIFY_WITH_TIMEOUT(!serverError.isEmpty(), 15000);
        QVERIFY2(serverError.contains("SQL syntax"), qPrintable(serverError));
        QVERIFY(tab->hasPendingChanges());
        QCOMPARE(cellText(3, "data_type"), QString("notatype"));

        // × discards.
        QCOMPARE(discard->toolTip(), QString("変更を取り消す"));
        discard->click();
        QVERIFY(!tab->hasPendingChanges());
        QCOMPARE(cellText(3, "data_type"), QString("tinyint unsigned"));
        QCOMPARE(count->text(), QString("8 列"));
        QVERIFY(!commit->isEnabled());

        // Closing the tab with a staged structure edit asks the discard question.
        QVERIFY(view->model()->setData(view->model()->index(5, columnIndex("comment")), "note", Qt::EditRole));
        QVERIFY(commit->isEnabled());
        QString closeQuestion;
        onNextModal([&](QWidget *dialog) {
            auto *box = qobject_cast<QMessageBox *>(dialog);
            QVERIFY(box);
            closeQuestion = box->text();
            box->button(QMessageBox::Discard)->click();
        });
        closeButton(workTabs, 0)->click();
        QCOMPARE(closeQuestion, QString("未確定の変更があります。破棄して閉じますか？"));
        QCOMPARE(workTabs->count(), 0);
        QCOMPARE(queryValue("SELECT COLUMN_COMMENT FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'mage_e2e_s' "
                            "AND TABLE_NAME = 'members' AND COLUMN_NAME = 'created_at'"),
                 QString());

        session->exec("DROP DATABASE mage_e2e_s;", this, {});
        QTRY_VERIFY_WITH_TIMEOUT(!session->isBusy(), 15000);
        window->close();
    }

    void sqlCompletion()
    {
        EditorWorkspace w;
        const auto cleanup = qScopeGuard([&] { closeEditorWorkspace(w); });
        openEditorWorkspace(&w);
        if (QTest::currentTestFailed())
            return;
        CodeEditor *editor = w.tab->editor();
        auto popup = [&] { return w.window->findChild<QWidget *>("completionPopup"); };
        auto rows = [&] {
            QStringList out;
            const QAbstractItemModel *model = child<QListView>(popup(), "completionList")->model();
            for (int r = 0; r < model->rowCount(); ++r)
                out << model->index(r, 0).data().toString();
            return out;
        };
        auto offered = [&](const QStringList &expected) { return popup() && popup()->isVisible() && rows() == expected; };

        // The schema is fetched in the background on the first keystrokes; the list follows.
        QTest::keyClicks(editor, "SELECT * FROM it");
        // Prefix matches first, then names that merely contain "it".
        QTRY_VERIFY_WITH_TIMEOUT(offered({"item_tags", "items", "v_items", "mage_e2e_editor"}), 15000);
        shot(w.window, "editor-completion-dark");
        // Restyling the editor closes the list; Ctrl+Space brings it back.
        Theme::instance().apply(Theme::Mode::Light);
        QTest::keyClick(editor, Qt::Key_Space, Qt::ControlModifier);
        QVERIFY(offered({"item_tags", "items", "v_items", "mage_e2e_editor"}));
        shot(w.window, "editor-completion-light");
        Theme::instance().apply(Theme::Mode::Dark);
        QTest::keyClick(editor, Qt::Key_Space, Qt::ControlModifier);
        QVERIFY(offered({"item_tags", "items", "v_items", "mage_e2e_editor"}));

        QTest::keyClick(editor, Qt::Key_Down);
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items"));
        QVERIFY(!popup()->isVisible());

        // With the list closed, Enter is a line break again.
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\n"));

        QTest::keyClicks(editor, "WHERE na");
        QVERIFY(offered({"name", "NATURAL"}));
        const QAbstractItemModel *model = child<QListView>(popup(), "completionList")->model();
        QCOMPARE(model->index(0, 0).data(Qt::UserRole).toString(), QString("カラム"));
        QCOMPARE(model->index(0, 0).data(Qt::UserRole + 1).toString(), QString("varchar(20)"));
        QCOMPARE(model->index(1, 0).data(Qt::UserRole).toString(), QString("キーワード"));
        shot(w.window, "editor-completion-columns");
        QTest::keyClick(editor, Qt::Key_Tab);
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\nWHERE name"));

        QTest::keyClicks(editor, " = 1 AND or");
        QVERIFY(offered({"order", "OR", "ORDER"}));
        QTest::keyClick(editor, Qt::Key_Escape);
        QVERIFY(!popup()->isVisible());
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\nWHERE name = 1 AND or"));
        // Typing narrows; a reserved word used as a column name arrives in backticks.
        QTest::keyClicks(editor, "d");
        QVERIFY(offered({"order", "ORDER"}));
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\nWHERE name = 1 AND `order`"));

        // Ctrl+Space lists everything that fits, without a prefix.
        QTest::keyClicks(editor, " ");
        QVERIFY(!popup()->isVisible());
        QTest::keyClick(editor, Qt::Key_Space, Qt::ControlModifier);
        QVERIFY(popup()->isVisible());
        QCOMPARE(rows().mid(0, 8), QStringList({"id", "name", "order", "item_tags", "items", "users", "v_items", "ADD"}));
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\nWHERE name = 1 AND `order` "));
        QTest::keyClick(editor, Qt::Key_Escape);

        // The run shortcut wins over an open list: nothing is inserted and the list goes away.
        QTest::keyClicks(editor, "OR na");
        QVERIFY(offered({"name", "NATURAL"}));
        QSignalSpy finished(w.tab, &SqlEditorTab::finished);
        QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QVERIFY(!popup()->isVisible());
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM items\nWHERE name = 1 AND `order` OR na"));

        // Another database is loaded when the statement first refers to it.
        editor->setSql(QString());
        QTest::keyClicks(editor, "SELECT * FROM mysql.us");
        QTRY_VERIFY_WITH_TIMEOUT(popup()->isVisible() && rows().value(0) == "user", 15000);
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM mysql.user"));

        // A table created from the editor is offered without reopening anything.
        editor->setSql("CREATE TABLE itinerary (id INT);");
        visibleChild<QPushButton>(w.window, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 15000);
        editor->setSql(QString());
        editor->setFocus();
        QTest::keyClicks(editor, "SELECT * FROM iti");
        QTRY_VERIFY_WITH_TIMEOUT(offered({"itinerary"}), 15000);
        // A click picks a row and leaves the keyboard with the editor.
        auto *list = child<QListView>(popup(), "completionList");
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualRect(list->model()->index(0, 0)).center());
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM itinerary"));
        QVERIFY(!popup()->isVisible());
        QCOMPARE(QApplication::focusWidget(), editor);

        // Enter on a word that was typed in full completes it and still breaks the line.
        editor->setSql(QString());
        QTest::keyClicks(editor, "select * from");
        QVERIFY(offered({"FROM", "FROM_UNIXTIME"}));
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("select * FROM\n"));
        QVERIFY(!popup()->isVisible());

        // Showing a list of 5,000 tables must stay within a frame or two.
        SqlCompletion::SchemaSnapshot big;
        big.databases = QStringList{"big"};
        QList<SqlCompletion::Table> tables;
        for (int t = 0; t < 5000; ++t)
            tables << SqlCompletion::Table{QStringLiteral("table_%1").arg(t, 4, 10, QLatin1Char('0')), false, {}};
        big.tables.insert("big", tables);
        const SqlCompletion::Completion all =
            SqlCompletion::complete("SELECT * FROM ", 14, big, "big", SqlCompletion::Trigger::Manual);
        QCOMPARE(all.candidates.size(), 5001);
        CompletionPopup bigPopup(editor);
        QElapsedTimer timer;
        timer.start();
        bigPopup.showCandidates(all.candidates, QRect(editor->mapToGlobal(QPoint(60, 20)), QSize(1, 20)));
        bigPopup.grab();
        const double showMs = timer.nsecsElapsed() / 1e6;
        qInfo("popup with 5001 rows: shown and painted in %.2f ms", showMs);
        QCOMPARE(bigPopup.count(), 5001);
        QVERIFY2(showMs < 100.0, qPrintable(QString::number(showMs)));
    }

    void sqlFindAndReplace()
    {
        EditorWorkspace w;
        const auto cleanup = qScopeGuard([&] { closeEditorWorkspace(w); });
        openEditorWorkspace(&w);
        if (QTest::currentTestFailed())
            return;
        CodeEditor *editor = w.tab->editor();
        const QString original = "SELECT id, name FROM users;\nSELECT name FROM user_names;\n-- name";
        editor->setSql(original);
        QTextCursor inFirstName = editor->textCursor();
        inFirstName.setPosition(13);
        editor->setTextCursor(inFirstName);

        auto *bar = child<QWidget>(w.tab, "findBar");
        auto *findEdit = child<QLineEdit>(bar, "findEdit");
        auto *replaceEdit = child<QLineEdit>(bar, "replaceEdit");
        auto *count = child<QLabel>(bar, "findCountLabel");
        auto type = [](QLineEdit *edit, const QString &text) {
            edit->selectAll();
            QTest::keyClicks(edit, text);
        };
        QVERIFY(!bar->isVisible());

        // Ctrl+F: the word under the cursor is the pattern, and its match is the current one.
        QTest::keyClick(editor, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(bar->isVisible());
        QVERIFY(!replaceEdit->isVisible());
        QCOMPARE(findEdit->text(), QString("name"));
        QCOMPARE(QApplication::focusWidget(), findEdit);
        QCOMPARE(count->text(), QString("1 / 4"));
        QCOMPARE(editor->textCursor().selectionStart(), 11);
        QCOMPARE(editor->textCursor().selectedText(), QString("name"));

        QTest::keyClick(findEdit, Qt::Key_Return);
        QCOMPARE(count->text(), QString("2 / 4"));
        QCOMPARE(editor->textCursor().selectionStart(), 35);
        QTest::keyClick(findEdit, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(count->text(), QString("1 / 4"));
        QTest::keyClick(findEdit, Qt::Key_F3);
        QCOMPARE(count->text(), QString("2 / 4"));
        QTest::keyClick(findEdit, Qt::Key_G, Qt::ControlModifier);
        QCOMPARE(count->text(), QString("3 / 4"));
        QCOMPARE(editor->textCursor().selectionStart(), 50);
        QTest::keyClick(findEdit, Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(count->text(), QString("2 / 4"));
        QTest::keyClick(findEdit, Qt::Key_F3, Qt::ShiftModifier);
        QCOMPARE(count->text(), QString("1 / 4"));
        // Wrap-around in both directions.
        QTest::keyClick(findEdit, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(count->text(), QString("4 / 4"));
        QCOMPARE(editor->textCursor().selectionStart(), 60);
        QTest::keyClick(findEdit, Qt::Key_Return);
        QCOMPARE(count->text(), QString("1 / 4"));
        QCOMPARE(editor->textCursor().selectionStart(), 11);

        // Whole word leaves out user_names.
        child<QToolButton>(bar, "findWordButton")->click();
        QCOMPARE(count->text(), QString("1 / 3"));
        QTest::keyClick(findEdit, Qt::Key_Return);
        QTest::keyClick(findEdit, Qt::Key_Return);
        QCOMPARE(count->text(), QString("3 / 3"));
        QCOMPARE(editor->textCursor().selectionStart(), 60);

        // A broken regex is reported in place.
        child<QToolButton>(bar, "findRegexButton")->click();
        type(findEdit, "(");
        QCOMPARE(count->text(), QString("正規表現エラー"));
        QCOMPARE(findEdit->property("invalid").toBool(), true);
        QCOMPARE(findEdit->toolTip(), QString("missing closing parenthesis"));
        shot(w.window, "editor-find-invalid-regex");
        child<QToolButton>(bar, "findRegexButton")->click();
        type(findEdit, "name");
        QCOMPARE(findEdit->property("invalid").toBool(), false);
        QCOMPARE(count->text(), QString("3 / 3"));

        // Replace all is undone in one step.
#ifdef Q_OS_MACOS
        QTest::keyClick(findEdit, Qt::Key_F, Qt::ControlModifier | Qt::AltModifier);
#else
        QTest::keyClick(findEdit, Qt::Key_H, Qt::ControlModifier);
#endif
        QVERIFY(replaceEdit->isVisible());
        type(replaceEdit, "label");
        shot(w.window, "editor-find-dark");
        Theme::instance().apply(Theme::Mode::Light);
        shot(w.window, "editor-find-light");
        Theme::instance().apply(Theme::Mode::Dark);
        child<QPushButton>(bar, "replaceAllButton")->click();
        QCOMPARE(editor->toPlainText(), QString("SELECT id, label FROM users;\nSELECT label FROM user_names;\n-- label"));
        QCOMPARE(count->text(), QString("3 件を置換しました"));
        editor->undo();
        QCOMPARE(editor->toPlainText(), original);
        QVERIFY(!editor->document()->isUndoAvailable());
        QCOMPARE(count->text(), QString("3 件"));

        // Replace one match, with a capture group.
        child<QToolButton>(bar, "findRegexButton")->click();
        type(findEdit, "(\\w+)_names");
        QCOMPARE(count->text(), QString("1 / 1"));
        type(replaceEdit, "$1_labels");
        QTest::keyClick(replaceEdit, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString("SELECT id, name FROM users;\nSELECT name FROM user_labels;\n-- name"));
        QCOMPARE(count->text(), QString("一致なし"));

        // Esc closes the bar from inside it and from the editor.
        QTest::keyClick(replaceEdit, Qt::Key_Escape);
        QVERIFY(!bar->isVisible());
        QCOMPARE(QApplication::focusWidget(), editor);
        w.tab->showFind();
        QVERIFY(bar->isVisible());
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_Escape);
        QVERIFY(!bar->isVisible());

        // Ctrl+F in a table tab still belongs to its row filter.
        emit w.ctx->openTableRequested("items");
        auto *workTabs = child<QTabWidget>(w.window, "workTabs");
        auto *table = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(table);
        auto *dataTable = child<QTableView>(table, "dataTable");
        dataTable->setFocus();
        QVERIFY(!child<QWidget>(table, "filterBar")->isVisible());
        QTest::keyClick(dataTable, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(child<QWidget>(table, "filterBar")->isVisible());
        QVERIFY(!bar->isVisible());
        workTabs->setCurrentWidget(w.tab);
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(bar->isVisible());
    }

    void queryTabSaysWhenItShowsOnlyTheFirstRows()
    {
        // The smallest limit the settings allow, and two rows more than that.
        auto session = openSession("mage_e2e_a", {"CREATE TABLE n (id INT PRIMARY KEY);",
                                                   "SET SESSION cte_max_recursion_depth = 2000;",
                                                   "INSERT INTO n WITH RECURSIVE s (i) AS (SELECT 1 UNION ALL SELECT i + 1 "
                                                   "FROM s WHERE i < 1002) SELECT i FROM s;"});
        QTemporaryDir dir;
        QueryStore queries(dir.filePath("queries.json"));
        WorkspaceContext ctx(session.get(), &queries);
        QCoreApplication::setOrganizationName("MageTest");
        AppSettings::setResultRowLimit(1000);
        SqlEditorTab tab(&ctx);
        tab.resize(900, 600);
        tab.show();
        auto *info = child<QLabel>(&tab, "resultInfoLabel");

        tab.editor()->setPlainText("SELECT id FROM n ORDER BY id");
        tab.runAll();
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isRunning(), 15000);
        QCOMPARE(tab.resultModel()->rowCount(), 1000);
        QVERIFY2(info->text().startsWith(QString("先頭 1,000 行を表示しています（結果はそれより多くあります）")), qPrintable(info->text()));
        shot(&tab, "a-truncated");

        tab.editor()->setPlainText("SELECT id FROM n WHERE id <= 1000 ORDER BY id");
        tab.runAll();
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isRunning(), 15000);
        QCOMPARE(tab.resultModel()->rowCount(), 1000);
        QVERIFY2(info->text().startsWith(QString("1000 行")), qPrintable(info->text()));

        // Exporting a cut result offers to run the statement again and writes every row.
        tab.editor()->setPlainText("SELECT id FROM n ORDER BY id");
        tab.runAll();
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isRunning(), 15000);
        const QString all = dir.filePath("all.csv");
        answerNextMessageBox("exportAllButton", "a-export-truncated");
        tab.exportResultTo(all, RowFormat::Csv);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(all), 15000);
        QByteArray expected("id\n");
        for (int i = 1; i <= 1002; ++i)
            expected += QByteArray::number(i) + '\n';
        QCOMPARE(fileBytes(all), expected);

        const QString shown = dir.filePath("shown.json");
        answerNextMessageBox("exportShownButton");
        tab.exportResultTo(shown, RowFormat::Json);
        QCOMPARE(fileBytes(shown).count("\"id\""), 1000);
        QVERIFY(fileBytes(shown).endsWith("        \"id\": 1000\n    }\n]\n"));
        QSettings().remove("resultRowLimit");
    }

    void leftPaneExportsTablesToFiles()
    {
        auto owned = openSession("mage_e2e_a", {"CREATE TABLE t1 (id INT PRIMARY KEY, name VARCHAR(20));",
                                                 "INSERT INTO t1 VALUES (1, 'a,b'), (2, NULL);",
                                                 "CREATE TABLE t2 (v INT);", "INSERT INTO t2 VALUES (7);"});
        MainWindow window(owned.release());
        window.show();
        auto *left = window.findChild<LeftPane *>();
        QVERIFY(left);
        QTemporaryDir dir;
        left->exportTablesAsRows({"t1", "t2"}, RowFormat::Csv, {dir.filePath("t1.csv"), dir.filePath("t2.csv")});
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dir.filePath("t2.csv")), 15000);
        QCOMPARE(fileBytes(dir.filePath("t1.csv")), QByteArray("id,name\n1,\"a,b\"\n2,\n"));
        QCOMPARE(fileBytes(dir.filePath("t2.csv")), QByteArray("v\n7\n"));
    }

    void leftPaneExportsAndImportsTheDatabaseAsSql()
    {
        auto owned = openSession("mage_e2e_a", {"CREATE TABLE t1 (id INT PRIMARY KEY, name VARCHAR(20));",
                                                 "INSERT INTO t1 VALUES (1, 'it''s'), (2, NULL);",
                                                 "CREATE VIEW v1 AS SELECT id FROM t1;"});
        DbSession *session = owned.get();
        MainWindow window(owned.release());
        window.resize(1100, 700);
        window.show();
        auto *left = window.findChild<LeftPane *>();
        QVERIFY(left);
        auto *tree = child<QTreeView>(&window, "objectTree");
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(tree->model(), "t1"), 15000);

        // Right-click below the tables: the database-wide actions.
        QStringList actions;
        QTimer::singleShot(0, this, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            QVERIFY2(menu, "no menu is open");
            for (QAction *a : menu->actions())
                if (!a->isSeparator() && !a->text().isEmpty())
                    actions << a->text();
            shot(menu, "a-database-menu");
            menu->close();
        });
        emit tree->customContextMenuRequested(QPoint(20, tree->viewport()->height() - 5));
        QCOMPARE(actions.mid(actions.size() - 2),
                 QStringList({"SQL ファイルをインポート…", "データベース全体をエクスポート（SQL）…"}));

        QTemporaryDir dir;
        const QString path = dir.filePath("db.sql");
        left->exportSql({}, path);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 15000);
        const QByteArray dump = fileBytes(path);
        QVERIFY(dump.contains("INSERT INTO `t1` (`id`, `name`) VALUES\n(1,'it\\'s'),\n(2,NULL);\n"));
        QVERIFY(dump.contains("DROP VIEW IF EXISTS `v1`;"));

        QList<QueryResult> dropped;
        session->execBatch({"DROP VIEW v1;", "DROP TABLE t1;"}, false, this, [&](const QList<QueryResult> &r) { dropped = r; });
        QTRY_COMPARE_WITH_TIMEOUT(dropped.size(), 2, 15000);
        QVERIFY2(dropped.last().ok(), qPrintable(dropped.last().error));
        left->reload();
        QTRY_VERIFY_WITH_TIMEOUT(!modelContains(tree->model(), "t1"), 15000);

        left->importSqlFile(path);
        QMessageBox *result = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((result = window.findChild<QMessageBox *>("transferResultBox")), 15000);
        QCOMPARE(result->text(), QString("15 文を実行しました。"));
        shot(result, "a-import-done");
        result->accept();
        // The tree was reloaded by the import itself.
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(tree->model(), "t1") && modelContains(tree->model(), "v1"), 15000);
        QueryResult rows;
        session->exec("SELECT GROUP_CONCAT(CONCAT(id, ':', IFNULL(name, 'NULL')) ORDER BY id) FROM v1 JOIN t1 USING (id)", this,
                      [&](const QueryResult &r) { rows = r; });
        QTRY_VERIFY_WITH_TIMEOUT(rows.hasResultSet || !rows.ok(), 15000);
        QVERIFY2(rows.ok(), qPrintable(rows.error));
        QCOMPARE(rows.rows[0][0].toString(), QString("1:it's,2:NULL"));

        // A script that fails says where.
        QFile bad(dir.filePath("bad.sql"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("CREATE TABLE t2 (id INT);\nINSERT INTO nowhere VALUES (1);\n");
        bad.close();
        left->importSqlFile(bad.fileName());
        QTRY_VERIFY_WITH_TIMEOUT((result = window.findChild<QMessageBox *>("transferResultBox")), 15000);
        QVERIFY2(result->text().startsWith(QString("2 番目の文（2 行目）でエラーが発生しました。それより前の 1 文は実行済みです。\n\n"
                                                   "ERROR 1146: Table 'mage_e2e_a.nowhere' doesn't exist")),
                 qPrintable(result->text()));
        shot(result, "a-import-error");
        result->accept();
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(tree->model(), "t2"), 15000);
    }

private:
    // An open session on the test server with `database` freshly created and selected.
    std::unique_ptr<DbSession> openSession(const QString &database, const QStringList &setup = {})
    {
        ConnectionConfig config;
        config.id = "e2e";
        config.name = "e2e";
        config.host = m_server[0];
        config.port = m_server[1].toInt();
        config.user = m_server[2];
        config.password = m_server.mid(3).join(':');
        auto session = std::make_unique<DbSession>(config);
        QString error = "pending";
        session->open(this, [&](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&] { return error != "pending"; }, 15000) || !error.isEmpty())
            qFatal("cannot open the test session: %s", qPrintable(error));
        QStringList statements{QStringLiteral("DROP DATABASE IF EXISTS `%1`;").arg(database),
                               QStringLiteral("CREATE DATABASE `%1`;").arg(database), QStringLiteral("USE `%1`;").arg(database)};
        statements << setup;
        QList<QueryResult> results;
        session->execBatch(statements, false, this, [&](const QList<QueryResult> &r) { results = r; });
        if (!QTest::qWaitFor([&] { return !results.isEmpty(); }, 15000) || !results.last().ok())
            qFatal("test setup failed: %s", qPrintable(results.isEmpty() ? QString("timeout") : results.last().error));
        return session;
    }

    static QByteArray fileBytes(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<cannot open>");
    }

    // Clicks the named button of the message box that the next modal call opens.
    void answerNextMessageBox(const char *button, const QString &shotName = {})
    {
        QTimer::singleShot(0, this, [this, button, shotName] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY2(box, "no message box is open");
            if (!shotName.isEmpty())
                shot(box, shotName);
            child<QPushButton>(box, button)->click();
        });
    }
};

QTEST_MAIN(TestE2E)
#include "tst_e2e.moc"
