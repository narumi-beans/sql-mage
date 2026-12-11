// The real windows on an SQLite file: registering PostgreSQL and SQLite connections, then the
// workspace (sidebar, table tab, filter, edit and commit, read-only structure, DDL, SQL editor).
// Needs no server; workspaceOnPostgres also runs when MAGE_TEST_POSTGRES is set, and
// workspaceOnSqlServer and openDatabaseDialogOnSqlServer when MAGE_TEST_SQLSERVER is.
#include "core/ConnectionStore.h"
#include "core/TableEditModel.h"
#include "db/DbSession.h"
#include "ui/CodeEditor.h"
#include "ui/ConnectionDialogs.h"
#include "ui/FilterRowWidget.h"
#include "ui/MainWindow.h"
#include "ui/MageWalker.h"
#include "ui/SqlEditorTab.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"
#include "ui/WorkspaceContext.h"

#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QComboBox>
#include <QListView>
#include <QHeaderView>
#include <QtTest>

namespace {

template <typename T>
T *child(QObject *root, const char *name)
{
    T *w = root->findChild<T *>(QString::fromLatin1(name));
    if (!w)
        qFatal("missing widget %s", name);
    return w;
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

class TestSqliteUi : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_dir;

    // A database file with a keyed table, a keyless one and a view.
    QString sampleFile()
    {
        const QString path = m_dir.filePath("ui.sqlite");
        QFile::remove(path);
        QFile file(path);
        file.open(QIODevice::WriteOnly);
        file.close();
        ConnectionConfig c;
        c.dbType = DbType::Sqlite;
        c.filePath = path;
        DbSession session(c);
        QString error = "pending";
        session.open(this, [&](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&] { return error != "pending"; }, 15000) || !error.isEmpty())
            return {};
        QList<QueryResult> results;
        session.execBatch({"CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, email TEXT);",
                           "CREATE INDEX users_name ON users (name);",
                           "CREATE VIEW names AS SELECT name FROM users;",
                           "INSERT INTO users (name, email) VALUES ('alice', 'a@x'), ('bob', 'b@x'), ('carol', NULL);"},
                          false, this, [&](const QList<QueryResult> &r) { results = r; });
        if (!QTest::qWaitFor([&] { return !results.isEmpty(); }, 15000))
            return {};
        for (const QueryResult &r : results)
            if (!r.ok())
                return {};
        return path;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        Theme::instance().apply(Theme::Mode::Dark);
    }

