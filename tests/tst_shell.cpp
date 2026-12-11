// The application shell: menu bar, edit commands, About, licences and settings.
// MAGE_TEST_MYSQL=host:port:user:password (the workspace tests are skipped when unset).
// MAGE_E2E_SHOTS=<dir> additionally saves screenshots there.
#include "core/AppSettings.h"
#include "core/ConnectionStore.h"
#include "core/RowFormat.h"
#include "db/DbSession.h"
#include "ui/AboutDialog.h"
#include "ui/HelpDialog.h"
#include "ui/AppMenu.h"
#include "ui/CodeEditor.h"
#include "ui/ConnectionDialogs.h"
#include "ui/EditCommands.h"
#include "ui/FilterRowWidget.h"
#include "ui/IndexDialog.h"
#include "ui/LeftPane.h"
#include "ui/Launcher.h"
#include "ui/MageWalker.h"
#include "ui/MainWindow.h"
#include "ui/SettingsDialog.h"
#include "ui/SqlEditorTab.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"
#include <QDateTime>
#include <QImage>
#include <QSplitter>
#include <QTextBrowser>
#include <QTimeZone>
#include <time.h>
#include <QStyle>
#include "ui/WorkTabs.h"
#include "ui/WorkspaceContext.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QFileDialog>
#include <QInputDialog>
#include <QScopeGuard>
#include <QTabBar>
#include <QContextMenuEvent>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QtTest>
#include <memory>

namespace {

template <typename T>
T *child(QWidget *root, const char *name)
{
    T *w = root->findChild<T *>(QString::fromLatin1(name));
    if (!w)
        qFatal("missing widget %s", name);
    return w;
}

QStringList menuTitles(const QMenuBar *bar)
{
    QStringList titles;
    for (const QAction *action : bar->actions())
        titles << action->text();
    return titles;
}

QMenu *menu(const QMenuBar *bar, const QString &title)
{
    for (const QAction *action : bar->actions())
        if (action->text() == title)
            return action->menu();
    return nullptr;
}

// Every key bound below `window` by something other than its menu bar, with the binder's name.
QMultiHash<QKeySequence, QString> foreignBindings(QWidget *window, const QMenuBar *bar)
{
    QMultiHash<QKeySequence, QString> bindings;
    for (const QShortcut *shortcut : window->findChildren<QShortcut *>())
        if (shortcut->isEnabled())
            bindings.insert(shortcut->key(), QStringLiteral("QShortcut in %1").arg(shortcut->parent()->objectName()));
    for (const QAction *action : window->findChildren<QAction *>()) {
        if (bar->isAncestorOf(qobject_cast<QWidget *>(action->parent())) || action->parent() == bar)
            continue;
        for (const QKeySequence &key : action->shortcuts())
            bindings.insert(key, QStringLiteral("QAction \"%1\"").arg(action->text()));
    }
    return bindings;
}

// Answers the next modal message box and reports its text.
void answerNextMessageBox(QObject *context, QString *text)
{
    QTimer::singleShot(0, context, [text] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        *text = box->text();
        box->accept();
    });
}

// Right-clicks `pos` of `widget` and returns the items of the popup menu it raises, "(off)" marking a
// disabled one, then triggers the item named by `choose` ("submenu/item" for a submenu). No popup: empty list.
QStringList rightClick(QWidget *widget, const QPoint &pos, const QString &choose = {})
{
    QStringList items;
    QTimer::singleShot(0, widget, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            return;
        for (const QAction *a : menu->actions())
            if (!a->isSeparator())
                items << a->text() + (a->isEnabled() ? QString() : QString(" (off)"));
        QAction *target = nullptr;
        QMenu *level = menu;
        for (const QString &part : choose.split('/', Qt::SkipEmptyParts)) {
            target = nullptr;
            for (QAction *a : level->actions())
                if (a->text() == part)
                    target = a;
            QVERIFY2(target, qPrintable(part));
            level = target->menu();
        }
        if (target)
            target->trigger();
        menu->close();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, pos, widget->mapToGlobal(pos));
    QApplication::sendEvent(widget, &event);
    QTest::qWait(0);
    return items;
}

// The item of `menu` named by `path` ("submenu/item").
QAction *actionAt(QMenu *menu, const QString &path)
{
    QAction *target = nullptr;
    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
        target = nullptr;
        for (QAction *a : menu->actions())
            if (a->text() == part)
                target = a;
        if (!target)
            qFatal("missing menu item %s", qPrintable(part));
        if (target->menu())
            menu = target->menu();
    }
    return target;
}

// The preferences the SQL editor tabs write, put back to their defaults.
void clearEditorPreferences()
{
    QSettings settings;
    for (const char *key : {"resultRowLimit", "editorFontSize", "editorWrap", "editorShowWhitespace",
                            "editorHighlightLine", "formatIndent"})
        settings.remove(QString::fromLatin1(key));
}

// The preferences of the settings dialog's other pages and the export dialog, put back to their defaults.
void clearPreferences()
{
    clearEditorPreferences();
    QSettings settings;
    for (const char *key : {"pageSize", "confirmRowDelete", "completionEnabled", "footerMage", "safeMode", "export"})
        settings.remove(QString::fromLatin1(key));
}

void pick(QDialog *dialog, const char *name, const QVariant &data)
{
    if (auto *combo = dialog->findChild<QComboBox *>(QString::fromLatin1(name)))
        combo->setCurrentIndex(combo->findData(data));
}

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
}

// A stand-in for a widget such as TableTab: its own undo, offered through invokable slots.
class UndoHost : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    int undone = 0;
    bool available = true;
public slots:
    void undo() { ++undone; }
    bool canUndo() const { return available; }
};

}  // namespace

class TestShell : public QObject {
    Q_OBJECT
private:
    QStringList m_server;
    QTemporaryDir m_dir;
    DbSession *m_session = nullptr;
    MainWindow *m_window = nullptr;
    WorkspaceContext *m_ctx = nullptr;
    QTabWidget *m_tabs = nullptr;

    void shot(QWidget *w, const QString &name)
    {
        const QString dir = qEnvironmentVariable("MAGE_E2E_SHOTS");
        if (dir.isEmpty())
            return;
        QTest::qWait(100);
        w->grab().save(dir + '/' + name + ".png");
    }

    // A menu is grabbed without popping it up, which would take the keyboard from the next test.
    void shotMenu(QMenu *menu, const QString &name)
    {
        menu->ensurePolished();
        menu->resize(menu->sizeHint());
        shot(menu, name);
    }

    QAction *action(Command command) const { return AppMenu::instance().action(m_window, command); }