    void chooserOffersEveryType()
    {
        ConnectionStore store(m_dir.filePath("chooser.json"));
        NewConnectionDialog dialog(&store);
        dialog.show();
        auto *create = child<QPushButton>(&dialog, "createButton");
        QVERIFY(!create->isEnabled());
        for (const char *name : {"typeMySqlButton", "typePostgresButton", "typeSqliteButton", "typeSqlServerButton"})
            QVERIFY2(child<QToolButton>(&dialog, name)->isVisible(), name);
        child<QToolButton>(&dialog, "typePostgresButton")->click();
        QCOMPARE(dialog.selectedType(), DbType::PostgreSql);
        QVERIFY(create->isEnabled());
        child<QToolButton>(&dialog, "typeSqliteButton")->click();
        QCOMPARE(dialog.selectedType(), DbType::Sqlite);
        child<QToolButton>(&dialog, "typeSqlServerButton")->click();
        QCOMPARE(dialog.selectedType(), DbType::SqlServer);
        create->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    void sqlServerFormIsTcpOnly()
    {
        ConnectionStore store(m_dir.filePath("ms.json"));
        ConnectionConfig initial;
        initial.dbType = DbType::SqlServer;
        initial.port = ConnectionConfig::defaultPort(DbType::SqlServer);
        MySqlConnectionDialog dialog(&store, initial);
        dialog.show();
        QVERIFY(dialog.windowTitle().contains("SQL Server"));
        QCOMPARE(child<QLineEdit>(&dialog, "portEdit")->text(), QString("1433"));
        auto *hostType = child<QComboBox>(&dialog, "hostTypeCombo");
        QCOMPARE(hostType->count(), 1);
        QVERIFY(!hostType->isEnabled());
    }

    void postgresFormSavesItsType()
    {
        ConnectionStore store(m_dir.filePath("pg.json"));
        ConnectionConfig initial;
        initial.dbType = DbType::PostgreSql;
        initial.port = ConnectionConfig::defaultPort(DbType::PostgreSql);
        MySqlConnectionDialog dialog(&store, initial);
        dialog.show();
        QVERIFY(dialog.windowTitle().contains("PostgreSQL"));
        QVERIFY(child<QLabel>(&dialog, "titleLabel")->text().contains("PostgreSQL"));
        QCOMPARE(child<QLineEdit>(&dialog, "portEdit")->text(), QString("5432"));
        child<QLineEdit>(&dialog, "nameEdit")->setText("PG");
        child<QLineEdit>(&dialog, "portEdit")->clear();
        child<QPushButton>(&dialog, "saveButton")->click();
        QCOMPARE(dialog.outcome(), MySqlConnectionDialog::Outcome::Saved);
        QCOMPARE(store.connections().size(), 1);
        QCOMPARE(store.connections().first().dbType, DbType::PostgreSql);
        QCOMPARE(store.connections().first().port, 5432);

        // The type survives a reload of the file.
        ConnectionStore reread(m_dir.filePath("pg.json"));
        QVERIFY(reread.load());
        QCOMPARE(reread.connections().size(), 1);
        QCOMPARE(reread.connections().first().dbType, DbType::PostgreSql);
    }

    void sqliteFormSavesTheFile()
    {
        const QString path = sampleFile();
        QVERIFY(!path.isEmpty());
        ConnectionStore store(m_dir.filePath("sqlite.json"));
        SqliteConnectionDialog dialog(&store, ConnectionConfig{});
        dialog.show();
        // No name: refused with a message box, which runs its own loop.
        bool warned = false;
        QTimer::singleShot(0, this, [&] {
            if (QWidget *box = QApplication::activeModalWidget(); box && box != &dialog) {
                warned = true;
                box->close();
            }
        });
        child<QPushButton>(&dialog, "sqliteConnectButton")->click();
        QVERIFY(warned);
        QCOMPARE(dialog.outcome(), SqliteConnectionDialog::Outcome::Cancelled);

        child<QLineEdit>(&dialog, "sqliteNameEdit")->setText("Local file");
        child<QLineEdit>(&dialog, "sqliteFileEdit")->setText(QDir::toNativeSeparators(path));
        child<QPushButton>(&dialog, "sqliteConnectButton")->click();
        QCOMPARE(dialog.outcome(), SqliteConnectionDialog::Outcome::SavedAndConnect);
        ConnectionStore reread(m_dir.filePath("sqlite.json"));
        QVERIFY(reread.load());
        QCOMPARE(reread.connections().size(), 1);
        QCOMPARE(reread.connections().first().dbType, DbType::Sqlite);
        QCOMPARE(reread.connections().first().filePath, path);
    }

    void workspaceOnSqlite()
    {
        const QString path = sampleFile();
        QVERIFY(!path.isEmpty());
        ConnectionConfig config;
        config.name = "lite";
        config.dbType = DbType::Sqlite;
        config.filePath = path;
        auto *session = new DbSession(config);
        QString error = "pending";
        session->open(this, [&](const QString &e) { error = e; });
        QTRY_VERIFY_WITH_TIMEOUT(error != "pending", 15000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(session->database(), QString("main"));

        auto *window = new MainWindow(session);
        window->show();
        auto *ctx = window->findChild<WorkspaceContext *>();
        QVERIFY(ctx);
        QCOMPARE(ctx->dbType(), DbType::Sqlite);
        auto *objectTree = child<QTreeView>(window, "objectTree");
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(objectTree->model(), "users"), 15000);
        QVERIFY(modelContains(objectTree->model(), "names"));
        QVERIFY(child<QLabel>(window, "statusLabel")->text().contains("SQLite"));

        // Table tab: rows, filter, an edit committed through the grid.
        emit ctx->openTableRequested("users");
        auto *workTabs = child<QTabWidget>(window, "workTabs");
        auto *users = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(users);
        auto *grid = child<QTableView>(users, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);

        child<QToolButton>(users, "toggleFilterButton")->click();
        auto *row = users->findChild<FilterRowWidget *>();
        QVERIFY(row);
        row->setColumn("name");
        child<QLineEdit>(row, "valueEdit")->setText("bob");
        child<QPushButton>(row, "applyButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        child<QPushButton>(users, "filterClearButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);

        QVERIFY(grid->model()->setData(grid->model()->index(0, 1), "alicia", Qt::EditRole));
        QVERIFY(users->hasPendingChanges());
        users->commitChanges();
        QTRY_VERIFY_WITH_TIMEOUT(!users->hasPendingChanges(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(0, 1).data().toString(), QString("alicia"), 15000);

        // Structure: shown, not editable, no triggers button; the index is listed.
        auto *footer = child<QFrame>(users, "tableFooter");
        const int dataFooterWidth = footer->layout()->minimumSize().width();
        child<QToolButton>(users, "structureTabButton")->click();
        // The data-only buttons give way, so the footer needs no more room than on the data tab.
        QVERIFY(!child<QToolButton>(users, "toggleFilterButton")->isVisible());
        QVERIFY(!child<QToolButton>(users, "nextPageButton")->isVisible());
        const int structureFooterWidth = footer->layout()->minimumSize().width();
        QVERIFY2(structureFooterWidth <= dataFooterWidth,
                 qPrintable(QStringLiteral("%1 > %2").arg(structureFooterWidth).arg(dataFooterWidth)));
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(1, 1).data().toString(), QString("name"), 15000);
        QCOMPARE(grid->model()->index(1, 2).data().toString(), QString("TEXT"));
        QVERIFY(!(grid->model()->flags(grid->model()->index(1, 1)) & Qt::ItemIsEditable));
        QVERIFY(!child<QPushButton>(users, "triggersButton")->isVisible());
        child<QPushButton>(users, "ddlButton")->click();
        QPlainTextEdit *ddl = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((ddl = users->findChild<QPlainTextEdit *>("ddlText")), 15000);
        QVERIFY2(ddl->toPlainText().startsWith("CREATE TABLE users"), qPrintable(ddl->toPlainText()));
        QVERIFY(ddl->toPlainText().contains("CREATE INDEX users_name"));
        ddl->window()->close();
        child<QToolButton>(users, "indexTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        QVERIFY(modelContains(grid->model(), "users_name"));

        // SQL editor: runs against the file, the trigger body stays one statement.
        emit ctx->openSqlRequested("SELECT name FROM users WHERE email IS NULL;");
        auto *editor = qobject_cast<SqlEditorTab *>(workTabs->currentWidget());
        QVERIFY(editor);
        QSignalSpy finished(editor, &SqlEditorTab::finished);
        auto *walker = window->findChild<MageWalker *>();
        QVERIFY(walker);
        walker->advance(8000);
        QVERIFY(walker->act() != MageWalker::Act::SqlSuccess);
        child<QPushButton>(editor, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(walker->act(), MageWalker::Act::SqlSuccess);
        auto *results = child<QTableView>(editor, "resultTable");
        QCOMPARE(results->model()->rowCount(), 1);
        QCOMPARE(results->model()->index(0, 0).data().toString(), QString("carol"));

        // A failure part way through is the result shown, not the result set before it.
        editor->editor()->setPlainText("SELECT 1 AS a; SELEC broken; SELECT 2 AS b;");
        child<QPushButton>(editor, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 15000);
        QCOMPARE(walker->act(), MageWalker::Act::SqlError);
        auto *resultTabs = child<QTabBar>(editor, "resultTabs");
        QCOMPARE(resultTabs->count(), 2);
        QCOMPARE(resultTabs->currentIndex(), 1);
        QVERIFY(child<QLabel>(editor, "resultInfoLabel")->text().startsWith("エラー"));

        // Not closed: an unsaved query tab would ask about its text. The process ends with the test.
    }

    // The same window on PostgreSQL; MAGE_TEST_POSTGRES=host:port:user:password[:database].
    void workspaceOnPostgres()
    {
        const QStringList server = qEnvironmentVariable("MAGE_TEST_POSTGRES").split(':');
        if (server.size() < 4)
            QSKIP("MAGE_TEST_POSTGRES is not set");
        ConnectionConfig config;
        config.name = "pg";
        config.dbType = DbType::PostgreSql;
        config.host = server[0];
        config.port = server[1].toInt();
        config.user = server[2];
        config.password = server[3];
        config.database = server.value(4, "postgres");
        auto *session = new DbSession(config);
        QString error = "pending";
        session->open(this, [&](const QString &e) { error = e; });
        QTRY_VERIFY_WITH_TIMEOUT(error != "pending", 15000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QList<QueryResult> fixture;
        session->execBatch({"DROP SCHEMA IF EXISTS mage_ui CASCADE;", "CREATE SCHEMA mage_ui;",
                            "CREATE TABLE mage_ui.items (id int GENERATED ALWAYS AS IDENTITY PRIMARY KEY, name text NOT NULL, "
                            "price numeric(8,2) DEFAULT 0);",
                            "INSERT INTO mage_ui.items (name, price) VALUES ('pen', 1.5), ('ink', 3);"},
                           false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY2(fixture.last().ok(), qPrintable(fixture.last().error));

        auto *window = new MainWindow(session);
        window->show();
        auto *ctx = window->findChild<WorkspaceContext *>();
        bool used = false;
        session->useDatabase("mage_ui", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);
        QCOMPARE(session->database(), QString("mage_ui"));
        auto *objectTree = child<QTreeView>(window, "objectTree");
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(objectTree->model(), "items"), 15000);
        const QString status = child<QLabel>(window, "statusLabel")->text();
        QVERIFY(status.contains("PostgreSQL"));
        // The database the connection is fixed to, then the schema.
        QVERIFY2(status.contains(QStringLiteral(" : pg : %1 : mage_ui").arg(config.database)), qPrintable(status));

        emit ctx->openTableRequested("items");
        auto *workTabs = child<QTabWidget>(window, "workTabs");
        auto *items = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        QVERIFY(grid->model()->setData(grid->model()->index(1, 2), "4.25", Qt::EditRole));
        items->commitChanges();
        QTRY_VERIFY_WITH_TIMEOUT(!items->hasPendingChanges(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(1, 2).data().toString(), QString("4.25"), 15000);

        child<QToolButton>(items, "structureTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(2, 1).data().toString(), QString("price"), 15000);
        QCOMPARE(grid->model()->index(2, 2).data().toString(), QString("numeric(8,2)"));
        QVERIFY(!(grid->model()->flags(grid->model()->index(2, 1)) & Qt::ItemIsEditable));
        child<QPushButton>(items, "ddlButton")->click();
        QPlainTextEdit *ddl = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((ddl = items->findChild<QPlainTextEdit *>("ddlText")), 15000);
        QVERIFY2(ddl->toPlainText().contains("CREATE TABLE"), qPrintable(ddl->toPlainText()));
        ddl->window()->close();

        emit ctx->openSqlRequested("SELECT name FROM items WHERE price > 2;");
        auto *editor = qobject_cast<SqlEditorTab *>(workTabs->currentWidget());
        QVERIFY(editor);
        QSignalSpy finished(editor, &SqlEditorTab::finished);
        child<QPushButton>(editor, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(child<QTableView>(editor, "resultTable")->model()->index(0, 0).data().toString(), QString("ink"));

        bool dropped = false;
        session->exec("DROP SCHEMA mage_ui CASCADE;", this, [&](const QueryResult &) { dropped = true; });
        QTRY_VERIFY_WITH_TIMEOUT(dropped, 15000);
    }

    // The open-database dialog on SQL Server: a selector for the server's databases above the
    // schemas of the picked one; MAGE_TEST_SQLSERVER=host:port:user:password[:database].
    void openDatabaseDialogOnSqlServer()
    {
        const QStringList server = qEnvironmentVariable("MAGE_TEST_SQLSERVER").split(':');
        if (server.size() < 4)
            QSKIP("MAGE_TEST_SQLSERVER is not set");
        ConnectionConfig config;
        config.name = "ms";
        config.dbType = DbType::SqlServer;
        config.host = server[0];
        config.port = server[1].toInt();
        config.user = server[2];
        config.password = server[3];
        config.database = server.value(4, "master");
        DbSession session(config);
        QString error = "pending";
        session.open(this, [&](const QString &e) { error = e; });
        QTRY_VERIFY_WITH_TIMEOUT(error != "pending", 15000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QList<QueryResult> fixture;
        session.execBatch({"DROP SCHEMA IF EXISTS mage_dlg;", "CREATE SCHEMA mage_dlg;"}, false, this,
                          [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY2(fixture.last().ok(), qPrintable(fixture.last().error));

        OpenDatabaseDialog dialog(&session);
        dialog.show();
        auto *combo = dialog.findChild<QComboBox *>();
        QVERIFY(combo);
        auto *list = child<QListView>(&dialog, "databaseList");
        auto *create = child<QPushButton>(&dialog, "newDatabaseButton");
        // The connection's own database is selected first, with its schemas below.
        QTRY_VERIFY_WITH_TIMEOUT(combo->count() > 1 && combo->findText("tempdb") >= 0, 15000);
        QCOMPARE(combo->currentText(), session.serverInfo().connectedDatabase);
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(list->model(), "mage_dlg"), 15000);
        QVERIFY(create->isEnabled());

        // Another database: its schemas replace the list and creating one is off.
        combo->setCurrentText("tempdb");
        QTRY_VERIFY_WITH_TIMEOUT(!modelContains(list->model(), "mage_dlg") && modelContains(list->model(), "dbo"), 15000);
        QVERIFY(!create->isEnabled());
        child<QPushButton>(&dialog, "openButton")->click();
        QCOMPARE(dialog.selectedServerDatabase(), QString("tempdb"));
        QCOMPARE(dialog.selectedDatabase(), QString("dbo"));

        session.execBatch({"DROP SCHEMA IF EXISTS mage_dlg;"}, false, this, [&](const QList<QueryResult> &) {});
    }

    // The same window on SQL Server; MAGE_TEST_SQLSERVER=host:port:user:password[:database].
    void workspaceOnSqlServer()
    {
        const QStringList server = qEnvironmentVariable("MAGE_TEST_SQLSERVER").split(':');
        if (server.size() < 4)
            QSKIP("MAGE_TEST_SQLSERVER is not set");
        ConnectionConfig config;
        config.name = "ms";
        config.dbType = DbType::SqlServer;
        config.host = server[0];
        config.port = server[1].toInt();
        config.user = server[2];
        config.password = server[3];
        config.database = server.value(4, "master");
        auto *session = new DbSession(config);
        QString error = "pending";
        session->open(this, [&](const QString &e) { error = e; });
        QTRY_VERIFY_WITH_TIMEOUT(error != "pending", 15000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QList<QueryResult> fixture;
        session->execBatch({"DROP TABLE IF EXISTS mage_ui.items;", "DROP SCHEMA IF EXISTS mage_ui;", "CREATE SCHEMA mage_ui;",
                            "CREATE TABLE mage_ui.items (id int IDENTITY(1,1) PRIMARY KEY, name nvarchar(50) NOT NULL, "
                            "price decimal(8,2) DEFAULT 0);",
                            "INSERT INTO mage_ui.items (name, price) VALUES (N'pen', 1.5), (N'ink', 3), (N'紙', 7);"},
                           false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY2(fixture.last().ok(), qPrintable(fixture.last().error));

        auto *window = new MainWindow(session);
        window->show();
        auto *ctx = window->findChild<WorkspaceContext *>();
        QCOMPARE(ctx->dbType(), DbType::SqlServer);
        bool used = false;
        session->useDatabase("mage_ui", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);
        QCOMPARE(session->database(), QString("mage_ui"));
        auto *objectTree = child<QTreeView>(window, "objectTree");
        QTRY_VERIFY_WITH_TIMEOUT(modelContains(objectTree->model(), "items"), 15000);
        const QString status = child<QLabel>(window, "statusLabel")->text();
        QVERIFY2(status.contains("SQL Server") && status.contains(QStringLiteral(" : ms : %1 : mage_ui").arg(config.database)),
                 qPrintable(status));

        emit ctx->openTableRequested("items");
        auto *workTabs = child<QTabWidget>(window, "workTabs");
        auto *items = qobject_cast<TableTab *>(workTabs->currentWidget());
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        QCOMPARE(grid->model()->index(2, 1).data().toString(), QString("紙"));

        // Filter, then an edit committed through the grid.
        child<QToolButton>(items, "toggleFilterButton")->click();
        auto *row = items->findChild<FilterRowWidget *>();
        QVERIFY(row);
        row->setColumn("name");
        child<QLineEdit>(row, "valueEdit")->setText("ink");
        child<QPushButton>(row, "applyButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        QCOMPARE(grid->model()->index(0, 1).data().toString(), QString("ink"));
        child<QPushButton>(items, "filterClearButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        QVERIFY(grid->model()->setData(grid->model()->index(1, 2), "4.25", Qt::EditRole));
        items->commitChanges();
        QTRY_VERIFY_WITH_TIMEOUT(!items->hasPendingChanges(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(1, 2).data().toString(), QString("4.25"), 15000);

        // Sorting runs the OFFSET/FETCH paging with another order.
        emit grid->horizontalHeader()->sectionClicked(2);  // ascending
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(0, 1).data().toString(), QString("pen"), 15000);
        emit grid->horizontalHeader()->sectionClicked(2);  // descending
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(0, 1).data().toString(), QString("紙"), 15000);
        QCOMPARE(grid->model()->index(1, 1).data().toString(), QString("ink"));

        child<QToolButton>(items, "structureTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(2, 1).data().toString(), QString("price"), 15000);
        QCOMPARE(grid->model()->index(2, 2).data().toString(), QString("decimal(8,2)"));
        QVERIFY(!(grid->model()->flags(grid->model()->index(2, 1)) & Qt::ItemIsEditable));
        child<QPushButton>(items, "ddlButton")->click();
        QPlainTextEdit *ddl = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((ddl = items->findChild<QPlainTextEdit *>("ddlText")), 15000);
        QVERIFY2(ddl->toPlainText().contains("CREATE TABLE [mage_ui].[items]"), qPrintable(ddl->toPlainText()));
        ddl->window()->close();
        child<QToolButton>(items, "indexTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);

        emit ctx->openSqlRequested("SELECT name FROM mage_ui.items WHERE price > 2 ORDER BY id;");
        auto *editor = qobject_cast<SqlEditorTab *>(workTabs->currentWidget());
        QVERIFY(editor);
        QSignalSpy finished(editor, &SqlEditorTab::finished);
        child<QPushButton>(editor, "runButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(child<QTableView>(editor, "resultTable")->model()->index(0, 0).data().toString(), QString("ink"));

        bool dropped = false;
        session->execBatch({"DROP TABLE mage_ui.items;", "DROP SCHEMA mage_ui;"}, false, this,
                           [&](const QList<QueryResult> &) { dropped = true; });
        QTRY_VERIFY_WITH_TIMEOUT(dropped, 15000);
    }
};

QTEST_MAIN(TestSqliteUi)
#include "tst_sqlite_ui.moc"