    void activate(QWidget *window)
    {
        window->show();
        window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window));
    }

    void execOk(const QString &sql)
    {
        QueryResult done;
        m_session->exec(sql, this, [&](const QueryResult &r) { done = r; });
        QTRY_VERIFY_WITH_TIMEOUT(done.ok() && !m_session->isBusy(), 15000);
    }

    QString scalar(const QString &sql)
    {
        QueryResult done;
        bool got = false;
        m_session->exec(sql, this, [&](const QueryResult &r) {
            done = r;
            got = true;
        });
        if (!QTest::qWaitFor([&] { return got; }, 15000))
            return {};
        return done.rows.value(0).value(0).toString();
    }

    // Presses `button` on every modal message box that appears while the timer lives (NoButton: the
    // destructive one; a box without it is rejected) and records their texts; the caller asserts on them afterwards.
    std::unique_ptr<QTimer> clickBoxes(QMessageBox::StandardButton button, QStringList *texts)
    {
        auto timer = std::make_unique<QTimer>();
        connect(timer.get(), &QTimer::timeout, this, [button, texts] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            *texts << box->text();
            QAbstractButton *target = nullptr;
            for (QAbstractButton *b : box->buttons())
                if (button == QMessageBox::NoButton ? box->buttonRole(b) == QMessageBox::DestructiveRole
                                                    : box->standardButton(b) == button)
                    target = b;
            if (target)
                target->click();
            else
                box->reject();  // an unexpected box must not hang the run
        });
        timer->start(10);
        return timer;
    }

    // Calls `act` on the next modal widget, once.
    std::unique_ptr<QTimer> onModal(const std::function<void(QWidget *)> &act)
    {
        auto timer = std::make_unique<QTimer>();
        connect(timer.get(), &QTimer::timeout, this, [act, t = timer.get()] {
            if (QWidget *w = QApplication::activeModalWidget()) {
                t->stop();
                act(w);
            }
        });
        timer->start(10);
        return timer;
    }

    // Answers the data export dialog by calling `choose` on it and pressing its OK button, and the box that offers
    // to export the rows beyond those shown with "all". Anything else modal that is a message box is rejected and its
    // text recorded in `problems`, so that a failing expectation cannot hang the run.
    std::unique_ptr<QTimer> driveExport(const std::function<void(QDialog *)> &choose, QStringList *problems)
    {
        auto timer = std::make_unique<QTimer>();
        connect(timer.get(), &QTimer::timeout, this, [choose, problems] {
            QWidget *w = QApplication::activeModalWidget();
            if (!w)
                return;
            if (auto *dialog = qobject_cast<QDialog *>(w); dialog && dialog->objectName() == "exportDialog") {
                choose(dialog);
                auto *buttons = dialog->findChild<QDialogButtonBox *>();
                if (buttons && buttons->button(QDialogButtonBox::Ok)->isEnabled()) {
                    buttons->button(QDialogButtonBox::Ok)->click();
                } else {
                    *problems << "OK is disabled";
                    dialog->reject();
                }
            } else if (w->objectName() == "exportTruncatedBox") {
                w->findChild<QPushButton *>("exportAllButton")->click();
            } else if (auto *box = qobject_cast<QMessageBox *>(w)) {
                *problems << box->text();
                box->reject();
            }
        });
        timer->start(10);
        return timer;
    }

    static void clickHeader(QHeaderView *header, int section)
    {
        QTest::mouseClick(header->viewport(), Qt::LeftButton, {},
                          QPoint(header->sectionViewportPosition(section) + 5, header->height() / 2));
    }

    TableTab *openItems()
    {
        emit m_ctx->openTableRequested("items");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        if (tab && QTest::qWaitFor([&] { return child<QTableView>(tab, "dataTable")->model()->rowCount() == 3; }, 15000))
            return tab;
        return nullptr;
    }

    void closeAllTabs()
    {
        for (TableTab *tab : m_window->findChild<WorkTabs *>()->tableTabs())
            tab->discardChanges();
        while (m_tabs->count() > 0)
            m_window->findChild<WorkTabs *>()->closeCurrentTab();
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("MageTest");
        QCoreApplication::setApplicationName("MageShellTest");
        QCoreApplication::setApplicationVersion("9.8.7");
        QSettings().clear();
        QLocale::setDefault(QLocale(QLocale::Japanese, QLocale::Japan));
        // One bar per window, as on Windows and Linux; the last test switches to the macOS layout.
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);
        Theme::instance().apply(Theme::Mode::Dark);

        m_server = qEnvironmentVariable("MAGE_TEST_MYSQL").split(':');
        if (m_server.size() < 4)
            return;
        ConnectionConfig config;
        config.id = "shell-test";
        config.name = "Shell";
        config.host = m_server[0];
        config.port = m_server[1].toInt();
        config.user = m_server[2];
        config.password = m_server.mid(3).join(':');
        m_session = new DbSession(config);
        QString openError = "pending";
        m_session->open(this, [&](const QString &e) { openError = e; });
        QTRY_VERIFY_WITH_TIMEOUT(openError != "pending", 15000);
        QVERIFY2(openError.isEmpty(), qPrintable(openError));
        QList<QueryResult> fixture;
        m_session->execBatch({"DROP DATABASE IF EXISTS mage_shell;", "CREATE DATABASE mage_shell;",
                              "CREATE TABLE mage_shell.items (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(20));",
                              "INSERT INTO mage_shell.items (name) VALUES ('a'), ('b'), ('c');"},
                             false, this, [&](const QList<QueryResult> &r) { fixture = r; });
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.isEmpty(), 15000);
        QVERIFY(fixture.last().ok());
        bool used = false;
        m_session->useDatabase("mage_shell", this, [&](const QueryResult &) { used = true; });
        QTRY_VERIFY_WITH_TIMEOUT(used, 15000);

        m_window = new MainWindow(m_session);
        m_ctx = m_window->findChild<WorkspaceContext *>();
        m_tabs = child<QTabWidget>(m_window, "workTabs");
        activate(m_window);
    }

    void cleanupTestCase()
    {
        if (m_window) {
            closeAllTabs();
            m_session->exec("DROP DATABASE mage_shell;", this, {});
            QTRY_VERIFY_WITH_TIMEOUT(!m_session->isBusy(), 15000);
            delete m_window;
        }
        QSettings().clear();
    }

    void init()
    {
        if (!m_window && QByteArray(QTest::currentTestFunction()).startsWith("workspace"))
            QSKIP("MAGE_TEST_MYSQL is not set");
        if (m_window) {
            closeAllTabs();
            activate(m_window);
        }
    }

    void workspaceBarIsBuiltFromTheTable()
    {
        QMenuBar *bar = AppMenu::instance().menuBar(m_window);
        QCOMPARE(bar, m_window->menuBar());
        QCOMPARE(menuTitles(bar), QStringList({"ファイル", "編集", "表示", "移動", "ツール", "ウィンドウ", "ヘルプ"}));
        QStringList file;
        for (const QAction *a : menu(bar, "ファイル")->actions())
            file << (a->isSeparator() ? QString("-") : a->text());
        QCOMPARE(file, QStringList({"新規接続…", "新規クエリタブ", "データベースを開く…", "-", "SQL ファイルを開く…",
                                    "最近使ったファイル", "SQL を別名で保存…", "-", "SQL ファイルをインポート…",
                                    "データベース全体をエクスポート（SQL）…", "-", "変更をコミット", "-", "タブを閉じる",
                                    "ウィンドウを閉じる", "-", "設定…", "-", "終了"}));
        const auto titlesOf = [&](const QString &title) {
            QStringList items;
            for (const QAction *a : menu(bar, title)->actions())
                items << a->text();
            return items;
        };
        QCOMPARE(titlesOf("移動"), QStringList({"クイックオープン…"}));
        QCOMPARE(titlesOf("ツール"), QStringList({"プロセス一覧…", "データベース内を検索…"}));
        QCOMPARE(action(Command::QuickOpen)->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_P));
        QCOMPARE(action(Command::OpenSqlFile)->shortcut(), QKeySequence(QKeySequence::Open));
        for (const MenuEntry &entry : AppMenu::table()) {
#ifndef Q_OS_MACOS
            if (entry.flags & MenuEntry::MacOnly)
                continue;
#endif
            QVERIFY2(action(entry.command), entry.label);
        }
        QCOMPARE(action(Command::OpenDatabase)->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_K));
        QCOMPARE(action(Command::Commit)->shortcut(), QKeySequence(QKeySequence::Save));
        QCOMPARE(action(Command::Copy)->shortcut(), QKeySequence(QKeySequence::Copy));
        QCOMPARE(action(Command::Preferences)->menuRole(), QAction::PreferencesRole);
        QCOMPARE(action(Command::Quit)->menuRole(), QAction::QuitRole);
        QCOMPARE(action(Command::About)->menuRole(), QAction::AboutRole);

        // No Launcher in this test: its commands are disabled, the workspace's are live.
        QVERIFY(!action(Command::NewConnection)->isEnabled());
        QVERIFY(!action(Command::Preferences)->isEnabled());
        QVERIFY(action(Command::NewQueryTab)->isEnabled());
        QVERIFY(action(Command::OpenDatabase)->isEnabled());
        QVERIFY(!action(Command::Commit)->isEnabled());
        QVERIFY(action(Command::About)->isEnabled());
        QVERIFY(action(Command::Help)->isEnabled());
        QCOMPARE(action(Command::Help)->shortcut(), QKeySequence(QKeySequence::HelpContents));

        // ウィンドウ lists the open workspace and marks the one the bar belongs to.
        const QAction *listed = menu(bar, "ウィンドウ")->actions().constLast();
        QCOMPARE(listed->text(), QString("Shell — MAGE"));
        QVERIFY(listed->isChecked());
        shot(m_window, "shell-menubar-dark");
    }

    void workspaceCtrlKOpensTheDatabaseDialog()
    {
        QString dialogClass;
        QTimer::singleShot(200, this, [&] {
            if (QWidget *dialog = QApplication::activeModalWidget()) {
                dialogClass = dialog->metaObject()->className();
                static_cast<QDialog *>(dialog)->reject();
            }
        });
        QTest::keyClick(m_window, Qt::Key_K, Qt::ControlModifier);
        QCOMPARE(dialogClass, QString("OpenDatabaseDialog"));
    }

    void workspaceSaveKeyCommitsTheCurrentTab()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QVERIFY(!action(Command::Commit)->isEnabled());
        grid->model()->setData(grid->model()->index(0, 1), "saved", Qt::EditRole);
        QVERIFY(action(Command::Commit)->isEnabled());
        QVERIFY(m_window->hasUnsavedWork());
        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(!items->hasPendingChanges(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->hasUnsavedWork(), 15000);
        QVERIFY(!action(Command::Commit)->isEnabled());
        QueryResult stored;
        m_session->exec("SELECT name FROM mage_shell.items WHERE id = 1", this,
                        [&](const QueryResult &r) { stored = r; });
        QTRY_VERIFY_WITH_TIMEOUT(stored.hasResultSet, 15000);
        QCOMPARE(stored.rows.first().first().toString(), QString("saved"));
#ifdef Q_OS_MACOS
        grid->model()->setData(grid->model()->index(0, 1), "a", Qt::EditRole);
        QTest::keyClick(grid, Qt::Key_S, Qt::MetaModifier);
        QTRY_VERIFY_WITH_TIMEOUT(!items->hasPendingChanges(), 15000);
#endif
    }

    void workspaceMenuKeysHaveNoOtherOwner()
    {
        QVERIFY(openItems());
        emit m_ctx->openSqlRequested("SELECT 1;");
        QMenuBar *bar = AppMenu::instance().menuBar(m_window);
        const auto clashes = [&] {
            const auto foreign = foreignBindings(m_window, bar);
            QStringList found;
            for (const MenuEntry &entry : AppMenu::table())
                for (const QKeySequence &key : entry.keys)
                    for (const QString &owner : foreign.values(key))
                        found << QStringLiteral("%1 (%2): %3").arg(entry.label, key.toString(), owner);
            return found;
        };
        QCOMPARE(clashes(), QStringList());

        // The check itself must notice a second owner.
        auto *rival = new QShortcut(QKeySequence::Copy, m_tabs);
        QCOMPARE(clashes().size(), 1);
        QVERIFY(clashes().constFirst().startsWith("コピー"));
        delete rival;
    }

    void workspaceCopyKeyCopiesTheGridSelection()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QApplication::clipboard()->setText("stale");
        grid->setFocus();
        grid->clearSelection();
        QVERIFY(!action(Command::Copy)->isEnabled());
        grid->selectRow(1);
        QVERIFY(action(Command::Copy)->isEnabled());
        QTest::keyClick(grid, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QString("2\tb"));

        emit m_ctx->openSqlRequested("SELECT 41 + 1 AS answer;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        query->runAll();
        QTRY_COMPARE_WITH_TIMEOUT(query->resultTable()->model()->rowCount(), 1, 15000);
        query->resultTable()->setFocus();
        query->resultTable()->selectAll();
        QTest::keyClick(query->resultTable(), Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QString("42"));
    }

    void workspaceRunKeysPickTheStatements()
    {
        emit m_ctx->openSqlRequested("SELECT 1 AS first;\nSELECT 2 AS second;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        CodeEditor *editor = query->editor();
        QAbstractItemModel *result = query->resultTable()->model();
        auto header = [&] { return result->headerData(0, Qt::Horizontal).toString(); };
        auto press = [&](Qt::KeyboardModifiers modifiers) {
            QTRY_VERIFY(!query->isRunning());
            editor->setFocus();
            QTest::keyClick(editor, Qt::Key_Return, modifiers);
        };

        QTextCursor cursor = editor->textCursor();
        cursor.setPosition(3);
        editor->setTextCursor(cursor);
        press(Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(header(), QString("first"), 15000);

        press(Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE_WITH_TIMEOUT(header(), QString("second"), 15000);

        cursor.setPosition(0);
        cursor.setPosition(QString("SELECT 1 AS first;").size(), QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        press(Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(header(), QString("first"), 15000);
    }

    void workspaceResultShowsEmptyApartFromNull()
    {
        emit m_ctx->openSqlRequested("SELECT '' AS e, NULL AS n, 'x' AS v;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        query->runAll();
        QAbstractItemModel *result = query->resultTable()->model();
        QTRY_COMPARE_WITH_TIMEOUT(result->rowCount(), 1, 15000);
        QStringList shown;
        QList<bool> italic;
        for (int c = 0; c < 3; ++c) {
            shown << result->index(0, c).data().toString();
            italic << result->index(0, c).data(Qt::FontRole).value<QFont>().italic();
        }
        QCOMPARE(shown, QStringList({"EMPTY", "NULL", "x"}));
        QCOMPARE(italic, QList<bool>({true, true, false}));
    }

    void workspaceHeaderClickSortsOnTheServer()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QHeaderView *header = grid->horizontalHeader();
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < grid->model()->rowCount(); ++r)
                out << grid->model()->index(r, 1).data().toString();
            return out;
        };

        clickHeader(header, 1);
        QVERIFY(header->isSortIndicatorShown());
        QCOMPARE(header->sortIndicatorSection(), 1);
        QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"a", "b", "c"}), 15000);
        clickHeader(header, 1);
        QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);

        child<QToolButton>(items, "structureTabButton")->click();
        QVERIFY(!header->isSortIndicatorShown());
        child<QToolButton>(items, "dataTabButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);
        QVERIFY(header->isSortIndicatorShown());
        QCOMPARE(header->sortIndicatorSection(), 1);

        clickHeader(header, 1);
        QVERIFY(!header->isSortIndicatorShown());
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"a", "b", "c"}), 15000);
    }

    void workspaceSortSurvivesARenamedColumn()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QHeaderView *header = grid->horizontalHeader();
        clickHeader(header, 1);
        QVERIFY(header->isSortIndicatorShown());

        execOk("ALTER TABLE mage_shell.items RENAME COLUMN name TO label;");
        QString warning;
        answerNextMessageBox(this, &warning);
        child<QToolButton>(items, "filterApplyAllButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->headerData(1, Qt::Horizontal).toString(), QString("label"), 15000);
        QCOMPARE(grid->model()->rowCount(), 3);
        QCOMPARE(warning, QString());
        QVERIFY(!header->isSortIndicatorShown());
        closeAllTabs();
        execOk("ALTER TABLE mage_shell.items RENAME COLUMN label TO name;");
    }

    void workspaceSortSurvivesAFailedFilter()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < grid->model()->rowCount(); ++r)
                out << grid->model()->index(r, 1).data().toString();
            return out;
        };
        clickHeader(grid->horizontalHeader(), 1);
        clickHeader(grid->horizontalHeader(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);

        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier);
        auto *bar = child<QWidget>(items, "filterBar");
        auto *target = bar->findChild<QComboBox *>("columnCombo");
        target->setCurrentIndex(target->findText("SQL を直接入力"));
        bar->findChild<QLineEdit *>("valueEdit")->setText("no_such_column = 1");

        QString error;
        QTimer answer;
        connect(&answer, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                error = box->informativeText() + box->text();
                box->accept();
            }
        });
        answer.start(20);
        child<QToolButton>(items, "filterApplyAllButton")->click();
        QTRY_VERIFY_WITH_TIMEOUT(error.contains("no_such_column"), 15000);
        answer.stop();

        child<QPushButton>(items, "filterClearButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);
    }

    void workspaceTableMenuKeepsTheSelection()
    {
        execOk("CREATE TABLE mage_shell.others (id INT PRIMARY KEY);");
        emit m_ctx->tablesChanged();
        auto *tree = child<QTreeView>(m_window, "objectTree");
        auto find = [&](const QString &name) {
            QModelIndexList hits = tree->model()->match(tree->model()->index(0, 0), Qt::DisplayRole, name, 1,
                                                        Qt::MatchExactly | Qt::MatchRecursive);
            return hits.value(0);
        };
        QTRY_VERIFY_WITH_TIMEOUT(find("others").isValid(), 15000);
        tree->expandAll();
        tree->selectionModel()->select(find("items"), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

        QString heading;
        QTimer::singleShot(0, this, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                heading = menu->actions().value(0)->text();
                menu->close();
            }
        });
        emit tree->customContextMenuRequested(tree->visualRect(find("others")).center());
        QStringList selected;
        for (const QModelIndex &i : tree->selectionModel()->selectedRows())
            selected << i.data().toString();
        QCOMPARE(selected, QStringList({"items"}));
        QCOMPARE(heading, QString("others"));
        execOk("DROP TABLE mage_shell.others;");
        emit m_ctx->tablesChanged();
    }

    void workspaceFilterTakesTheClickAfterEscape()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier);
        auto *bar = child<QWidget>(items, "filterBar");
        QVERIFY(bar->isVisible());
        auto *value = bar->findChild<QLineEdit *>("valueEdit");
        QVERIFY(value);
        value->setFocus();
        QTest::keyClicks(value, "2");
        QTest::keyClick(value, Qt::Key_Escape);
        auto *apply = child<QToolButton>(items, "filterApplyAllButton");
        QSignalSpy clicked(apply, &QToolButton::clicked);
        QTest::mouseClick(apply, Qt::LeftButton, {}, QPoint(4, apply->height() / 2));
        QCOMPARE(clicked.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);

        // The same after Esc closes a list that was open in the row.
        auto *combo = bar->findChild<QComboBox *>("operatorCombo");
        QVERIFY(combo);
        combo->showPopup();
        QTRY_VERIFY(QApplication::activePopupWidget());
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activePopupWidget());
        QTest::mouseClick(apply, Qt::LeftButton, {}, QPoint(4, apply->height() / 2));
        QCOMPARE(clicked.count(), 2);
    }

    void workspaceSubTabsFollowAccessibilityToggles()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        // An accessibility press toggles a checkable button without emitting clicked.
        child<QToolButton>(items, "indexTabButton")->setChecked(true);
        QVERIFY(child<QWidget>(items, "indexHeader")->isVisible());
        child<QToolButton>(items, "dataTabButton")->setChecked(true);
        QVERIFY(!child<QWidget>(items, "indexHeader")->isVisible());
        QTRY_COMPARE_WITH_TIMEOUT(child<QTableView>(items, "dataTable")->model()->rowCount(), 3, 15000);
    }

    void workspaceEmptyPageNamesTheNextStep()
    {
        QCOMPARE(m_tabs->count(), 0);
        QCOMPARE(child<QLabel>(m_window, "emptyTextLabel")->text(),
                 QString("テーブルを選ぶか、SQL エディタを開いてください"));
    }

    void connectionListEscapeClearsSearchThenCloses()
    {
        ConnectionStore store(m_dir.filePath("escape.json"));
        ConnectionListWindow list(&store);
        activate(&list);
        auto *filter = child<QLineEdit>(&list, "filterEdit");
        filter->setFocus();
        QTest::keyClicks(filter, "prod");
        QTest::keyClick(filter, Qt::Key_Escape);
        QCOMPARE(filter->text(), QString());
        QVERIFY(list.isVisible());
        QTest::keyClick(filter, Qt::Key_Escape);
#ifdef Q_OS_MACOS
        QVERIFY(!list.isVisible());
#else
        QCOMPARE(list.isVisible(), !(m_window && m_window->isVisible()));
#endif
    }

    void workspaceEditMenuActsOnTheSqlEditor()
    {
        emit m_ctx->openSqlRequested("SELECT 1;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QPlainTextEdit *editor = query->editor();
        editor->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), editor);
        QVERIFY(!action(Command::Undo)->isEnabled());
        QVERIFY(!action(Command::Copy)->isEnabled());
        QVERIFY(action(Command::SelectAll)->isEnabled());

        QTest::keyClicks(editor, "xyz");
        QVERIFY(action(Command::Undo)->isEnabled());
        action(Command::Undo)->trigger();
        QCOMPARE(editor->toPlainText(), QString("SELECT 1;"));
        QVERIFY(action(Command::Redo)->isEnabled());
        action(Command::Redo)->trigger();
        QVERIFY(editor->toPlainText().contains("xyz"));

        action(Command::SelectAll)->trigger();
        QVERIFY(action(Command::Copy)->isEnabled());
        action(Command::Cut)->trigger();
        QCOMPARE(editor->toPlainText(), QString());
        action(Command::Paste)->trigger();
        QVERIFY(editor->toPlainText().contains("xyz"));

        // A button takes none of them.
        child<QToolButton>(m_window, "openDatabaseButton")->setFocus();
        for (Command c : {Command::Undo, Command::Redo, Command::Cut, Command::Copy, Command::Paste, Command::SelectAll})
            QVERIFY(!action(c)->isEnabled());
    }

    void workspaceViewMenuMirrorsThePaneButtons()
    {
        auto *button = child<QToolButton>(m_window, "toggleLeftPaneButton");
        auto *pane = child<QWidget>(m_window, "leftPane");
        QAction *item = action(Command::ToggleLeftPane);
        QVERIFY(button->isChecked() && item->isChecked() && pane->isVisible());

        item->trigger();
        QVERIFY(!button->isChecked());
        QVERIFY(!item->isChecked());
        QVERIFY(!pane->isVisible());

        button->click();
        QVERIFY(item->isChecked());
        QVERIFY(pane->isVisible());

        QAction *console = action(Command::ToggleConsole);
        console->trigger();
        QCOMPARE(child<QWidget>(m_window, "consolePane")->isVisible(), console->isChecked());
        console->trigger();
        QCOMPARE(child<QToolButton>(m_window, "toggleBottomPaneButton")->isChecked(), console->isChecked());

        action(Command::ThemeLight)->trigger();
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Light);
        QVERIFY(action(Command::ThemeLight)->isChecked());
        QVERIFY(!action(Command::ThemeDark)->isChecked());
        QVERIFY(!AppSettings::darkTheme());
        QMenuBar *bar = AppMenu::instance().menuBar(m_window);
        shot(m_window, "shell-menubar-light");
        shotMenu(menu(bar, "表示"), "shell-menu-view-light");
        shotMenu(menu(bar, "ファイル"), "shell-menu-file-light");
        action(Command::ThemeDark)->trigger();
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Dark);
        shotMenu(menu(bar, "表示"), "shell-menu-view-dark");
        shotMenu(menu(bar, "ファイル"), "shell-menu-file-dark");
        shotMenu(menu(bar, "編集"), "shell-menu-edit-dark");
    }

    QModelIndex treeIndex(const QString &name)
    {
        auto *tree = child<QTreeView>(m_window, "objectTree");
        return tree->model()->match(tree->model()->index(0, 0), Qt::DisplayRole, name, 1, Qt::MatchExactly | Qt::MatchRecursive).value(0);
    }

    // The sidebar's table rows from top to bottom.
    QStringList sidebarTables()
    {
        QStringList names;
        const QAbstractItemModel *model = child<QTreeView>(m_window, "objectTree")->model();
        const QModelIndex section = model->index(1, 0);
        for (int i = 0; i < model->rowCount(section); ++i)
            names << model->index(i, 0, section).data().toString();
        return names;
    }

    // Right-clicks a sidebar table and returns the menu items; `choose` as in rightClick().
    QStringList tableMenu(const QString &table, const QString &choose = {})
    {
        auto *tree = child<QTreeView>(m_window, "objectTree");
        static_cast<void>(QTest::qWaitFor([&] { return treeIndex(table).isValid(); }, 15000));
        tree->expandAll();
        return rightClick(tree->viewport(), tree->visualRect(treeIndex(table)).center(), choose);
    }

    void reloadSidebar(const QStringList &expect)
    {
        emit m_ctx->tablesChanged();
        QTRY_COMPARE_WITH_TIMEOUT(sidebarTables(), expect, 15000);
    }

    // Answers the next QFileDialog with `path` (empty: cancels) and records its title.
    std::unique_ptr<QTimer> answerFileDialog(const QString &path, QString *title)
    {
        auto timer = std::make_unique<QTimer>();
        connect(timer.get(), &QTimer::timeout, this, [=, t = timer.get()] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            t->stop();
            *title = dialog->windowTitle();
            if (path.isEmpty()) {
                dialog->reject();
                return;
            }
            // selectFile() is overwritten by the name the dialog suggests once it has laid itself out.
            dialog->findChild<QLineEdit *>("fileNameEdit")->setText(path);
            static_cast<QDialog *>(dialog)->accept();
        });
        timer->start(10);
        return timer;
    }

    static QStringList columnTexts(const QTableWidget *table, int column)
    {
        QStringList texts;
        for (int r = 0; r < table->rowCount(); ++r)
            texts << table->item(r, column)->text();
        return texts;
    }

    DbSession *openSecondSession()
    {
        auto *other = new DbSession(m_session->config(), this);
        QString error = "pending";
        other->open(this, [&](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&] { return error != "pending"; }, 15000) || !error.isEmpty()) {
            delete other;
            return nullptr;
        }
        return other;
    }

    void workspaceTableMenuOpensTablesAndStructures()
    {
        QVERIFY(tableMenu("items").contains("テーブルを開く"));
        tableMenu("items", "テーブルを開く");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        QCOMPARE(tab->table(), QString("items"));
        QVERIFY(child<QToolButton>(tab, "dataTabButton")->isChecked());

        closeAllTabs();
        tableMenu("items", "構造を開く");
        tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        QCOMPARE(tab->table(), QString("items"));
        QVERIFY(child<QToolButton>(tab, "structureTabButton")->isChecked());
        QVERIFY(!child<QToolButton>(tab, "dataTabButton")->isChecked());
        QCOMPARE(m_tabs->count(), 1);
    }

    void workspaceTableMenuCopiesScripts()
    {
        execOk("CREATE TABLE mage_shell.scr_t (id INT);");
        execOk("CREATE VIEW mage_shell.scr_v AS SELECT id FROM mage_shell.scr_t;");
        const auto drop = qScopeGuard([&] {
            execOk("DROP VIEW mage_shell.scr_v;");
            execOk("DROP TABLE mage_shell.scr_t;");
        });
        reloadSidebar({"items", "scr_t", "scr_v"});
        const auto copied = [&](const QString &table, const QString &kind) {
            QApplication::clipboard()->setText("stale");
            tableMenu(table, "スクリプトをコピー/" + kind);
            return QApplication::clipboard()->text();
        };
        QCOMPARE(copied("items", "DROP TABLE"), QString("DROP TABLE `items`;"));
        QCOMPARE(copied("items", "TRUNCATE"), QString("TRUNCATE TABLE `items`;"));
        QCOMPARE(copied("items", "SELECT 先頭 100 行"), QString("SELECT * FROM `items` LIMIT 100;"));
        QCOMPARE(copied("scr_v", "DROP TABLE"), QString("DROP VIEW `scr_v`;"));
        copied("scr_t", "CREATE TABLE");  // SHOW CREATE TABLE answers asynchronously
        QTRY_COMPARE_WITH_TIMEOUT(QApplication::clipboard()->text(),
                                  QString("CREATE TABLE `scr_t` (\n  `id` int DEFAULT NULL\n) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 "
                                          "COLLATE=utf8mb4_0900_ai_ci;"),
                                  15000);

        // One statement per selected table, in list order.
        auto *tree = child<QTreeView>(m_window, "objectTree");
        for (const QString &name : {"items", "scr_t"})
            tree->selectionModel()->select(treeIndex(name), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QVERIFY(tableMenu("scr_t").contains("スクリプトをコピー（2 個）"));
        tableMenu("scr_t", "スクリプトをコピー（2 個）/TRUNCATE");
        QCOMPARE(QApplication::clipboard()->text(), QString("TRUNCATE TABLE `items`;\nTRUNCATE TABLE `scr_t`;"));
    }

    void workspaceTableMenuPinsTablesFirst()
    {
        const QString connection = m_session->config().id;
        execOk("CREATE TABLE mage_shell.zz_t (id INT);");
        const auto cleanup = qScopeGuard([&] {
            execOk("DROP TABLE mage_shell.zz_t;");
            AppSettings::setPinnedTables(connection, "mage_shell", {});
            emit m_ctx->tablesChanged();
        });
        reloadSidebar({"items", "zz_t"});
        QVERIFY(tableMenu("zz_t").contains("先頭に固定"));
        tableMenu("zz_t", "先頭に固定");
        QTRY_COMPARE_WITH_TIMEOUT(sidebarTables(), QStringList({"zz_t", "items"}), 15000);
        QCOMPARE(AppSettings::pinnedTables(connection, "mage_shell"), QStringList({"zz_t"}));
        const QAbstractItemModel *model = child<QTreeView>(m_window, "objectTree")->model();
        QCOMPARE(treeIndex("zz_t").data(Qt::ToolTipRole).toString(), QString("固定済み"));
        QCOMPARE(treeIndex("items").data(Qt::ToolTipRole).toString(), QString());
        QVERIFY(model);

        m_window->findChild<LeftPane *>()->reload();
        QTRY_COMPARE_WITH_TIMEOUT(sidebarTables(), QStringList({"zz_t", "items"}), 15000);
        QVERIFY(tableMenu("zz_t").contains("固定を解除"));
        tableMenu("zz_t", "固定を解除");
        QTRY_COMPARE_WITH_TIMEOUT(sidebarTables(), QStringList({"items", "zz_t"}), 15000);
        QCOMPARE(AppSettings::pinnedTables(connection, "mage_shell"), QStringList());
    }

    void workspaceLeftTabsKeepTheirLabels()
    {
        m_window->resize(900, 700);
        auto *split = child<QSplitter>(m_window, "mainSplitter");
        split->setSizes({100, 500, 300});
        QApplication::processEvents();
        for (const char *name : {"leftItemsTab", "leftQueriesTab", "leftHistoryTab"}) {
            auto *b = child<QToolButton>(m_window, name);
            QVERIFY2(b->width() >= b->sizeHint().width(), qPrintable(QString("%1 is %2px, wants %3px").arg(b->text()).arg(b->width()).arg(b->sizeHint().width())));
        }
    }

    void workspaceDataColumnsFitTheirText()
    {
        execOk("CREATE TABLE mage_shell.cjk_t (id INT, memo VARCHAR(40));");
        execOk("INSERT INTO mage_shell.cjk_t VALUES (1, 'これは日本語のメモ欄です。長めの文章'), (2, 'abc');");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.cjk_t;"); });
        emit m_ctx->openTableRequested("cjk_t");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        auto *grid = child<QTableView>(tab, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        const QString text = grid->model()->index(0, 1).data().toString();
        QVERIFY2(grid->columnWidth(1) >= grid->fontMetrics().horizontalAdvance(text) + 16,
                 qPrintable(QString("column is %1px for %2px of text").arg(grid->columnWidth(1)).arg(grid->fontMetrics().horizontalAdvance(text))));
    }

    void workspaceFilterHintDoesNotTouchTheClearButton()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        grid->setFocus();
        QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier);
        QApplication::processEvents();
        auto *hint = child<QLabel>(items, "filterShortcutsLabel");
        auto *clear = child<QPushButton>(items, "filterClearButton");
        QVERIFY(hint->isVisible());
        const int gap = clear->geometry().left() - hint->geometry().right() - 1;
        QVERIFY2(gap >= 12, qPrintable(QString("hint ends %1px before the clear button").arg(gap)));
    }

    void questionIconUsesTheThemeColor()
    {
        std::unique_ptr<QStyle> style(Theme::createStyle());
        const QImage image = style->standardIcon(QStyle::SP_MessageBoxQuestion).pixmap(64).toImage();
        QCOMPARE(image.pixelColor(8, 32).name(), Theme::instance().tokens().highlight.name());
        QVERIFY(!style->standardIcon(QStyle::SP_MessageBoxWarning).isNull());
    }

    void workspaceDroppedTablesLoseTheirPin()
    {
        const QString connection = m_session->config().id;
        execOk("CREATE TABLE mage_shell.pin_gone (id INT);");
        const auto cleanup = qScopeGuard([&] {
            execOk("DROP TABLE IF EXISTS mage_shell.pin_gone;");
            AppSettings::setPinnedTables(connection, "mage_shell", {});
        });
        reloadSidebar({"items", "pin_gone"});
        tableMenu("pin_gone", "先頭に固定");
        QTRY_COMPARE_WITH_TIMEOUT(AppSettings::pinnedTables(connection, "mage_shell"), QStringList({"pin_gone"}), 15000);
        execOk("DROP TABLE mage_shell.pin_gone;");
        reloadSidebar({"items"});
        QTRY_COMPARE_WITH_TIMEOUT(AppSettings::pinnedTables(connection, "mage_shell"), QStringList(), 15000);
    }

    void workspaceTableMenuShowsTheOverview()
    {
        execOk("CREATE TABLE mage_shell.ovw_t (id INT) ENGINE=InnoDB COMMENT='seeded comment';");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE mage_shell.ovw_t;"); });
        reloadSidebar({"items", "ovw_t"});
        tableMenu("ovw_t", "項目の概要");
        QTRY_VERIFY_WITH_TIMEOUT(m_window->findChild<QLabel *>("overviewInfo"), 15000);
        auto *info = child<QLabel>(m_window, "overviewInfo");
        QVERIFY2(QRegularExpression("^エンジン: InnoDB\n推定行数: \\d+\nデータサイズ: .+\nインデックスサイズ: .+\n"
                                    "照合順序: utf8mb4_\\w+\nコメント: seeded comment\n"
                                    "作成日時: \\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d\n更新日時: .*$")
                     .match(info->text()).hasMatch(),
                 qPrintable(info->text()));
        info->window()->close();
        QVERIFY(!tableMenu("items").contains("項目の概要 (off)"));
    }

    void workspaceCreationTimeIsShownInLocalTime()
    {
        execOk("CREATE TABLE mage_shell.tz_t (id INT);");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.tz_t;"); });
        const QByteArray oldZone = qgetenv("TZ");
        qputenv("TZ", "Asia/Tokyo");
        tzset();
        const auto restore = qScopeGuard([&] {
            if (oldZone.isNull())
                qunsetenv("TZ");
            else
                qputenv("TZ", oldZone);
            tzset();
        });
        const qint64 epoch = scalar("SELECT UNIX_TIMESTAMP(CREATE_TIME) FROM information_schema.TABLES "
                                    "WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'tz_t'").toLongLong();
        QVERIFY(epoch > 0);
        const QString expected = QDateTime::fromSecsSinceEpoch(epoch).toTimeZone(QTimeZone("Asia/Tokyo")).toString("yyyy-MM-dd HH:mm:ss");
        reloadSidebar({"items", "tz_t"});
        tableMenu("tz_t", "項目の概要");
        QTRY_VERIFY_WITH_TIMEOUT(m_window->findChild<QLabel *>("overviewInfo"), 15000);
        auto *info = child<QLabel>(m_window, "overviewInfo");
        QVERIFY2(info->text().contains("作成日時: " + expected + "\n"), qPrintable(info->text() + " / " + expected));
        info->window()->close();
    }

    void workspaceFileMenuOpensAndRemembersSqlFiles()
    {
        AppSettings::clearRecentSqlFiles();
        const auto clean = qScopeGuard([] { AppSettings::clearRecentSqlFiles(); });
        const auto write = [&](const QString &name, const QByteArray &text) {
            const QString path = m_dir.filePath(name);
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                qFatal("cannot write %s", qPrintable(path));
            file.write(text);
            return path;
        };
        const QString first = write("日本語.sql", QString("SELECT '日本語';\n-- end\n").toUtf8());
        const QString second = write("second.sql", "SELECT 2;");
        QMenuBar *bar = AppMenu::instance().menuBar(m_window);
        QMenu *recent = actionAt(menu(bar, "ファイル"), "最近使ったファイル")->menu();
        const auto recentItems = [&] {
            emit recent->aboutToShow();
            QStringList items;
            for (const QAction *a : recent->actions())
                if (!a->isSeparator())
                    items << a->text();
            return items;
        };
        QVERIFY(action(Command::OpenSqlFile)->isEnabled());
        QVERIFY(!action(Command::ClearRecentFiles)->isEnabled());
        QCOMPARE(recentItems(), QStringList({"履歴を消去"}));

        m_window->openFile(first);
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QCOMPARE(query->editor()->toPlainText(), QString("SELECT '日本語';\n-- end\n"));
        QCOMPARE(m_tabs->tabText(m_tabs->currentIndex()), QString("日本語.sql"));
        m_window->openFile(second);
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({second, first}));
        m_window->openFile(first);
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({first, second}));
        QCOMPARE(recentItems(), QStringList({first, second, "履歴を消去"}));
        QVERIFY(action(Command::ClearRecentFiles)->isEnabled());

        closeAllTabs();
        for (QAction *a : recent->actions())
            if (a->text() == second)
                a->trigger();
        query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QCOMPARE(query->editor()->toPlainText(), QString("SELECT 2;"));
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({second, first}));

        QFile::remove(first);
        QString warning;
        answerNextMessageBox(this, &warning);
        const int tabs = m_tabs->count();
        for (QAction *a : recent->actions())
            if (a->text() == first)
                a->trigger();
        QVERIFY(!warning.isEmpty());
        QCOMPARE(m_tabs->count(), tabs);
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({second}));

        action(Command::ClearRecentFiles)->trigger();
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList());
        QVERIFY(!action(Command::ClearRecentFiles)->isEnabled());

        // The menu item asks for the file through the file dialog.
        QString title;
        const auto answer = answerFileDialog(second, &title);
        closeAllTabs();
        action(Command::OpenSqlFile)->trigger();
        QCOMPARE(title, QString("SQL ファイルを開く"));
        query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QCOMPARE(query->editor()->toPlainText(), QString("SELECT 2;"));
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({second}));
    }

    void workspaceFileMenuSavesTheQueryUnderAnotherName()
    {
        AppSettings::clearRecentSqlFiles();
        const auto clean = qScopeGuard([] { AppSettings::clearRecentSqlFiles(); });
        QVERIFY(!action(Command::SaveSqlAs)->isEnabled());
        QVERIFY(openItems());
        QVERIFY(!action(Command::SaveSqlAs)->isEnabled());
        auto *query = openSql("SELECT '保存';");
        QVERIFY(query);
        QVERIFY(action(Command::SaveSqlAs)->isEnabled());
        const QString path = m_dir.filePath("as.sql");
        QString title;
        const auto answer = answerFileDialog(path, &title);
        action(Command::SaveSqlAs)->trigger();
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QString("SELECT '保存';").toUtf8());
        QCOMPARE(AppSettings::recentSqlFiles(), QStringList({path}));
    }

    void workspaceFileMenuImportsAndExportsTheDatabase()
    {
        QVERIFY(action(Command::ImportSqlFile)->isEnabled());
        QVERIFY(action(Command::ExportDatabase)->isEnabled());
        QString title;
        {
            const auto cancel = answerFileDialog({}, &title);
            action(Command::ImportSqlFile)->trigger();
        }
        QCOMPARE(title, QString("SQL ファイルをインポート"));

        const QString path = m_dir.filePath("dump.sql");
        const auto save = answerFileDialog(path, &title);
        action(Command::ExportDatabase)->trigger();
        QCOMPARE(title, QString("mage_shell をエクスポート"));
        const auto dumped = [&] {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) && file.readAll().contains("CREATE TABLE `items`");
        };
        QTRY_VERIFY_WITH_TIMEOUT(dumped(), 15000);
    }

    void workspaceToolsMenuListsAndKillsProcesses()
    {
        DbSession *other = openSecondSession();
        QVERIFY(other);
        const auto closeOther = qScopeGuard([&] { delete other; });
        const QString otherId = QString::number(other->connectionId());
        const QString ownId = QString::number(m_session->connectionId());
        QVERIFY(other->connectionId() != 0 && otherId != ownId);

        action(Command::ProcessList)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(m_window->findChild<QTableWidget *>("processTable")
                                     && m_window->findChild<QTableWidget *>("processTable")->rowCount() > 1,
                                 15000);
        auto *table = child<QTableWidget>(m_window, "processTable");
        auto *dialog = table->window();
        QTRY_VERIFY_WITH_TIMEOUT(table->horizontalHeader()->length() >= table->viewport()->width(), 5000);
        const QStringList headers = [&] {
            QStringList h;
            for (int c = 0; c < table->columnCount(); ++c)
                h << table->horizontalHeaderItem(c)->text();
            return h;
        }();
        QCOMPARE(headers, QStringList({"ID", "ユーザー", "ホスト", "DB", "コマンド", "時間", "状態", "SQL"}));
        auto rowOf = [&](const QString &id) { return columnTexts(table, 0).indexOf(id); };
        const int own = rowOf(ownId);
        QVERIFY(own >= 0);
        QCOMPARE(table->item(own, 1)->text(), m_session->config().user);
        QCOMPARE(table->item(own, 3)->text(), QString("mage_shell"));
        QCOMPARE(table->item(own, 4)->text(), QString("Query"));
        QVERIFY(table->item(own, 7)->text().contains("SHOW FULL PROCESSLIST"));
        QVERIFY(rowOf(otherId) >= 0);

        auto *kill = child<QPushButton>(dialog, "processKillButton");
        QVERIFY(!kill->isEnabled());
        table->selectRow(own);
        QVERIFY(!kill->isEnabled());
        table->selectRow(rowOf(otherId));
        QVERIFY(kill->isEnabled());

        // The list refreshes by itself while the box is ticked.
        auto *autoRefresh = child<QCheckBox>(dialog, "processAutoCheck");
        QVERIFY(!autoRefresh->isChecked());
        autoRefresh->setChecked(true);
        DbSession *late = openSecondSession();
        QVERIFY(late);
        const auto closeLate = qScopeGuard([&] { delete late; });
        const QString lateId = QString::number(late->connectionId());
        QTRY_VERIFY_WITH_TIMEOUT(rowOf(lateId) >= 0, 8000);
        autoRefresh->setChecked(false);
        QVERIFY(table->selectedItems().size() > 0 && table->item(table->selectedItems().first()->row(), 0)->text() == otherId);

        QStringList boxes;
        auto confirm = clickBoxes(QMessageBox::Yes, &boxes);
        kill->click();
        confirm.reset();
        QCOMPARE(boxes, QStringList({QString("プロセス %1 を終了しますか？").arg(otherId)}));
        QTRY_VERIFY_WITH_TIMEOUT(rowOf(otherId) < 0, 15000);
        QCOMPARE(scalar(QString("SELECT COUNT(*) FROM information_schema.PROCESSLIST WHERE ID = %1").arg(otherId)), QString("0"));
        QVERIFY(rowOf(ownId) >= 0 && rowOf(lateId) >= 0);

        // Cancelling the box keeps the process.
        boxes.clear();
        table->selectRow(rowOf(lateId));
        const auto decline = clickBoxes(QMessageBox::Cancel, &boxes);
        kill->click();
        QCOMPARE(boxes.size(), 1);
        QCOMPARE(scalar(QString("SELECT COUNT(*) FROM information_schema.PROCESSLIST WHERE ID = %1").arg(lateId)), QString("1"));
        dialog->close();
    }

    void workspaceToolsMenuSearchesTheDatabase()
    {
        execOk("CREATE TABLE mage_shell.search_t (id INT, txt TEXT, n INT);");
        execOk("INSERT INTO mage_shell.search_t VALUES (1, 'needle', 1), (2, 'needle', 2), (3, 'hay', 3);");
        execOk("INSERT INTO mage_shell.items (name) VALUES ('needle'), ('a needle b');");
        const auto cleanup = qScopeGuard([&] {
            execOk("DELETE FROM mage_shell.items WHERE name LIKE '%needle%';");
            execOk("DROP TABLE mage_shell.search_t;");
        });
        action(Command::SearchDatabase)->trigger();
        QVERIFY(m_window->findChild<QLineEdit *>("searchEdit"));
        auto *edit = child<QLineEdit>(m_window, "searchEdit");
        auto *dialog = edit->window();
        auto *results = child<QTableWidget>(dialog, "searchResults");
        auto *status = child<QLabel>(dialog, "searchStatus");
        auto rows = [&] {
            QStringList found;
            for (int r = 0; r < results->rowCount(); ++r)
                found << results->item(r, 0)->text() + "|" + results->item(r, 1)->text() + "|" + results->item(r, 2)->text();
            return found;
        };
        auto search = [&](const QString &text, int mode) {
            edit->setText(text);
            child<QComboBox>(dialog, "searchModeCombo")->setCurrentIndex(mode);
            child<QPushButton>(dialog, "searchButton")->click();
            QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("完了"), 15000);
        };
        search("needle", 0);
        QCOMPARE(rows(), QStringList({"items|name|2", "search_t|txt|2"}));
        search("needle", 1);
        QCOMPARE(rows(), QStringList({"items|name|1", "search_t|txt|2"}));
        search("%", 0);
        QCOMPARE(rows(), QStringList());

        search("needle", 0);
        const QPoint at = results->visualItemRect(results->item(0, 0)).center();
        // A double click only registers after the row has been pressed once.
        QTest::mouseClick(results->viewport(), Qt::LeftButton, {}, at);
        QTest::mouseDClick(results->viewport(), Qt::LeftButton, {}, at);
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        QCOMPARE(tab->table(), QString("items"));
        QTRY_COMPARE_WITH_TIMEOUT(child<QTableView>(tab, "dataTable")->model()->rowCount(), 2, 15000);
        const auto filters = tab->findChildren<FilterRowWidget *>();
        QCOMPARE(filters.size(), 1);
        QVERIFY(filters.first()->condition().column == "name" && filters.first()->condition().op == FilterOp::Contains
                && filters.first()->condition().value == "needle");

        // Stopping drops what is still on its way.
        edit->setText("needle");
        child<QPushButton>(dialog, "searchButton")->click();
        child<QPushButton>(dialog, "searchStopButton")->click();
        QVERIFY(status->text().startsWith("停止しました"));
        QVERIFY(child<QPushButton>(dialog, "searchButton")->isEnabled());
        QTest::qWait(500);
        QCOMPARE(rows(), QStringList());
        QVERIFY(status->text().startsWith("停止しました"));
        dialog->close();
    }

    void workspaceGoMenuQuickOpens()
    {
        execOk("CREATE TABLE mage_shell.qo_t (id INT);");
        m_ctx->queries()->saveQuery({"top rows", "SELECT 1;"});
        const auto cleanup = qScopeGuard([&] {
            execOk("DROP TABLE mage_shell.qo_t;");
            m_ctx->queries()->removeQuery("top rows");
        });
        reloadSidebar({"items", "qo_t"});
        const auto visible = [&] {
            QStringList shown;
            auto *list = child<QListWidget>(m_window, "quickOpenList");
            for (int i = 0; i < list->count(); ++i)
                if (!list->item(i)->isHidden())
                    shown << list->item(i)->text();
            return shown;
        };
        const auto closed = [&] { return !m_window->findChild<QLineEdit *>("quickOpenEdit"); };

        QTest::keyClick(m_window, Qt::Key_P, Qt::ControlModifier);
        QVERIFY(m_window->findChild<QLineEdit *>("quickOpenEdit"));
        auto *edit = child<QLineEdit>(m_window, "quickOpenEdit");
        QCOMPARE(visible(), QStringList({"items", "qo_t", "top rows（クエリ）"}));
        QTest::keyClicks(edit, "QO");
        QCOMPARE(visible(), QStringList({"qo_t"}));
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(closed(), 5000);
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        QCOMPARE(tab->table(), QString("qo_t"));

        action(Command::QuickOpen)->trigger();
        edit = child<QLineEdit>(m_window, "quickOpenEdit");
        QTest::keyClicks(edit, "top");
        QCOMPARE(visible(), QStringList({"top rows（クエリ）"}));
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(closed(), 5000);
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QCOMPARE(query->editor()->toPlainText(), QString("SELECT 1;"));

        action(Command::QuickOpen)->trigger();
        edit = child<QLineEdit>(m_window, "quickOpenEdit");
        QTest::keyClick(edit, Qt::Key_Down);
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(closed(), 5000);
        tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        QCOMPARE(tab->table(), QString("qo_t"));

        const int tabs = m_tabs->count();
        action(Command::QuickOpen)->trigger();
        edit = child<QLineEdit>(m_window, "quickOpenEdit");
        QTest::keyClicks(edit, "no such name");
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(!closed());
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(closed(), 5000);
        QCOMPARE(m_tabs->count(), tabs);
    }

    void workspaceThemeMenuSwitchesTheTheme()
    {
        QMenu *view = menu(AppMenu::instance().menuBar(m_window), "表示");
        QMenu *themes = actionAt(view, "テーマ")->menu();
        QStringList items;
        for (const QAction *a : themes->actions())
            items << a->text();
        QCOMPARE(items, QStringList({"ライト", "ダーク"}));
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Dark);
        QVERIFY(actionAt(view, "テーマ/ダーク")->isChecked());

        actionAt(view, "テーマ/ライト")->trigger();
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Light);
        QVERIFY(!AppSettings::darkTheme());
        QVERIFY(actionAt(view, "テーマ/ライト")->isChecked() && !actionAt(view, "テーマ/ダーク")->isChecked());

        // The launcher's sun/moon button toggles the same state and the menu follows.
        Theme::instance().toggle();
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Dark);
        QVERIFY(AppSettings::darkTheme());
        QVERIFY(actionAt(view, "テーマ/ダーク")->isChecked() && !actionAt(view, "テーマ/ライト")->isChecked());
    }

    void workspaceTabMenuClosesTabs()
    {
        auto *tabs = m_window->findChild<WorkTabs *>();
        QTabBar *bar = m_tabs->tabBar();
        // a is a table tab, b to d are query tabs.
        auto setup = [&] {
            closeAllTabs();
            emit m_ctx->openSqlRequested("SELECT 1;");
            QVERIFY(openItems());
            emit m_ctx->openSqlRequested("SELECT 2;");
            emit m_ctx->openSqlRequested("SELECT 3;");
            QCOMPARE(m_tabs->count(), 4);
            for (int i = 0; i < 4; ++i)
                m_tabs->setTabText(i, QString(QChar('a' + i)));
        };
        auto titles = [&] {
            QStringList out;
            for (int i = 0; i < m_tabs->count(); ++i)
                out << m_tabs->tabText(i);
            return out;
        };
        auto click = [&](int index, const QString &choose = {}) {
            return rightClick(bar, bar->tabRect(index).center(), choose);
        };
        const QStringList all = {"閉じる", "他を閉じる", "右側を閉じる", "すべて閉じる"};

        setup();
        QCOMPARE(click(1), all);
        QCOMPARE(titles(), QStringList({"a", "b", "c", "d"}));
        click(1, "右側を閉じる");
        QCOMPARE(titles(), QStringList({"a", "b"}));
        QCOMPARE(click(1), QStringList({"閉じる", "他を閉じる", "右側を閉じる (off)", "すべて閉じる"}));
        click(0, "閉じる");
        QCOMPARE(titles(), QStringList({"b"}));
        QCOMPARE(click(0), QStringList({"閉じる", "他を閉じる (off)", "右側を閉じる (off)", "すべて閉じる"}));

        setup();
        click(2, "他を閉じる");
        QCOMPARE(titles(), QStringList({"c"}));
        setup();
        QVERIFY(click(bar->count() - 1).size() == 4);
        QCOMPARE(click(0, "すべて閉じる").size(), 4);
        QCOMPARE(titles(), QStringList());

        setup();
        QCOMPARE(rightClick(bar, QPoint(bar->width() - 4, bar->height() / 2)), QStringList());
        QCOMPARE(titles(), QStringList({"a", "b", "c", "d"}));

        // One cancelled confirmation stops the rest: b is closed, the table tab with an edit stays, c and d stay.
        closeAllTabs();
        emit m_ctx->openSqlRequested("SELECT 1;");
        TableTab *items = openItems();
        QVERIFY(items);
        emit m_ctx->openSqlRequested("SELECT 2;");
        emit m_ctx->openSqlRequested("SELECT 3;");
        for (int i = 0; i < 4; ++i)
            m_tabs->setTabText(i, QString(QChar('a' + i)));
        QAbstractItemModel *model = child<QTableView>(items, "dataTable")->model();
        QVERIFY(model->setData(model->index(0, 1), "edited"));
        QVERIFY(items->hasPendingChanges());
        int asked = 0;
        QTimer answer;
        connect(&answer, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                ++asked;
                box->reject();
            }
        });
        answer.start(10);
        click(3, "すべて閉じる");
        QCOMPARE(asked, 1);
        QCOMPARE(titles(), QStringList({"b", "c", "d"}));
        QCOMPARE(tabs->count(), 3);
    }

    void workspaceHeaderMenuCopiesHidesAndSorts()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QHeaderView *header = grid->horizontalHeader();
        auto click = [&](const QString &choose = {}) {
            return rightClick(header->viewport(), QPoint(header->sectionViewportPosition(1) + 5, header->height() / 2),
                              choose);
        };
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < grid->model()->rowCount(); ++r)
                out << grid->model()->index(r, 1).data().toString();
            return out;
        };

        QCOMPARE(click(), QStringList({"列名をコピー", "この列を非表示", "この列でフィルタリング", "列幅を自動調整",
                                       "列の表示と位置をリセット", "昇順で並べ替え", "降順で並べ替え", "並べ替えを解除 (off)"}));
        QApplication::clipboard()->setText("stale");
        click("列名をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("name"));

        click("降順で並べ替え");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);
        QCOMPARE(header->sortIndicatorSection(), 1);
        QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
        click("昇順で並べ替え");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"a", "b", "c"}), 15000);
        QVERIFY(header->isSortIndicatorShown());
        QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
        click("降順で並べ替え");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);
        QCOMPARE(click().last(), QString("並べ替えを解除"));
        click("並べ替えを解除");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"a", "b", "c"}), 15000);
        QVERIFY(!header->isSortIndicatorShown());

        // Left click still cycles from the state the menu left.
        click("降順で並べ替え");
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"c", "b", "a"}), 15000);
        clickHeader(header, 1);
        QVERIFY(!header->isSortIndicatorShown());
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"a", "b", "c"}), 15000);

        QVERIFY(!grid->isColumnHidden(1));
        click("この列を非表示");
        QVERIFY(grid->isColumnHidden(1));
        QVERIFY(!grid->isColumnHidden(0));

        child<QToolButton>(items, "structureTabButton")->click();
        QCOMPARE(rightClick(header->viewport(), QPoint(header->sectionViewportPosition(0) + 5, header->height() / 2)),
                 QStringList());
    }

    void workspaceCellMenuPastesAndCopiesTheColumn()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        auto cell = [&](int row, int column, const QString &choose = {}) {
            return rightClick(grid->viewport(), grid->visualRect(grid->model()->index(row, column)).center(), choose);
        };
        const QString update = "UPDATE `mage_shell`.`items` SET ";

        QApplication::clipboard()->setText("x");
        cell(1, 1, "ペースト");
        QCOMPARE(items->pendingStatements(), QStringList({update + "`name` = 'x' WHERE `id` = 2;"}));
        items->undo();
        QVERIFY(!items->hasPendingChanges());

        grid->selectAll();
        cell(1, 1, "ペースト");
        QCOMPARE(items->pendingStatements(), QStringList({update + "`name` = 'x' WHERE `id` = 1;",
                                                          update + "`name` = 'x' WHERE `id` = 2;",
                                                          update + "`name` = 'x' WHERE `id` = 3;"}));
        items->discardChanges();

        QApplication::clipboard()->setText("10\tx\ty\n11\tz\n12\tw\n13\tv\n");
        cell(1, 0, "ペースト");
        QCOMPARE(items->pendingStatements(), QStringList({update + "`id` = 10, `name` = 'x' WHERE `id` = 2;",
                                                          update + "`id` = 11, `name` = 'z' WHERE `id` = 3;"}));
        items->discardChanges();

        cell(2, 1, "空文字にする");
        QCOMPARE(items->pendingStatements(), QStringList({update + "`name` = '' WHERE `id` = 3;"}));
        items->discardChanges();

        QApplication::clipboard()->setText("stale");
        cell(0, 1, "列の全値をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("a\nb\nc"));
        cell(0, 0, "列の全値をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("1\n2\n3"));

        cell(1, 1, "値を拡大表示");
        auto *shown = child<QPlainTextEdit>(items, "cellValueText");
        QCOMPARE(shown->toPlainText(), QString("b"));
        shown->window()->close();
    }

    void workspaceCellMenuQuickFiltersAndReloads()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        auto cell = [&](int row, int column, const QString &choose = {}) {
            return rightClick(grid->viewport(), grid->visualRect(grid->model()->index(row, column)).center(), choose);
        };
        auto filter = [&] {
            const auto rows = items->findChildren<FilterRowWidget *>();
            return rows.size() == 1 ? rows.first()->condition() : FilterCondition{false, FilterTarget::RawSql, "many"};
        };

        cell(1, 1, "クイックフィルター/name = 値");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        QVERIFY(filter().column == "name" && filter().op == FilterOp::Eq && filter().value == "b");
        QVERIFY(child<QWidget>(items, "filterBar")->isVisibleTo(items));

        cell(0, 1, "クイックフィルター/name ≠ 値");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        QVERIFY(filter().column == "name" && filter().op == FilterOp::Ne && filter().value == "b");

        cell(0, 1, "クイックフィルター/name を含む");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        QVERIFY(filter().op == FilterOp::Contains && filter().value == "a");

        QVERIFY(cell(0, 1).contains("クイックフィルター"));
        cell(0, 1, "クイックフィルター/name IS NOT NULL");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        QVERIFY(filter().op == FilterOp::IsNotNull);

        child<QPushButton>(items, "filterClearButton")->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        execOk("INSERT INTO mage_shell.items (name) VALUES (NULL);");
        auto restore = qScopeGuard([&] { execOk("DELETE FROM mage_shell.items WHERE name IS NULL;"); });
        cell(0, 1, "更新");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 4, 15000);
        cell(3, 1, "クイックフィルター/name IS NULL");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 1, 15000);
        QVERIFY(filter().op == FilterOp::IsNull);
    }

    void workspaceHeaderMenuFiltersResizesAndReorders()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QHeaderView *header = grid->horizontalHeader();
        auto click = [&](int section, const QString &choose = {}) {
            return rightClick(header->viewport(), QPoint(header->sectionViewportPosition(section) + 5, header->height() / 2),
                              choose);
        };
        QVERIFY(header->sectionsMovable());

        bool valueFocused = false;
        const QMetaObject::Connection watch = connect(qApp, &QApplication::focusChanged, this, [&](QWidget *, QWidget *now) {
            valueFocused = valueFocused || (now && now->objectName() == "valueEdit");
        });
        const auto unwatch = qScopeGuard([&] { disconnect(watch); });
        click(1, "この列でフィルタリング");
        QVERIFY(valueFocused);
        const auto rows = items->findChildren<FilterRowWidget *>();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first()->condition().column, QString("name"));

        grid->setColumnWidth(1, 900);
        click(1, "列幅を自動調整");
        QVERIFY(grid->columnWidth(1) < 400);

        header->moveSection(1, 0);
        QCOMPARE(header->visualIndex(1), 0);
        QCOMPARE(header->visualIndex(0), 1);
        grid->selectAll();
        QApplication::clipboard()->setText("stale");
        rightClick(grid->viewport(), grid->visualRect(grid->model()->index(0, 1)).center(), "コピー（3 行）");
        QCOMPARE(QApplication::clipboard()->text(), QString("1\ta\n2\tb\n3\tc"));

        click(1, "降順で並べ替え");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(0, 1).data().toString(), QString("c"), 15000);
        click(1, "この列を非表示");
        QVERIFY(grid->isColumnHidden(1));
        QVERIFY(!grid->isColumnHidden(0));

        click(0, "列の表示と位置をリセット");
        QCOMPARE(header->visualIndex(0), 0);
        QCOMPARE(header->visualIndex(1), 1);
        QVERIFY(!grid->isColumnHidden(1));

        child<QToolButton>(items, "structureTabButton")->click();
        QVERIFY(!header->sectionsMovable());
    }

    void workspaceTruncateReloadsTheOpenTableTab()
    {
        execOk("CREATE TABLE mage_shell.trn_t (id INT PRIMARY KEY);");
        execOk("INSERT INTO mage_shell.trn_t VALUES (1),(2),(3);");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.trn_t;"); });
        emit m_ctx->openTableRequested("trn_t");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        auto *grid = child<QTableView>(tab, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        auto *form = child<QWidget>(m_window, "detailForm");
        auto estimate = [&] {
            for (const QLineEdit *edit : form->findChildren<QLineEdit *>())
                if (edit->accessibleName() == "rows")
                    return edit->text();
            return QString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(estimate(), QString("3"), 15000);

        emit m_ctx->tablesChanged();
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTables().contains("trn_t"), 15000);
        auto confirm = onModal([](QWidget *w) {
            for (QAbstractButton *b : qobject_cast<QMessageBox *>(w)->buttons())
                if (b->text() == "空にする")
                    b->click();
        });
        tableMenu("trn_t", "データを空にする（TRUNCATE）…");
        QTRY_COMPARE_WITH_TIMEOUT(scalar("SELECT COUNT(*) FROM mage_shell.trn_t"), QString("0"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 0, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(estimate(), QString("0"), 15000);
    }

    void workspaceStructureTabDoesNotWidenTheWindow()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        QApplication::processEvents();
        const int dataMin = m_window->minimumSizeHint().width(), dataTab = items->minimumSizeHint().width();
        child<QToolButton>(items, "structureTabButton")->click();
        QApplication::processEvents();
        QVERIFY2(items->minimumSizeHint().width() < 400, qPrintable(QString("%1 -> %2").arg(dataTab).arg(items->minimumSizeHint().width())));
        QCOMPARE(m_window->minimumSizeHint().width(), dataMin);
    }

    void workspaceDropClosesTheTableTab()
    {
        execOk("CREATE TABLE mage_shell.drp_t (id INT PRIMARY KEY);");
        const auto cleanup = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.drp_t;"); });
        emit m_ctx->openTableRequested("drp_t");
        auto *tabs = m_window->findChild<WorkTabs *>();
        QTRY_COMPARE_WITH_TIMEOUT(tabs->tableTabs().size(), 1, 15000);
        emit m_ctx->tablesChanged();
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTables().contains("drp_t"), 15000);
        auto confirm = onModal([](QWidget *w) {
            for (QAbstractButton *b : qobject_cast<QMessageBox *>(w)->buttons())
                if (b->text() == "削除")
                    b->click();
        });
        tableMenu("drp_t", "削除…");
        QTRY_COMPARE_WITH_TIMEOUT(scalar("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'drp_t'"),
                                  QString("0"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->tableTabs().size(), 0, 15000);
    }

    void workspaceTableRowEstimateFollowsTruncate()
    {
        execOk("CREATE TABLE mage_shell.est_t (id INT PRIMARY KEY);");
        execOk("INSERT INTO mage_shell.est_t VALUES (1),(2),(3),(4);");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.est_t;"); });
        const QString rows = "SELECT TABLE_ROWS FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'est_t'";
        QCOMPARE(scalar(rows), QString("4"));
        execOk("TRUNCATE TABLE mage_shell.est_t;");
        QCOMPARE(scalar(rows), QString("0"));
    }

    void workspaceEditorDdlReachesTheSidebar()
    {
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.edd_t;"); });
        emit m_ctx->openSqlRequested("CREATE TABLE mage_shell.edd_t (id INT);");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        query->runAll();
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTables().contains("edd_t"), 15000);
    }

    void workspaceStructureNameRenamesTheTable()
    {
        execOk("CREATE TABLE mage_shell.ren_a (id INT PRIMARY KEY);");
        const auto drop = qScopeGuard([&] {
            execOk("DROP TABLE IF EXISTS mage_shell.ren_a;");
            execOk("DROP TABLE IF EXISTS mage_shell.ren_b;");
        });
        auto *tabs = m_window->findChild<WorkTabs *>();
        emit m_ctx->openTableRequested("ren_a");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        child<QToolButton>(tab, "structureTabButton")->click();
        auto *edit = child<QLineEdit>(tab, "structureNameEdit");
        QVERIFY(!edit->isReadOnly());
        QTRY_COMPARE_WITH_TIMEOUT(child<QTableView>(tab, "dataTable")->model()->rowCount(), 1, 15000);
        edit->setFocus();
        auto tables = [&](const QString &name) {
            return scalar("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = '" + name + "'");
        };

        edit->setText("zzz");
        QTest::keyClick(edit, Qt::Key_Escape);
        QCOMPARE(edit->text(), QString("ren_a"));
        for (const QString &same : {QString(), QString("ren_a")}) {
            edit->setText(same);
            QTest::keyClick(edit, Qt::Key_Return);
            QCOMPARE(edit->text(), QString("ren_a"));
        }

        QStringList asked;
        auto yes = clickBoxes(QMessageBox::Yes, &asked);
        edit->setText("items");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(asked, QStringList({"テーブル「ren_a」の名前を「items」に変更しますか？",
                                     "「items」という名前のテーブルは既にあります。"}));
        QCOMPARE(edit->text(), QString("ren_a"));
        QCOMPARE(tables("ren_a"), QString("1"));

        yes.reset();
        asked.clear();
        auto no = clickBoxes(QMessageBox::Cancel, &asked);
        edit->setText("ren_b");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(asked, QStringList({"テーブル「ren_a」の名前を「ren_b」に変更しますか？"}));
        QCOMPARE(tables("ren_a"), QString("1"));
        QCOMPARE(tables("ren_b"), QString("0"));
        no.reset();

        auto *grid = child<QTableView>(tab, "dataTable");
        rightClick(grid->viewport(), QPoint(5, 200), "列を追加");
        QCOMPARE(tab->pendingStatements().size(), 1);
        const QString confirmText = "テーブル「ren_a」の名前を「ren_b」に変更しますか？\n\nコミットしていない変更は破棄されます。";
        asked.clear();
        auto cancel = clickBoxes(QMessageBox::Cancel, &asked);
        edit->setText("ren_b");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(asked, QStringList({confirmText}));
        QCOMPARE(tab->pendingStatements().size(), 1);
        QCOMPARE(tables("ren_b"), QString("0"));
        QCOMPARE(edit->text(), QString("ren_a"));

        asked.clear();
        cancel = clickBoxes(QMessageBox::Yes, &asked);
        edit->setText("ren_b");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(asked, QStringList({confirmText}));
        QTRY_COMPARE_WITH_TIMEOUT(tables("ren_b"), QString("1"), 15000);
        QCOMPARE(tables("ren_a"), QString("0"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'ren_b'"),
                 QString("1"));
        QTRY_COMPARE_WITH_TIMEOUT(tabs->tableTabs().size(), 1, 15000);
        auto *renamed = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(renamed);
        QCOMPARE(renamed->table(), QString("ren_b"));
    }

    void workspaceRefusedRenameKeepsPendingEdits()
    {
        execOk("CREATE TABLE mage_shell.ren_taken (id INT PRIMARY KEY);");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE IF EXISTS mage_shell.ren_taken;"); });
        reloadSidebar({"items", "ren_taken"});
        TableTab *items = openItems();
        QVERIFY(items);
        child<QToolButton>(items, "structureTabButton")->click();
        auto *grid = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        rightClick(grid->viewport(), QPoint(5, 200), "列を追加");
        QCOMPARE(items->pendingStatements().size(), 1);

        QStringList boxes;
        const auto yes = clickBoxes(QMessageBox::Yes, &boxes);
        auto *edit = child<QLineEdit>(items, "structureNameEdit");
        edit->setText("ren_taken");
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(boxes, QStringList({"テーブル「items」の名前を「ren_taken」に変更しますか？\n\nコミットしていない変更は破棄されます。",
                                     "「ren_taken」という名前のテーブルは既にあります。"}));
        QCOMPARE(items->pendingStatements().size(), 1);
        QCOMPARE(edit->text(), QString("items"));
    }

    void workspaceStructureMenuStagesColumnEdits()
    {
        TableTab *items = openItems();
        QVERIFY(items);
        child<QToolButton>(items, "structureTabButton")->click();
        auto *grid = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        auto cell = [&](int row, const QString &choose = {}) {
            return rightClick(grid->viewport(), grid->visualRect(grid->model()->index(row, 1)).center(), choose);
        };
        auto columnCount = [&] {
            return scalar("SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'items'");
        };
        const QString alter = "ALTER TABLE `mage_shell`.`items`\n  ";

        grid->clearSelection();
        QCOMPARE(rightClick(grid->viewport(), QPoint(5, 300)),
                 QStringList({"列を追加", "列を複製 (off)", "列名をコピー (off)", "行をコピー (off)", "NULL にする (off)",
                              "空文字にする (off)", "デフォルトなしにする (off)", "上へ移動 (off)", "下へ移動 (off)",
                              "列を削除 (off)"}));

        cell(1, "列を複製");
        QCOMPARE(items->pendingStatements(), QStringList({alter + "ADD COLUMN `name_copy` VARCHAR(20) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci NULL DEFAULT NULL;"}));
        QCOMPARE(columnCount(), QString("2"));
        QCOMPARE(grid->model()->rowCount(), 3);
        cell(1, "列を複製");
        QCOMPARE(items->pendingStatements().size(), 1);
        items->discardChanges();
        QCOMPARE(grid->model()->rowCount(), 2);

        cell(0, "列を複製");
        QCOMPARE(items->pendingStatements(), QStringList({alter + "ADD COLUMN `id_copy` INT NOT NULL AFTER `id`;"}));
        items->discardChanges();

        QApplication::clipboard()->setText("stale");
        cell(1, "列名をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("name"));
        cell(1, "行をコピー");
        QCOMPARE(QApplication::clipboard()->text().split('\t').mid(0, 3), QStringList({"2", "name", "varchar(20)"}));
        grid->selectAll();
        cell(1, "列名をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("id\nname"));
        QVERIFY(cell(1).contains("列を複製 (off)"));

        grid->clearSelection();
        cell(1, "列を削除");
        QTRY_COMPARE(items->pendingStatements(), QStringList({alter + "DROP COLUMN `name`;"}));
        QCOMPARE(columnCount(), QString("2"));
        QVERIFY(cell(1).contains("列を削除 (off)"));
        items->discardChanges();
        QVERIFY(items->pendingStatements().isEmpty());
    }

    void workspaceIndexMenuStagesIndexEdits()
    {
        execOk("CREATE INDEX idx_name ON mage_shell.items (name);");
        const auto drop = qScopeGuard([&] { execOk("DROP INDEX idx_name ON mage_shell.items;"); });
        TableTab *items = openItems();
        QVERIFY(items);
        child<QToolButton>(items, "indexTabButton")->click();
        auto *grid = child<QTableView>(items, "dataTable");
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        auto row = [&](int r, const QString &choose = {}) {
            return rightClick(grid->viewport(), grid->visualRect(grid->model()->index(r, 0)).center(), choose);
        };
        const int idx = grid->model()->index(0, 0).data().toString() == "idx_name" ? 0 : 1;
        const QString alter = "ALTER TABLE `mage_shell`.`items`\n  ";
        auto indexCount = [&] {
            return scalar("SELECT COUNT(DISTINCT INDEX_NAME) FROM information_schema.STATISTICS WHERE TABLE_SCHEMA = 'mage_shell' AND TABLE_NAME = 'items'");
        };

        grid->clearSelection();
        QCOMPARE(rightClick(grid->viewport(), QPoint(5, 300)),
                 QStringList({"インデックスを追加…", "インデックスを編集… (off)", "インデックス名をコピー (off)", "インデックスを削除 (off)"}));
        QCOMPARE(row(idx), QStringList({"インデックスを追加…", "インデックスを編集…", "インデックス名をコピー", "インデックスを削除"}));

        QApplication::clipboard()->setText("stale");
        row(idx, "インデックス名をコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("idx_name"));

        row(idx, "インデックスを削除");
        QTRY_COMPARE(items->pendingStatements(), QStringList({alter + "DROP INDEX `idx_name`;"}));
        QCOMPARE(indexCount(), QString("2"));
        QVERIFY(row(idx).contains("インデックスを編集… (off)"));
        items->discardChanges();

        QString dialogClass;
        QString name;
        auto edit = onModal([&](QWidget *w) {
            dialogClass = w->metaObject()->className();
            name = w->findChild<QLineEdit *>("indexNameField")->text();
            w->findChild<QLineEdit *>("indexNameField")->setText("idx_label");
            qobject_cast<QDialog *>(w)->accept();
        });
        row(idx, "インデックスを編集…");
        QTRY_VERIFY(!dialogClass.isEmpty());
        QCOMPARE(dialogClass, QString("IndexDialog"));
        QCOMPARE(name, QString("idx_name"));
        QCOMPARE(items->pendingStatements(), QStringList({alter + "RENAME INDEX `idx_name` TO `idx_label`;"}));
        QCOMPARE(indexCount(), QString("2"));
        items->discardChanges();

        dialogClass.clear();
        auto add = onModal([&](QWidget *w) {
            dialogClass = w->metaObject()->className();
            qobject_cast<QDialog *>(w)->reject();
        });
        row(idx, "インデックスを追加…");
        QTRY_COMPARE(dialogClass, QString("IndexDialog"));
        QVERIFY(items->pendingStatements().isEmpty());
    }

    void workspaceTriggersDialogListsShowsAndDrops()
    {
        execOk("CREATE TABLE mage_shell.trg_t (id INT PRIMARY KEY, n INT);");
        const auto drop = qScopeGuard([&] {
            execOk("DROP TABLE mage_shell.trg_t;");
            execOk("DROP TRIGGER IF EXISTS mage_shell.trg_tpl;");
        });
        execOk("CREATE TRIGGER trg_before BEFORE INSERT ON mage_shell.trg_t FOR EACH ROW SET NEW.n = 1;");
        execOk("CREATE TRIGGER trg_after AFTER UPDATE ON mage_shell.trg_t FOR EACH ROW SET @x = 1;");
        emit m_ctx->openTableRequested("trg_t");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        auto dialog = [&] { return tab->findChild<QDialog *>("triggersDialog"); };
        auto createText = [&] {
            return child<QPlainTextEdit>(dialog(), "triggerText")->toPlainText().remove(QRegularExpression("DEFINER=\\S+ "));
        };
        auto *list = [&] {
            child<QPushButton>(tab, "triggersButton")->click();
            return child<QTableView>(dialog(), "triggerList");
        }();
        QTRY_COMPARE_WITH_TIMEOUT(list->model()->rowCount(), 2, 15000);
        QStringList rows;
        for (int r = 0; r < 2; ++r)
            rows << list->model()->index(r, 0).data().toString() + "/" + list->model()->index(r, 1).data().toString() + "/"
                        + list->model()->index(r, 2).data().toString();
        QCOMPARE(rows, QStringList({"trg_after/AFTER/UPDATE", "trg_before/BEFORE/INSERT"}));
        QTRY_COMPARE(createText(),
                     QString("CREATE TRIGGER `trg_after` AFTER UPDATE ON `trg_t` FOR EACH ROW SET @x = 1;"));
        list->setCurrentIndex(list->model()->index(1, 0));
        QTRY_COMPARE(createText(),
                     QString("CREATE TRIGGER `trg_before` BEFORE INSERT ON `trg_t` FOR EACH ROW SET NEW.n = 1;"));

        QStringList asked;
        auto confirm = clickBoxes(QMessageBox::NoButton, &asked);
        child<QPushButton>(dialog(), "triggerDeleteButton")->click();
        QCOMPARE(asked, QStringList({"トリガー「trg_before」を削除しますか？\n\nこの操作は元に戻せません。"}));
        QTRY_COMPARE_WITH_TIMEOUT(list->model()->rowCount(), 1, 15000);
        QCOMPARE(scalar("SELECT GROUP_CONCAT(TRIGGER_NAME) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA = 'mage_shell'"),
                 QString("trg_after"));
        QTRY_COMPARE(createText().left(37), QString("CREATE TRIGGER `trg_after` AFTER UPDA"));
        child<QPushButton>(dialog(), "triggerDeleteButton")->click();
        QTRY_VERIFY_WITH_TIMEOUT(child<QLabel>(dialog(), "triggersEmpty")->isVisibleTo(dialog()), 15000);
        QCOMPARE(child<QLabel>(dialog(), "triggersEmpty")->text(), QString("トリガーはありません"));
        QVERIFY(!child<QPushButton>(dialog(), "triggerDeleteButton")->isEnabled());
        confirm.reset();

        child<QPushButton>(dialog(), "triggerAddButton")->click();
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        const QString text = query->editor()->toPlainText();
        QVERIFY(text.startsWith("CREATE TRIGGER `` BEFORE INSERT ON `mage_shell`.`trg_t`\nFOR EACH ROW\n"));
        QCOMPARE(query->editor()->textCursor().position(), 16);
        QVERIFY(!text.contains("DELIMITER"));
        QString named = text;
        execOk(named.insert(16, "trg_tpl"));
        QCOMPARE(scalar("SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_NAME = 'trg_tpl'"), QString("1"));
    }

    void workspaceDdlDialogShowsTheTableFacts()
    {
        execOk("CREATE TABLE mage_shell.ddl_t (id INT AUTO_INCREMENT PRIMARY KEY) AUTO_INCREMENT = 42;");
        const auto drop = qScopeGuard([&] { execOk("DROP TABLE mage_shell.ddl_t;"); });
        emit m_ctx->openTableRequested("ddl_t");
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        QVERIFY(tab);
        child<QPushButton>(tab, "ddlButton")->click();
        QTRY_VERIFY_WITH_TIMEOUT(tab->findChild<QLabel *>("ddlInfo"), 15000);
        auto *info = child<QLabel>(tab, "ddlInfo");
        QVERIFY2(QRegularExpression("^エンジン: InnoDB　AUTO_INCREMENT: 42　推定行数: \\d+　作成日時: \\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d$")
                     .match(info->text()).hasMatch(),
                 qPrintable(info->text()));
        auto *ddl = child<QPlainTextEdit>(tab, "ddlText");
        QVERIFY(ddl->toPlainText().startsWith("CREATE TABLE `ddl_t` ("));
        QApplication::clipboard()->setText("stale");
        QPushButton *copy = nullptr;
        for (QPushButton *b : ddl->window()->findChildren<QPushButton *>())
            if (b->text() == "コピー")
                copy = b;
        QVERIFY(copy);
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), ddl->toPlainText());
        ddl->window()->close();
    }

    void workspaceResultSelectionShowsTheRowInDetails()
    {
        emit m_ctx->openSqlRequested("SELECT id, name FROM items ORDER BY id;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QTableView *grid = query->resultTable();
        QWidget *form = child<QWidget>(m_window, "detailForm");
        auto details = [&] {
            QStringList out;
            for (const QLineEdit *edit : form->findChildren<QLineEdit *>())
                out << edit->accessibleName() + "=" + (edit->text().isEmpty() ? edit->placeholderText() : edit->text());
            return out;
        };
        query->runAll();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 3, 15000);
        QCOMPARE(details(), QStringList());
        QVERIFY(child<QLabel>(m_window, "noRowLabel")->isVisibleTo(form));

        grid->setCurrentIndex(grid->model()->index(1, 1));
        QCOMPARE(details(), QStringList({"id=2", "name=b"}));
        QVERIFY(!child<QLabel>(m_window, "noRowLabel")->isVisibleTo(form));

        TableTab *items = openItems();
        QVERIFY(items);
        QTRY_COMPARE(details().size(), 5);
        m_tabs->setCurrentWidget(query);
        QCOMPARE(details(), QStringList({"id=2", "name=b"}));

        query->runAll();
        QTRY_COMPARE_WITH_TIMEOUT(details(), QStringList(), 15000);
        grid->setCurrentIndex(grid->model()->index(2, 0));
        QCOMPARE(details(), QStringList({"id=3", "name=c"}));
        m_tabs->setCurrentWidget(items);
        QTRY_COMPARE(details().size(), 5);
        QVERIFY(!details().contains("id=3"));
    }

    void workspaceResultMenuCopiesTheSelection()
    {
        emit m_ctx->openSqlRequested("SELECT 1 AS id, 'a' AS name UNION ALL SELECT 2, 'b';");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QTableView *grid = query->resultTable();
        auto click = [&](const QString &choose = {}) {
            return rightClick(grid->viewport(), QPoint(20, 10), choose);
        };
        QCOMPARE(click(), QStringList());

        query->runAll();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        grid->clearSelection();
        QCOMPARE(click(), QStringList({"コピー (off)", "列名付きでコピー (off)", "形式を指定してコピー (off)"}));

        grid->selectAll();
        QCOMPARE(click(), QStringList({"コピー", "列名付きでコピー", "形式を指定してコピー"}));
        click("コピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("1\ta\n2\tb"));
        click("列名付きでコピー");
        QCOMPARE(QApplication::clipboard()->text(), QString("id\tname\n1\ta\n2\tb"));
        click("形式を指定してコピー/CSV");
        QCOMPARE(QApplication::clipboard()->text(), QString("id,name\n1,a\n2,b"));
        click("形式を指定してコピー/JSON");
        QCOMPARE(QApplication::clipboard()->text(),
                 QString("[\n    {\n        \"id\": 1,\n        \"name\": \"a\"\n    },\n    {\n        \"id\": 2,\n        \"name\": \"b\"\n    }\n]"));
        click("形式を指定してコピー/Markdown 表");
        QCOMPARE(QApplication::clipboard()->text(), QString("| id | name |\n| --- | --- |\n| 1 | a |\n| 2 | b |"));
        // No source table (a UNION of literals): an INSERT would name a table that does not exist.
        QApplication::clipboard()->setText("stale");
        rightClick(grid->viewport(), QPoint(20, 10), "形式を指定してコピー/INSERT 文");
        QCOMPARE(QApplication::clipboard()->text(), QString("stale"));
    }

    void workspaceResultInsertNamesTheSourceTable()
    {
        emit m_ctx->openSqlRequested("SELECT id, name FROM items WHERE id < 3 ORDER BY id;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        QTableView *grid = query->resultTable();
        query->runAll();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->rowCount(), 2, 15000);
        grid->selectAll();
        rightClick(grid->viewport(), QPoint(20, 10), "形式を指定してコピー/INSERT 文");
        QCOMPARE(QApplication::clipboard()->text(),
                 QString("INSERT INTO `items` (`id`, `name`) VALUES ('1', 'a');\nINSERT INTO `items` (`id`, `name`) VALUES ('2', 'b');"));
    }

    void workspaceSqlEditorShowsTheCursorPosition()
    {
        emit m_ctx->openSqlRequested("SELECT 1;\nSELECT 22;");
        auto *query = qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
        QVERIFY(query);
        CodeEditor *editor = query->editor();
        auto *label = child<QLabel>(query, "cursorPositionLabel");
        auto place = [&](int position) {
            QTextCursor cursor = editor->textCursor();
            cursor.setPosition(position);
            editor->setTextCursor(cursor);
        };
        place(0);
        QCOMPARE(label->text(), QString("行 1, 列 1"));
        place(17);
        QCOMPARE(label->text(), QString("行 2, 列 8"));
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_End);
        QCOMPARE(label->text(), QString("行 2, 列 11"));
        QTest::keyClick(editor, Qt::Key_Up);
        QCOMPARE(label->text(), QString("行 1, 列 10"));
        QCOMPARE(child<QLabel>(query, "resultInfoLabel")->text(), QString());
    }

    SqlEditorTab *openSql(const QString &sql)
    {
        emit m_ctx->openSqlRequested(sql);
        return qobject_cast<SqlEditorTab *>(m_tabs->currentWidget());
    }

    void runAndWait(SqlEditorTab *query)
    {
        query->runAll();
        QTRY_VERIFY_WITH_TIMEOUT(!query->isRunning(), 15000);
    }

    void workspaceMultipleStatementsGetOneResultTabEach()
    {
        auto *query = openSql("SELECT 1 AS a; SET @mage_x = 1; SELECT 2 AS b;");
        QVERIFY(query);
        auto *tabs = child<QTabBar>(query, "resultTabs");
        auto *info = child<QLabel>(query, "resultInfoLabel");
        auto *message = child<QLabel>(query, "resultMessageLabel");
        auto *exportButton = child<QPushButton>(query, "exportButton");
        QAbstractItemModel *grid = query->resultTable()->model();
        QVERIFY(tabs->isHidden());

        runAndWait(query);
        QVERIFY(!tabs->isHidden());
        QCOMPARE(tabs->count(), 3);
        QStringList titles;
        for (int i = 0; i < tabs->count(); ++i)
            titles << tabs->tabText(i);
        QCOMPARE(titles, QStringList({"結果 1", "結果 2", "結果 3"}));
        QCOMPARE(tabs->currentIndex(), 2);
        QCOMPARE(grid->headerData(0, Qt::Horizontal).toString(), QString("b"));
        QCOMPARE(grid->index(0, 0).data().toString(), QString("2"));
        QVERIFY(message->isHidden());
        QVERIFY(info->text().startsWith("1 行　"));
        QVERIFY(exportButton->isEnabled());

        tabs->setCurrentIndex(1);
        QCOMPARE(grid->rowCount(), 0);
        QVERIFY(!message->isHidden());
        QCOMPARE(message->text(), QString("0 行に影響しました"));
        QVERIFY(info->text().startsWith("0 行に影響しました　"));
        QVERIFY(!exportButton->isEnabled());

        tabs->setCurrentIndex(0);
        QCOMPARE(grid->headerData(0, Qt::Horizontal).toString(), QString("a"));
        QCOMPARE(grid->index(0, 0).data().toString(), QString("1"));
        QVERIFY(message->isHidden());
        QVERIFY(exportButton->isEnabled());
    }

    void workspaceFailedStatementStopsTheBatchAndKeepsItsTab()
    {
        auto *query = openSql("SELECT 1 AS a; SELECT * FROM no_such_table; SELECT 3 AS c;");
        QVERIFY(query);
        auto *tabs = child<QTabBar>(query, "resultTabs");
        auto *message = child<QLabel>(query, "resultMessageLabel");
        runAndWait(query);
        QCOMPARE(tabs->count(), 2);
        // The failure is shown, not the result set before it.
        QCOMPARE(tabs->currentIndex(), 1);
        QCOMPARE(query->resultTable()->model()->rowCount(), 0);
        QVERIFY2(message->text().contains("no_such_table"), qPrintable(message->text()));
        QVERIFY(message->styleSheet().contains(Theme::instance().tokens().danger.name()));
        QVERIFY(child<QLabel>(query, "resultInfoLabel")->text().startsWith("エラー"));

        tabs->setCurrentIndex(0);
        QCOMPARE(query->resultTable()->model()->headerData(0, Qt::Horizontal).toString(), QString("a"));
    }

    void workspaceSingleStatementShowsNoResultTabs()
    {
        auto *query = openSql("SELECT 5 AS e;");
        QVERIFY(query);
        runAndWait(query);
        QVERIFY(child<QTabBar>(query, "resultTabs")->isHidden());
        QCOMPARE(query->resultTable()->model()->index(0, 0).data().toString(), QString("5"));
        QVERIFY(child<QLabel>(query, "resultInfoLabel")->text().startsWith("1 行　"));

        query->editor()->setPlainText("SELECT 1 AS a; SELECT 2 AS b;");
        runAndWait(query);
        QVERIFY(!child<QTabBar>(query, "resultTabs")->isHidden());
        query->editor()->setPlainText("SELECT 6 AS f;");
        runAndWait(query);
        QVERIFY(child<QTabBar>(query, "resultTabs")->isHidden());
    }

    void workspaceRowLimitComboSetsTheLimitOfEveryEditor()
    {
        clearEditorPreferences();
        auto cleanup = qScopeGuard(clearEditorPreferences);
        auto *first = openSql("SELECT 1");
        auto *second = openSql("WITH RECURSIVE s (i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM s WHERE i < 500) SELECT i FROM s");
        QVERIFY(first && second);
        auto *firstCombo = child<QComboBox>(first, "rowLimitCombo");
        auto *secondCombo = child<QComboBox>(second, "rowLimitCombo");
        QStringList items;
        for (int i = 0; i < firstCombo->count(); ++i)
            items << firstCombo->itemText(i);
        QCOMPARE(items, QStringList({"制限なし", "100", "500", "1,000", "5,000", "10,000", "50,000", "100,000", "500,000"}));
        QCOMPARE(firstCombo->currentText(), QString("10,000"));

        firstCombo->setCurrentIndex(firstCombo->findText("100"));
        QCOMPARE(AppSettings::resultRowLimit(), 100);
        QCOMPARE(QSettings().value("resultRowLimit").toInt(), 100);
        QCOMPARE(secondCombo->currentText(), QString("100"));
        runAndWait(second);
        QCOMPARE(second->resultTable()->model()->rowCount(), 100);
        QVERIFY2(child<QLabel>(second, "resultInfoLabel")->text().startsWith("先頭 100 行を表示しています"),
                 qPrintable(child<QLabel>(second, "resultInfoLabel")->text()));

        ConnectionStore store(m_dir.filePath("row-limit-connections.json"));
        SettingsDialog dialog(&store, {});
        QCOMPARE(child<QSpinBox>(&dialog, "rowLimitSpin")->value(), 100);

        secondCombo->setCurrentIndex(secondCombo->findText("制限なし"));
        QCOMPARE(AppSettings::resultRowLimit(), 0);
        QCOMPARE(firstCombo->currentText(), QString("制限なし"));
        runAndWait(second);
        QCOMPARE(second->resultTable()->model()->rowCount(), 500);
        QVERIFY(child<QLabel>(second, "resultInfoLabel")->text().startsWith("500 行　"));

        child<QSpinBox>(&dialog, "rowLimitSpin")->setValue(250000);
        QCOMPARE(firstCombo->currentText(), QString("250,000"));
        QCOMPARE(firstCombo->count(), 10);
    }

    void workspaceRunMenuRunsAndSaves()
    {
        auto *query = openSql("SELECT 1 AS first;\nSELECT 2 AS second;");
        QVERIFY(query);
        QMenu *menu = child<QToolButton>(query, "runMenuButton")->menu();
        QStringList titles;
        for (const QAction *a : menu->actions())
            if (!a->isSeparator())
                titles << a->text();
        QCOMPARE(titles, QStringList({"すべて実行", "カーソル位置の文を実行", "クエリに追加", "SQL をファイルに保存…"}));
        QAbstractItemModel *grid = query->resultTable()->model();

        QTextCursor cursor = query->editor()->textCursor();
        cursor.setPosition(3);
        query->editor()->setTextCursor(cursor);
        actionAt(menu, "カーソル位置の文を実行")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(grid->headerData(0, Qt::Horizontal).toString(), QString("first"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!query->isRunning(), 15000);
        QVERIFY(child<QTabBar>(query, "resultTabs")->isHidden());

        actionAt(menu, "すべて実行")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(child<QTabBar>(query, "resultTabs")->count(), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(grid->headerData(0, Qt::Horizontal).toString(), QString("second"), 15000);

        QTimer::singleShot(0, query, [] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->setTextValue("menu-saved");
            dialog->accept();
        });
        actionAt(menu, "クエリに追加")->trigger();
        QCOMPARE(m_ctx->queries()->savedQueries().size(), 1);
        QCOMPARE(m_ctx->queries()->savedQueries().first().name, QString("menu-saved"));
        QCOMPARE(m_ctx->queries()->savedQueries().first().sql, QString("SELECT 1 AS first;\nSELECT 2 AS second;"));
        m_ctx->queries()->removeQuery("menu-saved");

        const QString path = m_dir.filePath("menu-saved.sql");
        query->editor()->setPlainText("SELECT '日本語';");
        QTimer::singleShot(0, query, [path] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->selectFile(path);
            static_cast<QDialog *>(dialog)->accept();
        });
        actionAt(menu, "SQL をファイルに保存…")->trigger();
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QString("SELECT '日本語';").toUtf8());
    }

    void workspaceFormatMenuFormatsCompressesAndIndents()
    {
        clearEditorPreferences();
        auto cleanup = qScopeGuard(clearEditorPreferences);
        auto *query = openSql({});
        QVERIFY(query);
        QMenu *menu = child<QToolButton>(query, "formatMenuButton")->menu();
        QStringList titles;
        for (const QAction *a : menu->actions())
            titles << a->text();
        QCOMPARE(titles, QStringList({"整形", "圧縮", "インデント"}));
        QMenu *indent = actionAt(menu, "インデント")->menu();
        QCOMPARE(indent->actions().size(), 4);
        CodeEditor *editor = query->editor();
        const QString source = "select a,  b from t where s = 'p  q' and k in (select 1)";

        editor->setPlainText(source);
        actionAt(menu, "整形")->trigger();
        QCOMPARE(editor->toPlainText(), QString("SELECT a, b\nFROM t\nWHERE s = 'p  q' AND k IN (\n    SELECT 1)"));

        actionAt(menu, "インデント/スペース 2")->trigger();
        QCOMPARE(AppSettings::formatIndent(), 2);
        QCOMPARE(QSettings().value("formatIndent").toInt(), 2);
        editor->setPlainText(source);
        actionAt(menu, "整形")->trigger();
        QCOMPARE(editor->toPlainText(), QString("SELECT a, b\nFROM t\nWHERE s = 'p  q' AND k IN (\n  SELECT 1)"));

        actionAt(menu, "インデント/タブ")->trigger();
        QCOMPARE(AppSettings::formatIndent(), 0);
        editor->setPlainText(source);
        actionAt(menu, "整形")->trigger();
        QCOMPARE(editor->toPlainText(), QString("SELECT a, b\nFROM t\nWHERE s = 'p  q' AND k IN (\n\tSELECT 1)"));

        actionAt(menu, "インデント/スペース 8")->trigger();
        QCOMPARE(AppSettings::formatIndent(), 8);
        emit indent->aboutToShow();
        QStringList checked;
        for (const QAction *a : indent->actions())
            if (a->isChecked())
                checked << a->text();
        QCOMPARE(checked, QStringList({"スペース 8"}));

        editor->setPlainText("select  1 -- note  here\n  from `a  b`\n where x = 'p  q';\n");
        actionAt(menu, "圧縮")->trigger();
        QCOMPARE(editor->toPlainText(), QString("select 1 /* note  here */ from `a  b` where x = 'p  q';"));
    }

    void workspaceEditorSettingsApplyToEveryEditor()
    {
        clearEditorPreferences();
        auto cleanup = qScopeGuard(clearEditorPreferences);
        auto *first = openSql("SELECT 1");
        auto *second = openSql("SELECT 2");
        QVERIFY(first && second);
        const auto flags = [](CodeEditor *e) { return e->document()->defaultTextOption().flags(); };
        const int defaultSize = first->editor()->font().pixelSize();
        for (CodeEditor *e : {first->editor(), second->editor()}) {
            QCOMPARE(e->lineWrapMode(), QPlainTextEdit::NoWrap);
            QVERIFY(!(flags(e) & QTextOption::ShowTabsAndSpaces));
            QCOMPARE(e->extraSelections().size(), 1);
        }

        QMenu *menu = child<QToolButton>(first, "editorSettingsButton")->menu();
        auto *size = menu->findChild<QDoubleSpinBox *>("editorFontSizeSpin");
        QVERIFY(size);
        QCOMPARE(size->minimum(), 9.0);
        QCOMPARE(size->maximum(), 28.0);
        QCOMPARE(size->value(), 12.5);
        size->setValue(18);
        QCOMPARE(AppSettings::editorFontSize(), 18.0);
        QCOMPARE(QSettings().value("editorFontSize").toDouble(), 18.0);
        QVERIFY(defaultSize != 18);
        for (CodeEditor *e : {first->editor(), second->editor()})
            QCOMPARE(e->font().pixelSize(), 18);

        QStringList titles;
        for (const QAction *a : menu->actions())
            if (!a->text().isEmpty())
                titles << a->text();
        QCOMPARE(titles, QStringList({"行の折り返し", "不可視文字の表示", "現在の行を強調"}));
        QVERIFY(actionAt(menu, "現在の行を強調")->isChecked());
        actionAt(menu, "行の折り返し")->trigger();
        actionAt(menu, "不可視文字の表示")->trigger();
        actionAt(menu, "現在の行を強調")->trigger();
        QVERIFY(AppSettings::editorWrap() && AppSettings::editorShowWhitespace() && !AppSettings::editorHighlightLine());
        for (CodeEditor *e : {first->editor(), second->editor()}) {
            QCOMPARE(e->lineWrapMode(), QPlainTextEdit::WidgetWidth);
            QVERIFY(flags(e) & QTextOption::ShowTabsAndSpaces);
            QCOMPARE(e->extraSelections().size(), 0);
        }

        // An editor opened afterwards starts with the saved values, and its menu shows them.
        auto *third = openSql("SELECT 3");
        QVERIFY(third);
        QCOMPARE(third->editor()->font().pixelSize(), 18);
        QCOMPARE(third->editor()->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QVERIFY(flags(third->editor()) & QTextOption::ShowTabsAndSpaces);
        QCOMPARE(third->editor()->extraSelections().size(), 0);
        QMenu *thirdMenu = child<QToolButton>(third, "editorSettingsButton")->menu();
        QVERIFY(actionAt(thirdMenu, "行の折り返し")->isChecked());
        QVERIFY(!actionAt(thirdMenu, "現在の行を強調")->isChecked());
        QCOMPARE(thirdMenu->findChild<QDoubleSpinBox *>("editorFontSizeSpin")->value(), 18.0);

        actionAt(menu, "行の折り返し")->trigger();
        QCOMPARE(third->editor()->lineWrapMode(), QPlainTextEdit::NoWrap);
        QVERIFY(!actionAt(thirdMenu, "行の折り返し")->isChecked());
    }

    void workspaceExportDialogWritesTheChosenOptions()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        auto *query = openSql("SELECT id, CONCAT(name, ';\"q\"') AS name, NULL AS gone FROM items ORDER BY id");
        QVERIFY(query);
        runAndWait(query);
        QPushButton *exportButton = child<QPushButton>(query, "exportButton");
        QStringList problems;

        // First time: the defaults, every column listed and ticked, at least one needed.
        const QString csv = m_dir.filePath("export-all.csv");
        QString firstFormat, firstDelimiter;
        QStringList firstColumns;
        bool okWithNoColumn = true, okWithOneColumn = false, headerChecked = false;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    firstFormat = d->findChild<QComboBox *>("exportFormat")->currentText();
                    firstDelimiter = d->findChild<QComboBox *>("exportDelimiter")->currentData().toString();
                    headerChecked = d->findChild<QCheckBox *>("exportHeader")->isChecked();
                    auto *list = d->findChild<QListWidget *>("exportColumns");
                    auto *ok = d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                    for (int i = 0; i < list->count(); ++i) {
                        firstColumns << list->item(i)->text();
                        list->item(i)->setCheckState(Qt::Unchecked);
                    }
                    okWithNoColumn = ok->isEnabled();
                    list->item(1)->setCheckState(Qt::Checked);
                    list->item(2)->setCheckState(Qt::Checked);
                    okWithOneColumn = ok->isEnabled();
                    d->findChild<QLineEdit *>("exportPath")->setText(csv);
                    pick(d, "exportDelimiter", QString(";"));
                    pick(d, "exportQuote", QString("'"));
                    d->findChild<QCheckBox *>("exportHeader")->setChecked(false);
                    pick(d, "exportNull", int(ExportOptions::NullText::Backslash));
                    pick(d, "exportNewline", true);
                    pick(d, "exportEncoding", true);
                },
                &problems);
            exportButton->click();
        }
        QCOMPARE(problems, QStringList());
        QCOMPARE(firstFormat, QString("CSV"));
        QCOMPARE(firstDelimiter, QString(","));
        QVERIFY(headerChecked);
        QCOMPARE(firstColumns, QStringList({"id", "name", "gone"}));
        QVERIFY(!okWithNoColumn);
        QVERIFY(okWithOneColumn);
        QCOMPARE(fileBytes(csv),
                 QByteArray("\xEF\xBB\xBF'a;\"q\"';\\N\r\n'b;\"q\"';\\N\r\n'c;\"q\"';\\N\r\n"));

        // Second time: the last choices are back, JSON takes the suffix over and has no CSV options.
        const QString json = m_dir.filePath("export-all.json");
        QString rememberedDelimiter, pathAfterSwitch;
        bool rememberedHeader = true, rememberedCrlf = false, rememberedBom = false, delimiterEnabled = true, headerEnabled = true;
        QStringList checked;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    rememberedDelimiter = d->findChild<QComboBox *>("exportDelimiter")->currentData().toString();
                    rememberedHeader = d->findChild<QCheckBox *>("exportHeader")->isChecked();
                    rememberedCrlf = d->findChild<QComboBox *>("exportNewline")->currentData().toBool();
                    rememberedBom = d->findChild<QComboBox *>("exportEncoding")->currentData().toBool();
                    auto *list = d->findChild<QListWidget *>("exportColumns");
                    for (int i = 0; i < list->count(); ++i)
                        if (list->item(i)->checkState() == Qt::Checked)
                            checked << list->item(i)->text();
                    pick(d, "exportFormat", int(RowFormat::Json));
                    pathAfterSwitch = d->findChild<QLineEdit *>("exportPath")->text();
                    delimiterEnabled = d->findChild<QComboBox *>("exportDelimiter")->isEnabled();
                    headerEnabled = d->findChild<QCheckBox *>("exportHeader")->isEnabled();
                    d->findChild<QLineEdit *>("exportPath")->setText(json);
                },
                &problems);
            exportButton->click();
        }
        QCOMPARE(problems, QStringList());
        QCOMPARE(rememberedDelimiter, QString(";"));
        QVERIFY(!rememberedHeader && rememberedCrlf && rememberedBom);
        QCOMPARE(checked, QStringList({"id", "name", "gone"}));
        QVERIFY2(pathAfterSwitch.endsWith("export-all.json") || pathAfterSwitch.endsWith("result.json"), qPrintable(pathAfterSwitch));
        QVERIFY(!delimiterEnabled);
        QVERIFY(!headerEnabled);
        QCOMPARE(fileBytes(json),
                 QByteArray("\xEF\xBB\xBF[\r\n"
                            "    {\r\n        \"id\": 1,\r\n        \"name\": \"a;\\\"q\\\"\",\r\n        \"gone\": null\r\n    },\r\n"
                            "    {\r\n        \"id\": 2,\r\n        \"name\": \"b;\\\"q\\\"\",\r\n        \"gone\": null\r\n    },\r\n"
                            "    {\r\n        \"id\": 3,\r\n        \"name\": \"c;\\\"q\\\"\",\r\n        \"gone\": null\r\n    }\r\n]\r\n"));

        // SQL: INSERT statements into the source table of the result; NULL and delimiter do not apply.
        query->editor()->setPlainText("SELECT id, name FROM items WHERE id < 3 ORDER BY id");
        runAndWait(query);
        const QString sql = m_dir.filePath("export-all.sql");
        bool nullEnabled = true;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    pick(d, "exportFormat", int(RowFormat::Insert));
                    nullEnabled = d->findChild<QComboBox *>("exportNull")->isEnabled();
                    d->findChild<QLineEdit *>("exportPath")->setText(sql);
                    pick(d, "exportNewline", false);
                    pick(d, "exportEncoding", false);
                },
                &problems);
            exportButton->click();
        }
        QCOMPARE(problems, QStringList());
        QVERIFY(!nullEnabled);
        QCOMPARE(fileBytes(sql),
                 QByteArray("INSERT INTO `items` (`id`, `name`) VALUES ('1', 'a');\nINSERT INTO `items` (`id`, `name`) VALUES ('2', 'b');\n"));
        QCOMPARE(AppSettings::exportFormat(), RowFormat::Insert);
        QCOMPARE(AppSettings::exportOptions().delimiter, QChar(';'));
        QVERIFY(!AppSettings::exportOptions().crlf && !AppSettings::exportOptions().bom);
    }

    void workspaceExportDialogOptionsReachTheStreamedRows()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        AppSettings::setResultRowLimit(100);
        auto *query = openSql("WITH RECURSIVE s(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM s WHERE n < 150) "
                              "SELECT n, 'x|y' AS v, NULL AS z FROM s");
        QVERIFY(query);
        runAndWait(query);
        QCOMPARE(query->resultTable()->model()->rowCount(), 100);

        const QString path = m_dir.filePath("export-streamed.csv");
        QStringList problems;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    d->findChild<QListWidget *>("exportColumns")->item(0)->setCheckState(Qt::Unchecked);
                    d->findChild<QLineEdit *>("exportPath")->setText(path);
                    pick(d, "exportDelimiter", QString("|"));
                    pick(d, "exportQuote", QString("'"));
                    pick(d, "exportNull", int(ExportOptions::NullText::Keyword));
                    pick(d, "exportNewline", true);
                    pick(d, "exportEncoding", true);
                },
                &problems);
            child<QPushButton>(query, "exportButton")->click();
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 15000);
        }
        QCOMPARE(problems, QStringList());
        QCOMPARE(fileBytes(path), QByteArray("\xEF\xBB\xBF") + "v|z\r\n" + QByteArray("'x|y'|NULL\r\n").repeated(150));
    }

    void workspaceExportDialogExportsTableData()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        TableTab *items = openItems();
        QVERIFY(items);
        QStringList problems;

        // The filter bar exports every page: INSERTs into the table, one column left out.
        const QString filtered = m_dir.filePath("export-filter.sql");
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    d->findChild<QListWidget *>("exportColumns")->item(0)->setCheckState(Qt::Unchecked);
                    pick(d, "exportFormat", int(RowFormat::Insert));
                    d->findChild<QLineEdit *>("exportPath")->setText(filtered);
                },
                &problems);
            child<QPushButton>(items, "filterExportButton")->click();
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(filtered), 15000);
        }
        QCOMPARE(fileBytes(filtered),
                 QByteArray("INSERT INTO `mage_shell`.`items` (`name`) VALUES ('a');\n"
                            "INSERT INTO `mage_shell`.`items` (`name`) VALUES ('b');\n"
                            "INSERT INTO `mage_shell`.`items` (`name`) VALUES ('c');\n"));

        // The sidebar: CSV with options, and the SQL choice there stays the whole-table dump.
        const QString csv = m_dir.filePath("export-sidebar.csv");
        bool optionsOnForCsv = false, noteForCsv = true;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    pick(d, "exportFormat", int(RowFormat::Csv));
                    noteForCsv = d->findChild<QLabel *>("exportDumpNote")->isVisibleTo(d);
                    optionsOnForCsv = d->findChild<QComboBox *>("exportNewline")->isEnabled();
                    d->findChild<QListWidget *>("exportColumns")->item(0)->setCheckState(Qt::Unchecked);
                    d->findChild<QLineEdit *>("exportPath")->setText(csv);
                    d->findChild<QCheckBox *>("exportHeader")->setChecked(false);
                },
                &problems);
            tableMenu("items", "エクスポート…");
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(csv), 15000);
        }
        QVERIFY(optionsOnForCsv);
        QCOMPARE(fileBytes(csv), QByteArray("a\nb\nc\n"));

        const QString dump = m_dir.filePath("export-sidebar.sql");
        QString dumpNote;
        bool optionsOnForDump = true, headerOnForDump = true, noteForDump = false;
        {
            const auto drive = driveExport(
                [&](QDialog *d) {
                    pick(d, "exportFormat", int(RowFormat::Insert));
                    optionsOnForDump = d->findChild<QComboBox *>("exportNewline")->isEnabled();
                    headerOnForDump = d->findChild<QCheckBox *>("exportHeader")->isEnabled();
                    noteForDump = d->findChild<QLabel *>("exportDumpNote")->isVisibleTo(d);
                    dumpNote = d->findChild<QLabel *>("exportDumpNote")->text();
                    d->findChild<QLineEdit *>("exportPath")->setText(dump);
                },
                &problems);
            tableMenu("items", "エクスポート…");
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dump), 15000);
        }
        QVERIFY(!optionsOnForDump);
        QVERIFY(!headerOnForDump);
        QVERIFY(!noteForCsv);
        QVERIFY(noteForDump);
        QVERIFY2(dumpNote.contains("DROP TABLE IF EXISTS"), qPrintable(dumpNote));
        QVERIFY(fileBytes(dump).contains("CREATE TABLE `items`"));
        QVERIFY(fileBytes(dump).contains("INSERT INTO `items`"));
        QCOMPARE(problems, QStringList());
    }

    void workspacePageSizeSettingSetsTheRowsATableTabLoads()
    {
        clearPreferences();
        execOk("CREATE TABLE mage_shell.paged (id INT PRIMARY KEY);");
        const auto cleanup = qScopeGuard([&] {
            closeAllTabs();
            execOk("DROP TABLE mage_shell.paged;");
            clearPreferences();
        });
        execOk("INSERT INTO mage_shell.paged WITH RECURSIVE s(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM s WHERE n < 1000) "
               "SELECT n FROM s;");
        ConnectionStore store(m_dir.filePath("page-size-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *combo = child<QComboBox>(&dialog, "pageSizeCombo");
        QStringList sizes;
        for (int i = 0; i < combo->count(); ++i)
            sizes << combo->itemData(i).toString();
        QCOMPARE(sizes, QStringList({"100", "300", "500", "1000"}));
        QCOMPARE(combo->currentData().toInt(), 300);

        const auto loaded = [&](int expectedRows) {
            closeAllTabs();
            emit m_ctx->openTableRequested("paged");
            auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
            QTRY_COMPARE_WITH_TIMEOUT(child<QTableView>(tab, "dataTable")->model()->rowCount(), expectedRows, 15000);
        };
        loaded(300);
        combo->setCurrentIndex(combo->findData(100));
        QCOMPARE(AppSettings::pageSize(), 100);
        QCOMPARE(QSettings().value("pageSize").toInt(), 100);
        loaded(100);
        combo->setCurrentIndex(combo->findData(1000));
        loaded(1000);
        combo->setCurrentIndex(combo->findData(500));
        loaded(500);
        auto *tab = qobject_cast<TableTab *>(m_tabs->currentWidget());
        auto *grid = child<QTableView>(tab, "dataTable");
        QCOMPARE(grid->model()->index(0, 0).data().toString(), QString("1"));
        auto *next = child<QToolButton>(tab, "nextPageButton");
        QTRY_VERIFY_WITH_TIMEOUT(next->isEnabled(), 15000);  // enabled once the row count has arrived
        next->click();
        QTRY_COMPARE_WITH_TIMEOUT(grid->model()->index(0, 0).data().toString(), QString("501"), 15000);
        QCOMPARE(grid->model()->rowCount(), 500);
    }

    void workspaceDeleteConfirmationCanBeTurnedOff()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        ConnectionStore store(m_dir.filePath("confirm-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *check = child<QCheckBox>(&dialog, "confirmDeleteCheck");
        QVERIFY(check->isChecked());

        TableTab *items = openItems();
        QVERIFY(items);
        auto *grid = child<QTableView>(items, "dataTable");
        QAction *remove = nullptr;
        for (QAction *a : grid->actions())
            if (a->text() == "行を削除…")
                remove = a;
        QVERIFY(remove);

        QStringList texts;
        grid->selectRow(0);
        {
            const auto answer = clickBoxes(QMessageBox::Cancel, &texts);
            remove->trigger();
        }
        QCOMPARE(texts.size(), 1);
        QVERIFY2(texts.first().contains("削除しますか"), qPrintable(texts.first()));
        QVERIFY(!items->hasPendingChanges());

        check->setChecked(false);
        QVERIFY(!AppSettings::confirmRowDelete());
        texts.clear();
        {
            const auto answer = clickBoxes(QMessageBox::Cancel, &texts);
            remove->trigger();
            QTest::qWait(50);
        }
        QCOMPARE(texts, QStringList());
        QVERIFY(items->hasPendingChanges());
        items->discardChanges();
    }

    void workspaceSafeModeGuardsTheQueryTab()
    {
        clearPreferences();
        execOk("CREATE TABLE mage_shell.safe_scratch (id INT);");
        execOk("INSERT INTO mage_shell.safe_scratch VALUES (1), (2);");
        const auto cleanup = qScopeGuard([&] {
            closeAllTabs();
            execOk("DROP TABLE mage_shell.safe_scratch;");
            clearPreferences();
        });
        ConnectionStore store(m_dir.filePath("safe-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *level = child<QComboBox>(&dialog, "safeModeCombo");
        QStringList items;
        for (int i = 0; i < level->count(); ++i)
            items << level->itemText(i);
        QCOMPARE(items, QStringList({"無効", "破壊的な文を確認", "読み取り専用"}));
        QCOMPARE(AppSettings::safeMode(), AppSettings::SafeMode::Off);
        const auto count = [&] { return scalar("SELECT COUNT(*) FROM mage_shell.safe_scratch;"); };
        auto *query = openSql("");
        QVERIFY(query);
        const auto run = [&](const QString &sql) {
            query->editor()->setPlainText(sql);
            runAndWait(query);
        };

        // Off: nothing is asked.
        QStringList texts;
        {
            const auto answer = clickBoxes(QMessageBox::No, &texts);
            run("UPDATE mage_shell.safe_scratch SET id = id + 10;");
            QTest::qWait(30);
        }
        QCOMPARE(texts, QStringList());
        QCOMPARE(scalar("SELECT MIN(id) FROM mage_shell.safe_scratch;"), QString("11"));
        run("UPDATE mage_shell.safe_scratch SET id = id - 10;");

        // Confirm: a DELETE without WHERE is asked about by kind; No sends nothing, Yes sends it.
        level->setCurrentIndex(level->findData(int(AppSettings::SafeMode::Confirm)));
        QCOMPARE(AppSettings::safeMode(), AppSettings::SafeMode::Confirm);
        QCOMPARE(QSettings().value("safeMode").toInt(), int(AppSettings::SafeMode::Confirm));
        {
            const auto answer = clickBoxes(QMessageBox::No, &texts);
            run("DELETE FROM mage_shell.safe_scratch;");
        }
        QCOMPARE(texts.size(), 1);
        QVERIFY2(texts.first().contains("DELETE"), qPrintable(texts.first()));
        QCOMPARE(count(), QString("2"));
        QVERIFY(!query->isRunning());
        texts.clear();
        {
            const auto answer = clickBoxes(QMessageBox::No, &texts);
            run("SELECT 1; DELETE FROM mage_shell.safe_scratch WHERE id = 1; UPDATE mage_shell.safe_scratch SET id = 3 WHERE id = 1;");
            QTest::qWait(30);
        }
        QCOMPARE(texts, QStringList());
        QCOMPARE(count(), QString("1"));
        run("INSERT INTO mage_shell.safe_scratch VALUES (1);");
        {
            const auto answer = clickBoxes(QMessageBox::Yes, &texts);
            run("DELETE FROM mage_shell.safe_scratch;");
        }
        QCOMPARE(texts.size(), 1);
        QCOMPARE(count(), QString("0"));

        // Read only: a message and nothing sent; reads go through.
        run("INSERT INTO mage_shell.safe_scratch VALUES (1), (2);");
        level->setCurrentIndex(level->findData(int(AppSettings::SafeMode::ReadOnly)));
        texts.clear();
        {
            const auto answer = clickBoxes(QMessageBox::Ok, &texts);
            run("DELETE FROM mage_shell.safe_scratch WHERE id = 1;");
        }
        QCOMPARE(texts.size(), 1);
        QVERIFY2(texts.first().contains("読み取り専用"), qPrintable(texts.first()));
        QCOMPARE(count(), QString("2"));
        texts.clear();
        {
            const auto answer = clickBoxes(QMessageBox::Ok, &texts);
            run("SELECT 1; SHOW TABLES; SELECT * FROM mage_shell.safe_scratch;");
            QTest::qWait(30);
        }
        QCOMPARE(texts, QStringList());
        QCOMPARE(query->resultTable()->model()->rowCount(), 2);
    }

    void footerMageLivesHerDayAndFollowsTheSetting()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        for (const char *sheet : {"idle", "walk_left", "walk_right", "cast_fireball_left", "cast_fireball_right",
                                  "miscast_smoke_left", "miscast_smoke_right", "trip_fall_left", "trip_fall_right",
                                  "sleep", "eat_onigiri", "read_book", "jump", "teleport_out", "teleport_in"})
            QCOMPARE(QPixmap(QString(":/sprites/%1.png").arg(sheet)).size(), QSize(384, 96));
        for (const char *sheet : {"drop_staff", "summon_slime", "transform_frog", "mimic_chest", "sweep", "roast_sweet_potato"})
            QCOMPARE(QPixmap(QString(":/sprites/%1.png").arg(sheet)).size(), QSize(768, 96));
        for (const char *sheet : {"doze_fall", "sql_running", "sql_error", "sql_success", "drink_tea"})
            QCOMPARE(QPixmap(QString(":/sprites/%1.png").arg(sheet)).size(), QSize(672, 96));
        for (const char *ball : {"fireball_left", "fireball_right"})
            QCOMPARE(QPixmap(QString(":/sprites/%1.png").arg(ball)).size(), QSize(384, 96));

        ConnectionStore store(m_dir.filePath("footer-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *check = child<QCheckBox>(&dialog, "footerMageCheck");
        QVERIFY(check->isChecked());
        QVERIFY(AppSettings::footerMage());

        MageWalker walker(nullptr, 7);
        walker.setClock([] { return QTime(10, 0); });
        walker.resize(400, MageWalker::kFooterHeight);
        QVERIFY(!walker.isHidden());
        check->setChecked(false);
        QVERIFY(!AppSettings::footerMage());
        QVERIFY(walker.isHidden());
        check->setChecked(true);
        QVERIFY(!walker.isHidden());

        QSet<int> seen;
        bool fireball = false;
        for (int i = 0; i < 3 * 60 * 60 * 30; ++i) {
            walker.advance(33);
            seen.insert(int(walker.act()));
            fireball = fireball || walker.fireballCount() > 0;
            QVERIFY2(walker.x() >= 0 && walker.x() <= 400 - MageWalker::kFrameSize, qPrintable(QString::number(walker.x())));
        }
        QCOMPARE(seen.size(), 17);
        for (auto act : {MageWalker::Act::Sleep, MageWalker::Act::Eat, MageWalker::Act::SqlSuccess, MageWalker::Act::SqlError,
                         MageWalker::Act::SqlBooks, MageWalker::Act::DrinkTea})
            QVERIFY(!seen.contains(int(act)));
        QVERIFY(fireball);
        QVERIFY(!walker.grab().isNull());
    }

    void footerMagePlaysEachActionThroughItsFrames()
    {
        using Act = MageWalker::Act;
        const auto play = [](quint32 seed, QTime when, Act wanted, int maxMs) {
            auto *walker = new MageWalker(nullptr, seed);
            walker->setClock([when] { return when; });
            walker->resize(400, MageWalker::kFooterHeight);
            for (int ms = 0; ms < maxMs && walker->act() != wanted; ms += 33)
                walker->advance(33);
            return std::unique_ptr<MageWalker>(walker);
        };

        // She lies down once and then stays down: the standing frames come only before the sleeping ones.
        auto sleeper = play(1, QTime(23, 0), Act::Sleep, 60000);
        QCOMPARE(sleeper->act(), Act::Sleep);
        bool lyingDown = false;
        for (int i = 0; i < 3000; ++i) {
            sleeper->advance(33);
            const int frame = sleeper->frame();
            if (frame >= 2)
                lyingDown = true;
            QVERIFY2(!lyingDown || frame >= 2, "she got up again");
        }
        QVERIFY(lyingDown);

        // The heart is the last thing of a meal, not part of every bite.
        auto eater = play(2, QTime(12, 30), Act::Eat, 60000);
        QCOMPARE(eater->act(), Act::Eat);
        int bites = 0, hearts = 0, lastFrame = -1;
        while (eater->act() == Act::Eat) {
            eater->advance(33);
            if (eater->act() != Act::Eat)
                break;
            lastFrame = eater->frame();
            (lastFrame == 3 ? hearts : bites)++;
        }
        QVERIFY(bites > hearts * 2);
        QCOMPARE(lastFrame, 3);

        // The fireball leaves from her staff when the cast ends, not before.
        auto caster = play(3, QTime(10, 0), Act::Cast, 600000);
        QCOMPARE(caster->act(), Act::Cast);
        const int before = caster->fireballCount();
        while (caster->act() == Act::Cast) {
            QCOMPARE(caster->fireballCount(), before);
            caster->advance(33);
        }
        QCOMPARE(caster->fireballCount(), before + 1);
    }

    void footerMageFallsForward()
    {
        using Act = MageWalker::Act;
        const auto start = [](Act wanted) {
            auto *walker = new MageWalker(nullptr, 5);
            walker->setClock([] { return QTime(10, 0); });
            walker->resize(600, MageWalker::kFooterHeight);
            for (int i = 0; i < 100000 && walker->act() != wanted; ++i)
                walker->advance(33);
            return std::unique_ptr<MageWalker>(walker);
        };

        // She stumbles a few pixels on, lies flat long enough to see, and sits up dazed at the end.
        auto tripper = start(Act::Trip);
        QCOMPARE(tripper->act(), Act::Trip);
        const int from = tripper->x();
        int flatMs = 0, lastFrame = -1;
        while (tripper->act() == Act::Trip) {
            if (tripper->frame() == 2)
                flatMs += 33;
            lastFrame = tripper->frame();
            tripper->advance(33);
        }
        QVERIFY2(qAbs(tripper->x() - from) >= 8 && qAbs(tripper->x() - from) <= 20, qPrintable(QString::number(tripper->x() - from)));
        QVERIFY2(flatMs >= 600, qPrintable(QString::number(flatMs)));
        QCOMPARE(lastFrame, 3);

        // A fall that ends flat on the ground is followed by sitting up, not by standing at once.
        for (Act fall : {Act::DozeFall, Act::SqlBooks}) {
            auto w = start(fall == Act::SqlBooks ? Act::DrinkTea : fall);
            if (fall == Act::SqlBooks) {
                w->sqlStarted();
                w->advance(MageWalker::kSqlWaitMs + 100);
                for (int i = 0; i < 20000 && w->act() != Act::SqlBooks; ++i)
                    w->advance(33);
            }
            QCOMPARE(w->act(), fall);
            while (w->act() == fall)
                w->advance(33);
            QCOMPARE(w->act(), Act::Recover);
            QCOMPARE(w->frame(), 3);
        }
    }

    void footerMageReactsToTheDatabase()
    {
        using Act = MageWalker::Act;
        const auto fresh = [](quint32 seed) {
            auto *walker = new MageWalker(nullptr, seed);
            walker->setClock([] { return QTime(10, 0); });
            walker->resize(400, MageWalker::kFooterHeight);
            walker->advance(5000);
            return walker;
        };

        std::unique_ptr<MageWalker> w(fresh(1));
        w->celebrateConnection();
        QCOMPARE(w->act(), Act::SqlSuccess);

        // A quick statement only gets the fireworks.
        w.reset(fresh(2));
        w->sqlStarted();
        for (int i = 0; i < 40; ++i) {
            w->advance(33);
            QVERIFY(w->act() != Act::SqlBooks && w->act() != Act::DrinkTea);
        }
        w->sqlFinished(true);
        QCOMPARE(w->act(), Act::SqlSuccess);
        for (int i = 0; i < 400; ++i) {
            w->advance(33);
            QVERIFY(w->act() != Act::SqlBooks && w->act() != Act::DrinkTea);
        }

        // A slow one has her carrying books and drinking tea until it ends.
        w.reset(fresh(3));
        w->sqlStarted();
        w->advance(MageWalker::kSqlWaitMs + 100);
        QSet<int> waits;
        for (int i = 0; i < 60 * 30; ++i) {
            w->advance(33);
            QVERIFY(w->act() == Act::SqlBooks || w->act() == Act::DrinkTea || w->act() == Act::Recover);
            waits.insert(int(w->act()));
        }
        QVERIFY(waits.contains(int(Act::SqlBooks)) && waits.contains(int(Act::DrinkTea)));
        w->sqlFinished(false);
        QCOMPARE(w->act(), Act::SqlError);
        for (int i = 0; i < 400; ++i) {
            w->advance(33);
            QVERIFY(w->act() != Act::SqlBooks && w->act() != Act::DrinkTea);
        }
    }

    void footerMageSleepsAtNightAndEatsAtMealtimes()
    {
        using Slot = MageWalker::Slot;
        const auto slot = [](int h, int m) { return MageWalker::slotAt(QTime(h, m)); };
        QCOMPARE(slot(22, 0), Slot::Sleep);
        QCOMPARE(slot(23, 59), Slot::Sleep);
        QCOMPARE(slot(0, 0), Slot::Sleep);
        QCOMPARE(slot(6, 59), Slot::Sleep);
        QCOMPARE(slot(7, 0), Slot::Meal);
        QCOMPARE(slot(7, 59), Slot::Meal);
        QCOMPARE(slot(8, 0), Slot::Free);
        QCOMPARE(slot(11, 59), Slot::Free);
        QCOMPARE(slot(12, 0), Slot::Meal);
        QCOMPARE(slot(13, 0), Slot::Free);
        QCOMPARE(slot(19, 30), Slot::Meal);
        QCOMPARE(slot(20, 0), Slot::Free);
        QCOMPARE(slot(21, 59), Slot::Free);

        QTime now(21, 0);
        MageWalker walker(nullptr, 3);
        walker.setClock([&now] { return now; });
        walker.resize(400, MageWalker::kFooterHeight);
        walker.advance(30000);
        QVERIFY(walker.act() != MageWalker::Act::Sleep);

        now = QTime(22, 0);
        walker.advance(30000);
        QCOMPARE(walker.act(), MageWalker::Act::Sleep);
        for (int i = 0; i < 600; ++i) {
            walker.advance(1000);
            QCOMPARE(walker.act(), MageWalker::Act::Sleep);
        }

        now = QTime(7, 0);
        walker.advance(33);
        QCOMPARE(walker.act(), MageWalker::Act::Eat);
        int eating = 0, other = 0;
        for (int i = 0; i < 60 * 30; ++i) {
            walker.advance(33);
            QVERIFY(walker.act() != MageWalker::Act::Sleep);
            (walker.act() == MageWalker::Act::Eat ? eating : other)++;
        }
        QVERIFY2(eating > 300 && other > 300, qPrintable(QStringLiteral("%1 eating, %2 other").arg(eating).arg(other)));

        now = QTime(8, 0);
        walker.advance(30000);
        QVERIFY(walker.act() != MageWalker::Act::Eat);

        now = QTime(12, 30);
        bool ate = false;
        for (int i = 0; i < 60 * 30 && !ate; ++i) {
            walker.advance(33);
            ate = walker.act() == MageWalker::Act::Eat;
        }
        QVERIFY(ate);
    }

    void workspaceCompletionCanBeTurnedOff()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        ConnectionStore store(m_dir.filePath("completion-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *check = child<QCheckBox>(&dialog, "completionCheck");
        QVERIFY(check->isChecked());
        auto *query = openSql("");
        QVERIFY(query);
        CodeEditor *editor = query->editor();
        const auto popupShown = [&] {
            auto *popup = m_window->findChild<QWidget *>("completionPopup");
            return popup && popup->isVisible();
        };

        QTest::keyClicks(editor, "SELECT * FROM it");
        QTRY_VERIFY_WITH_TIMEOUT(popupShown(), 15000);
        QTest::keyClick(editor, Qt::Key_Escape);
        QVERIFY(!popupShown());

        check->setChecked(false);
        QVERIFY(!AppSettings::completionEnabled());
        QTest::keyClicks(editor, "e");
        QTest::keyClick(editor, Qt::Key_Space, Qt::ControlModifier);
        QTest::qWait(300);
        QVERIFY(!popupShown());
        QCOMPARE(editor->toPlainText(), QString("SELECT * FROM ite"));

        check->setChecked(true);
        QTest::keyClicks(editor, "m");
        QTRY_VERIFY_WITH_TIMEOUT(popupShown(), 15000);
    }

    void workspacePreferencesEditorPageFollowsTheToolbar()
    {
        clearPreferences();
        const auto cleanup = qScopeGuard(clearPreferences);
        ConnectionStore store(m_dir.filePath("editor-page-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *query = openSql("SELECT 1");
        QVERIFY(query);
        QMenu *menu = child<QToolButton>(query, "editorSettingsButton")->menu();
        auto *size = child<QDoubleSpinBox>(&dialog, "settingsFontSizeSpin");
        auto *wrap = child<QCheckBox>(&dialog, "settingsWrapCheck");
        auto *indent = child<QComboBox>(&dialog, "settingsIndentCombo");
        auto *rows = child<QSpinBox>(&dialog, "rowLimitSpin");
        QCOMPARE(size->value(), 12.5);
        QVERIFY(!wrap->isChecked());
        QCOMPARE(indent->currentData().toInt(), 4);

        size->setValue(20);
        QCOMPARE(query->editor()->font().pixelSize(), 20);
        QCOMPARE(menu->findChild<QDoubleSpinBox *>("editorFontSizeSpin")->value(), 20.0);
        wrap->setChecked(true);
        QCOMPARE(query->editor()->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QVERIFY(actionAt(menu, "行の折り返し")->isChecked());
        indent->setCurrentIndex(indent->findData(0));
        QCOMPARE(AppSettings::formatIndent(), 0);

        // The other direction: the toolbar writes, the page shows.
        menu->findChild<QDoubleSpinBox *>("editorFontSizeSpin")->setValue(16);
        QCOMPARE(size->value(), 16.0);
        actionAt(menu, "行の折り返し")->trigger();
        QVERIFY(!wrap->isChecked());
        child<QComboBox>(query, "rowLimitCombo")->setCurrentIndex(child<QComboBox>(query, "rowLimitCombo")->findText("100"));
        QCOMPARE(rows->value(), 100);
        AppSettings::setFormatIndent(8);
        QCOMPARE(indent->currentData().toInt(), 8);
    }

    void workspaceCloseKeyClosesTheTabAndThenTheWindow()
    {
        const QKeySequence close(QKeySequence::Close);
        QCOMPARE(action(Command::CloseWindow)->shortcut(), close);
        QVERIFY(!action(Command::CloseTab)->isEnabled());
        QCOMPARE(action(Command::CloseTab)->shortcut(), QKeySequence());

        action(Command::NewQueryTab)->trigger();
        QCOMPARE(m_tabs->count(), 1);
        QCOMPARE(action(Command::CloseTab)->shortcut(), close);
        QCOMPARE(action(Command::CloseWindow)->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W));
        QTest::keyClick(m_window, Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(m_tabs->count(), 0);
        QVERIFY(m_window->isVisible());
    }

    void connectionListDisablesWorkspaceCommands()
    {
        ConnectionStore store(m_dir.filePath("list.json"));
        ConnectionListWindow list(&store);
        activate(&list);
        AppMenu &menus = AppMenu::instance();
        QMenuBar *bar = menus.menuBar(&list);
        QVERIFY(bar && bar->window() == &list);
        for (Command c : {Command::NewQueryTab, Command::OpenDatabase, Command::OpenSqlFile, Command::SaveSqlAs,
                          Command::ImportSqlFile, Command::ExportDatabase, Command::ProcessList, Command::SearchDatabase,
                          Command::QuickOpen, Command::Commit, Command::CloseTab,
                          Command::ToggleLeftPane, Command::ToggleRightPane, Command::ToggleConsole})
            QVERIFY(!menus.action(&list, c)->isEnabled());
        QVERIFY(menus.action(&list, Command::CloseWindow)->isEnabled());
        QVERIFY(menus.action(&list, Command::Licenses)->isEnabled());

        // The filter field is a text field like any other.
        auto *filter = child<QLineEdit>(&list, "filterEdit");
        filter->setFocus();
        QTest::keyClicks(filter, "prod");
        QVERIFY(menus.action(&list, Command::Undo)->isEnabled());
        menus.action(&list, Command::SelectAll)->trigger();
        QCOMPARE(filter->selectedText(), QString("prod"));
        shot(&list, "shell-list-menubar-dark");

        QSignalSpy settings(&list, &ConnectionListWindow::settingsRequested);
        child<QToolButton>(&list, "settingsButton")->click();
        QCOMPARE(settings.count(), 1);

        QTest::keyClick(&list, Qt::Key_W, Qt::ControlModifier);
        QVERIFY(!list.isVisible());
    }

    void editCommandsWalkUpFromTheFocusWidget()
    {
        UndoHost host;
        auto *layout = new QVBoxLayout(&host);
        auto *grid = new QTableView(&host);
        auto *cell = new QLineEdit(&host);
        layout->addWidget(grid);
        layout->addWidget(cell);
        activate(&host);
        using EditCommands::Op;

        // The grid has no undo of its own: its parent's slot answers.
        grid->setFocus();
        QVERIFY(EditCommands::canRun(grid, Op::Undo));
        EditCommands::run(grid, Op::Undo);
        QCOMPARE(host.undone, 1);
        host.available = false;
        QVERIFY(!EditCommands::canRun(grid, Op::Undo));
        EditCommands::run(grid, Op::Undo);
        QCOMPARE(host.undone, 1);
        QVERIFY(!EditCommands::canRun(grid, Op::Redo));

        // A text field keeps its own undo even though the parent offers one.
        host.available = true;
        cell->setFocus();
        QVERIFY(!EditCommands::canRun(cell, Op::Undo));
        QTest::keyClicks(cell, "abc");
        QVERIFY(EditCommands::canRun(cell, Op::Undo));
        EditCommands::run(cell, Op::Undo);
        QCOMPARE(cell->text(), QString());
        QCOMPARE(host.undone, 1);
    }

    void aboutShowsVersions()
    {
        for (Theme::Mode mode : {Theme::Mode::Light, Theme::Mode::Dark}) {
            Theme::instance().apply(mode);
            AboutDialog about;
            about.show();
            QCOMPARE(about.windowTitle(), QString("MAGE について"));
            QCOMPARE(child<QLabel>(&about, "aboutName")->text(), QString("MAGE"));
            QCOMPARE(child<QLabel>(&about, "aboutVersion")->text(), QString("バージョン 9.8.7"));
            QCOMPARE(child<QLabel>(&about, "aboutQtVersion")->text(), QString("Qt %1").arg(qVersion()));
            const QString client = child<QLabel>(&about, "aboutClientVersion")->text();
            QVERIFY2(QRegularExpression("^(MariaDB Connector/C|libmysqlclient) \\d+\\.\\d+\\.\\d+").match(client).hasMatch(),
                     qPrintable(client));
            shot(&about, mode == Theme::Mode::Dark ? "shell-about-dark" : "shell-about-light");
        }
    }

    void helpGuidesEveryFeatureInNativeKeyNames()
    {
        const QStringList titles = HelpDialog::topicTitles();
        QVERIFY(titles.contains("SQL エディタ"));
        QVERIFY(titles.contains("ショートカット一覧"));
        for (int i = 0; i < titles.size(); ++i)
            QVERIFY2(HelpDialog::topicHtml(i).contains("<h2>"), qPrintable(titles.at(i)));
        QVERIFY(HelpDialog::topicHtml(titles.size()).isEmpty());

        const QString shortcuts = HelpDialog::topicHtml(int(titles.indexOf("ショートカット一覧")));
        for (const QKeySequence &key : {QKeySequence(Qt::CTRL | Qt::Key_K), QKeySequence(Qt::CTRL | Qt::Key_Return),
                                        QKeySequence(QKeySequence::Save), QKeySequence(Qt::Key_F2)})
            QVERIFY2(shortcuts.contains(key.toString(QKeySequence::NativeText)), qPrintable(key.toString()));
    }

    void helpDialogListsTopicsAndSearches()
    {
        for (Theme::Mode mode : {Theme::Mode::Light, Theme::Mode::Dark}) {
            Theme::instance().apply(mode);
            HelpDialog help;
            help.show();
            QCOMPARE(help.windowTitle(), QString("使い方"));
            auto *topics = child<QListWidget>(&help, "helpTopics");
            auto *text = child<QTextBrowser>(&help, "helpText");
            auto *search = child<QLineEdit>(&help, "helpSearch");
            QCOMPARE(topics->count(), HelpDialog::topicTitles().size());
            QVERIFY(topics->currentItem());
            QVERIFY(text->toPlainText().contains("基本の流れ"));

            topics->setCurrentRow(int(HelpDialog::topicTitles().indexOf("SQL エディタ")));
            QVERIFY(text->toPlainText().contains("カーソル位置の文を実行する"));
            shot(&help, mode == Theme::Mode::Dark ? "shell-help-dark" : "shell-help-light");

            QTest::keyClicks(search, "Narumi");
            int visible = 0;
            for (int row = 0; row < topics->count(); ++row)
                visible += !topics->item(row)->isHidden();
            QVERIFY(visible >= 1 && visible < topics->count());
            QVERIFY(!topics->currentItem()->isHidden());
            search->setText("該当しない言葉ですよ");
            QVERIFY(text->toPlainText().contains("一致する項目はありません"));
            search->clear();
            QCOMPARE(topics->currentItem()->isHidden(), false);
        }
    }

    void licensesShowEveryShippedComponent()
    {
        QStringList names;
        for (const auto &c : LicensesDialog::components())
            names << c.name + " / " + c.license;
        QStringList expected{"MAGE / MIT", "Qt / LGPL-3.0-only", "MariaDB Connector/C / LGPL-2.1"};
#ifndef Q_OS_WIN
        expected << "FreeTDS / LGPL-2.0-or-later";
#endif
        expected << "QtKeychain / BSD-3-Clause" << "SQLite / blessing";
#ifndef Q_OS_WIN
        expected << "OpenSSL / Apache-2.0";
#endif
        expected << "zlib / Zlib";
        QCOMPARE(names, expected);

        const QHash<QString, QStringList> mustContain{
            {"MAGE", {"MIT License", "Permission is hereby granted"}},
            {"Qt", {"linked dynamically", "https://download.qt.io/official_releases/qt/",
                    "GNU LESSER GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007", "GNU GENERAL PUBLIC LICENSE"}},
            {"MariaDB Connector/C", {"GNU LESSER GENERAL PUBLIC LICENSE", "Version 2.1, February 1999"}},
            {"FreeTDS", {"GNU LIBRARY GENERAL PUBLIC LICENSE", "Version 2, June 1991"}},
            {"QtKeychain", {"Redistribution and use in source and binary forms"}},
            {"SQLite", {"The author disclaims copyright", "May you do good and not evil."}},
            {"OpenSSL", {"Apache License", "Version 2.0, January 2004"}},
            {"zlib", {"Jean-loup Gailly"}},
        };
        for (Theme::Mode mode : {Theme::Mode::Light, Theme::Mode::Dark}) {
            Theme::instance().apply(mode);
            LicensesDialog dialog;
            dialog.show();
            auto *list = child<QListWidget>(&dialog, "licenseList");
            auto *text = child<QPlainTextEdit>(&dialog, "licenseText");
            QCOMPARE(list->count(), int(expected.size()));
            for (int row = 0; row < list->count(); ++row) {
                list->setCurrentRow(row);
                for (const QString &needle : mustContain.value(list->item(row)->text()))
                    QVERIFY2(text->toPlainText().contains(needle), qPrintable(list->item(row)->text() + ": " + needle));
            }
            QVERIFY(text->isReadOnly());
            list->setCurrentRow(1);
            QVERIFY(text->verticalScrollBar()->maximum() > 0);
            shot(&dialog, mode == Theme::Mode::Dark ? "shell-licenses-dark" : "shell-licenses-light");
        }
    }

    void settingsApplyImmediately()
    {
        const QString path = m_dir.filePath("settings-connections.json");
        MemorySecretStore os;
        ConnectionStore store(path);
        store.setCredentialStore(&os, SecretLocation::File);
        ConnectionConfig c;
        c.name = "Prod";
        c.password = "db-pw";
        c.ssh.password = "ssh-pw";
        QVERIFY(store.upsert(c));
        const QString id = store.connections().first().id;
        const auto fileText = [&] {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
        };

        QString blocker = "コミットしていない変更があります。";
        int restarts = 0;
        SettingsDialog::Hooks hooks;
        hooks.startupLanguage = AppSettings::language();
        hooks.restartBlocker = [&] { return blocker; };
        hooks.restart = [&] { ++restarts; };
        SettingsDialog dialog(&store, hooks);
        activate(&dialog);

        // Language: saved at once, takes effect after a restart that must not lose work.
        auto *language = child<QComboBox>(&dialog, "languageCombo");
        auto *restart = child<QPushButton>(&dialog, "restartButton");
        QCOMPARE(language->itemText(0), QString("システムに合わせる"));
        QCOMPARE(language->count(), 7);
        QCOMPARE(language->currentIndex(), 0);
        QVERIFY(!restart->isVisible());
        language->setCurrentIndex(language->findText("English"));
        QCOMPARE(AppSettings::language(), QString("en"));
        QVERIFY(restart->isVisible());
        QCOMPARE(child<QLabel>(&dialog, "restartHint")->text(), QString("言語の変更は再起動後に反映されます。"));
        QString shown;
        answerNextMessageBox(this, &shown);
        restart->click();
        QCOMPARE(shown, blocker);
        QCOMPARE(restarts, 0);
        blocker.clear();
        restart->click();
        QCOMPARE(restarts, 1);

        // Theme: the same state as the toggle buttons and the menu.
        auto *theme = child<QComboBox>(&dialog, "themeCombo");
        Theme::instance().apply(Theme::Mode::Dark);
        QCOMPARE(theme->currentText(), QString("ダーク"));
        theme->setCurrentIndex(theme->findText("ライト"));
        QCOMPARE(Theme::instance().mode(), Theme::Mode::Light);
        Theme::instance().apply(Theme::Mode::Dark);
        QCOMPARE(theme->currentText(), QString("ダーク"));

        auto *rows = child<QSpinBox>(&dialog, "rowLimitSpin");
        QCOMPARE(rows->value(), 10000);
        QCOMPARE(rows->text(), QString("10,000 行"));
        QCOMPARE(rows->minimum(), 0);
        QCOMPARE(rows->maximum(), 1000000);
        rows->setValue(250000);
        QCOMPARE(AppSettings::resultRowLimit(), 250000);
        QCOMPARE(rows->text(), QString("250,000 行"));

        // Password storage: unavailable store → nothing moves, the choice snaps back, the user is told why.
        auto *secrets = child<QComboBox>(&dialog, "secretsCombo");
        QCOMPARE(secrets->currentIndex(), 0);
        os.unavailable = "Secret Service に接続できません";
        shown.clear();
        answerNextMessageBox(this, &shown);
        secrets->setCurrentIndex(1);
        QVERIFY2(shown.contains("保存先は変更していません") && shown.contains("Secret Service に接続できません"),
                 qPrintable(shown));
        QCOMPARE(secrets->currentIndex(), 0);
        QVERIFY(!AppSettings::useKeychain());
        QVERIFY(fileText().contains("db-pw"));
        QCOMPARE(os.size(), 0);

        os.unavailable.clear();
        secrets->setCurrentIndex(1);
        QVERIFY(AppSettings::useKeychain());
        QCOMPARE(os.value(id).db, QString("db-pw"));
        QCOMPARE(os.value(id).ssh, QString("ssh-pw"));
        QVERIFY(!fileText().contains("db-pw") && !fileText().contains("ssh-pw"));
        shot(&dialog, "shell-settings-dark");
        Theme::instance().apply(Theme::Mode::Light);
        shot(&dialog, "shell-settings-light");
        Theme::instance().apply(Theme::Mode::Dark);

        secrets->setCurrentIndex(0);
        QVERIFY(!AppSettings::useKeychain());
        QCOMPARE(os.size(), 0);
        QVERIFY(fileText().contains("db-pw") && fileText().contains("ssh-pw"));

        AppSettings::setLanguage(QString());
    }

    void settingsHasOnePagePerTopic()
    {
        ConnectionStore store(m_dir.filePath("pages-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *tabs = child<QTabWidget>(&dialog, "settingsTabs");
        QStringList titles;
        for (int i = 0; i < tabs->count(); ++i)
            titles << tabs->tabText(i);
        QCOMPARE(titles, QStringList({"一般", "テーブル", "エディタ", "セーフモード", "キーマップ", "保存場所"}));
        QCOMPARE(tabs->currentIndex(), 0);
    }

    void settingsPagesStayTopAlignedWhenTall()
    {
        ConnectionStore store(m_dir.filePath("tall-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *tabs = child<QTabWidget>(&dialog, "settingsTabs");
        dialog.show();
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tabText(i) == "キーマップ")
                continue;
            tabs->setCurrentIndex(i);
            QApplication::processEvents();
            QWidget *page = tabs->currentWidget();
            int top = page->height(), bottom = 0;
            for (QWidget *w : page->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
                if (!w->isVisibleTo(page))
                    continue;
                top = qMin(top, w->y());
                bottom = qMax(bottom, w->y() + w->height());
            }
            const QMargins m = page->layout()->contentsMargins();
            const int content = page->layout()->sizeHint().height() - m.top() - m.bottom();
            QVERIFY2(bottom - top <= content, qPrintable(QString("%1: widgets span %2px, content needs %3px")
                                                            .arg(tabs->tabText(i)).arg(bottom - top).arg(content)));
        }
    }

    void settingsKeymapListsTheMenuCommands()
    {
        ConnectionStore store(m_dir.filePath("keymap-connections.json"));
        SettingsDialog dialog(&store, {});
        auto *table = child<QTableWidget>(&dialog, "keymapTable");
        QHash<QString, QString> keys;
        for (int r = 0; r < table->rowCount(); ++r)
            keys.insert(table->item(r, 0)->text(), table->item(r, 1)->text());
        QCOMPARE(keys.value("クイックオープン…"), QKeySequence(Qt::CTRL | Qt::Key_P).toString(QKeySequence::NativeText));
        QCOMPARE(keys.value("データベースを開く…"), QKeySequence(Qt::CTRL | Qt::Key_K).toString(QKeySequence::NativeText));
        QCOMPARE(keys.value("設定…"), QKeySequence(QKeySequence::Preferences).toString(QKeySequence::NativeText));
        QVERIFY(keys.contains("ウィンドウを閉じる"));
        QCOMPARE(keys.value("履歴を消去"), QString());
        QVERIFY(keys.contains("テーマ › ダーク"));
        QCOMPARE(table->rowCount(), int(keys.size()));
        QCOMPARE(table->horizontalHeaderItem(1)->text(), QString("ショートカット"));
    }

    void settingsStoragePageShowsWhereTheFilesAre()
    {
        const QString connections = m_dir.filePath("storage-connections.json");
        ConnectionStore store(connections);
        SettingsDialog dialog(&store, {});
        QCOMPARE(child<QLabel>(&dialog, "connectionsPathLabel")->text(), connections);
        const QString settingsPath = QSettings().fileName();
        QVERIFY(!settingsPath.isEmpty());
        QCOMPARE(child<QLabel>(&dialog, "settingsPathLabel")->text(), settingsPath);
        QVERIFY2(child<QLabel>(&dialog, "queriesPathLabel")->text().endsWith("/queries"),
                 qPrintable(child<QLabel>(&dialog, "queriesPathLabel")->text()));
        for (const char *name : {"openConnectionsButton", "openQueriesButton", "openSettingsButton"})
            QVERIFY(child<QPushButton>(&dialog, name)->isEnabled());
    }

    void launcherCarriesOutApplicationCommands()
    {
        Launcher launcher;
        launcher.show();
        ConnectionListWindow *list = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *found = qobject_cast<ConnectionListWindow *>(w))
                list = found;
        QVERIFY(list && list->isVisible());
        AppMenu &menus = AppMenu::instance();
        QVERIFY(menus.action(list, Command::Preferences)->isEnabled());
        QVERIFY(menus.action(list, Command::NewConnection)->isEnabled());

        const auto settingsDialog = [] {
            for (QWidget *w : QApplication::topLevelWidgets())
                if (auto *found = qobject_cast<SettingsDialog *>(w))
                    return found;
            return static_cast<SettingsDialog *>(nullptr);
        };
        QVERIFY(!settingsDialog());
        menus.action(list, Command::Preferences)->trigger();
        QVERIFY(settingsDialog() && settingsDialog()->isVisible());
        child<QToolButton>(list, "settingsButton")->click();
        int dialogs = 0;
        for (QWidget *w : QApplication::topLevelWidgets())
            dialogs += qobject_cast<SettingsDialog *>(w) ? 1 : 0;
        QCOMPARE(dialogs, 1);
        delete settingsDialog();

        list->hide();
        menus.action(list, Command::ShowConnectionList)->trigger();
        QVERIFY(list->isVisible());
    }

    // Last: the attribute decides the layout of every window attached afterwards.
    void macLayoutSharesOneBar()
    {
#ifndef Q_OS_MACOS
        QSKIP("the application-wide bar is macOS only");
#else
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar, false);
        ConnectionStore store(m_dir.filePath("mac.json"));
        ConnectionListWindow first(&store);
        ConnectionListWindow second(&store);
        AppMenu &menus = AppMenu::instance();
        QMenuBar *bar = menus.menuBar(&first);
        QVERIFY(bar);
        QCOMPARE(bar->parentWidget(), nullptr);
        QCOMPARE(menus.menuBar(&second), bar);
        QCOMPARE(menus.action(&first, Command::Copy), menus.action(&second, Command::Copy));

        // The one bar follows the active window, and its keys work there.
        activate(&first);
        QVERIFY(!menus.action(&first, Command::Commit)->isEnabled());
        QVERIFY(menus.action(&first, Command::CloseWindow)->isEnabled());
        QTest::keyClick(&first, Qt::Key_W, Qt::ControlModifier);
        QVERIFY(!first.isVisible());
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar, true);
#endif
    }
};

QTEST_MAIN(TestShell)
#include "tst_shell.moc"
