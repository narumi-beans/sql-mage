#include "ui/AppMenu.h"

#include "core/AppSettings.h"
#include "ui/AboutDialog.h"
#include "ui/HelpDialog.h"
#include "ui/EditCommands.h"
#include "ui/Theme.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <optional>

namespace {

#ifdef Q_OS_MACOS
constexpr bool kMac = true;
#else
constexpr bool kMac = false;
#endif

bool useGlobalBar()
{
    return kMac && !QCoreApplication::testAttribute(Qt::AA_DontUseNativeMenuBar);
}

const char *const kMenuTitles[] = {
    QT_TRANSLATE_NOOP("AppMenu", "ファイル"), QT_TRANSLATE_NOOP("AppMenu", "編集"),
    QT_TRANSLATE_NOOP("AppMenu", "表示"),     QT_TRANSLATE_NOOP("AppMenu", "移動"),
    QT_TRANSLATE_NOOP("AppMenu", "ツール"),   QT_TRANSLATE_NOOP("AppMenu", "ウィンドウ"),
    QT_TRANSLATE_NOOP("AppMenu", "ヘルプ"),
};

std::optional<EditCommands::Op> editOp(Command command)
{
    switch (command) {
    case Command::Undo: return EditCommands::Op::Undo;
    case Command::Redo: return EditCommands::Op::Redo;
    case Command::Cut: return EditCommands::Op::Cut;
    case Command::Copy: return EditCommands::Op::Copy;
    case Command::Paste: return EditCommands::Op::Paste;
    case Command::SelectAll: return EditCommands::Op::SelectAll;
    default: return std::nullopt;
    }
}

const QList<QKeySequence> &keysOf(Command command)
{
    for (const MenuEntry &entry : AppMenu::table())
        if (entry.command == command)
            return entry.keys;
    static const QList<QKeySequence> none;
    return none;
}

void setKeys(QAction *action, const QList<QKeySequence> &keys)
{
    if (action->shortcuts() != keys)
        action->setShortcuts(keys);
}

template <typename Dialog>
void showSingle(QPointer<QWidget> &slot)
{
    if (!slot) {
        slot = new Dialog(QApplication::activeWindow());
        slot->setAttribute(Qt::WA_DeleteOnClose);
    }
    slot->show();
    slot->raise();
    slot->activateWindow();
}

}  // namespace

const std::vector<MenuEntry> &AppMenu::table()
{
    using K = QKeySequence;
    using E = MenuEntry;
    using O = CommandOwner;
    const auto standard = [](K::StandardKey key) { return K::keyBindings(key); };
    const auto custom = [](QKeyCombination key) { return QList<K>{K(key)}; };
    const QList<K> none;
    // The Control key (Qt::META) commits on macOS too, next to Cmd+S.
    QList<K> commitKeys = standard(K::Save);
    if (kMac)
        commitKeys << K(Qt::META | Qt::Key_S);
    const char *const theme = QT_TRANSLATE_NOOP("AppMenu", "テーマ");
    const char *const recent = QT_TRANSLATE_NOOP("AppMenu", "最近使ったファイル");

    static const std::vector<MenuEntry> entries = {
        {Command::NewConnection, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "新規接続…"),
         standard(K::New), QAction::NoRole, O::Launcher, E::None},
        {Command::NewQueryTab, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "新規クエリタブ"),
         standard(K::AddTab), QAction::NoRole, O::Workspace, E::None},
        {Command::OpenDatabase, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "データベースを開く…"),
         custom(Qt::CTRL | Qt::Key_K), QAction::NoRole, O::Workspace, E::None},
        {Command::OpenSqlFile, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "SQL ファイルを開く…"),
         standard(K::Open), QAction::NoRole, O::Workspace, E::SeparatorBefore},
        {Command::ClearRecentFiles, MenuId::File, recent, QT_TRANSLATE_NOOP("AppMenu", "履歴を消去"),
         none, QAction::NoRole, O::App, E::None},
        {Command::SaveSqlAs, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "SQL を別名で保存…"),
         standard(K::SaveAs), QAction::NoRole, O::Workspace, E::None},
        {Command::ImportSqlFile, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "SQL ファイルをインポート…"),
         none, QAction::NoRole, O::Workspace, E::SeparatorBefore},
        {Command::ExportDatabase, MenuId::File, nullptr,
         QT_TRANSLATE_NOOP("AppMenu", "データベース全体をエクスポート（SQL）…"),
         none, QAction::NoRole, O::Workspace, E::None},
        {Command::Commit, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "変更をコミット"),
         commitKeys, QAction::NoRole, O::Workspace, E::SeparatorBefore},
        // refreshBar() hands the Close key to ウィンドウを閉じる while there is no tab to close.
        {Command::CloseTab, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "タブを閉じる"),
         standard(K::Close), QAction::NoRole, O::Workspace, E::SeparatorBefore},
        {Command::CloseWindow, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "ウィンドウを閉じる"),
         custom(Qt::CTRL | Qt::SHIFT | Qt::Key_W), QAction::NoRole, O::Window, E::None},
        {Command::Preferences, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "設定…"),
         standard(K::Preferences), QAction::PreferencesRole, O::Launcher, E::SeparatorBefore},
        {Command::Quit, MenuId::File, nullptr, QT_TRANSLATE_NOOP("AppMenu", "終了"),
         standard(K::Quit), QAction::QuitRole, O::App, E::SeparatorBefore},

        {Command::Undo, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "元に戻す"),
         standard(K::Undo), QAction::NoRole, O::Focus, E::None},
        {Command::Redo, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "やり直す"),
         standard(K::Redo), QAction::NoRole, O::Focus, E::None},
        {Command::Cut, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "切り取り"),
         standard(K::Cut), QAction::NoRole, O::Focus, E::SeparatorBefore},
        {Command::Copy, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "コピー"),
         standard(K::Copy), QAction::NoRole, O::Focus, E::None},
        {Command::Paste, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "貼り付け"),
         standard(K::Paste), QAction::NoRole, O::Focus, E::None},
        {Command::SelectAll, MenuId::Edit, nullptr, QT_TRANSLATE_NOOP("AppMenu", "すべて選択"),
         standard(K::SelectAll), QAction::NoRole, O::Focus, E::SeparatorBefore},

        {Command::ThemeLight, MenuId::View, theme, QT_TRANSLATE_NOOP("AppMenu", "ライト"),
         none, QAction::NoRole, O::App, E::Checkable | E::Exclusive},
        {Command::ThemeDark, MenuId::View, theme, QT_TRANSLATE_NOOP("AppMenu", "ダーク"),
         none, QAction::NoRole, O::App, E::Checkable | E::Exclusive},
        {Command::ToggleLeftPane, MenuId::View, nullptr, QT_TRANSLATE_NOOP("AppMenu", "左ペイン"),
         none, QAction::NoRole, O::Workspace, E::Checkable | E::SeparatorBefore},
        {Command::ToggleRightPane, MenuId::View, nullptr, QT_TRANSLATE_NOOP("AppMenu", "右ペイン"),
         none, QAction::NoRole, O::Workspace, E::Checkable},
        {Command::ToggleConsole, MenuId::View, nullptr, QT_TRANSLATE_NOOP("AppMenu", "コンソール"),
         none, QAction::NoRole, O::Workspace, E::Checkable},

        {Command::QuickOpen, MenuId::Go, nullptr, QT_TRANSLATE_NOOP("AppMenu", "クイックオープン…"),
         custom(Qt::CTRL | Qt::Key_P), QAction::NoRole, O::Workspace, E::None},

        {Command::ProcessList, MenuId::Tools, nullptr, QT_TRANSLATE_NOOP("AppMenu", "プロセス一覧…"),
         none, QAction::NoRole, O::Workspace, E::None},
        {Command::SearchDatabase, MenuId::Tools, nullptr, QT_TRANSLATE_NOOP("AppMenu", "データベース内を検索…"),
         none, QAction::NoRole, O::Workspace, E::None},

        {Command::Minimize, MenuId::Window, nullptr, QT_TRANSLATE_NOOP("AppMenu", "最小化"),
         custom(Qt::CTRL | Qt::Key_M), QAction::NoRole, O::Window, E::MacOnly},
        {Command::Zoom, MenuId::Window, nullptr, QT_TRANSLATE_NOOP("AppMenu", "拡大／縮小"),
         none, QAction::NoRole, O::Window, E::MacOnly},
        {Command::ShowConnectionList, MenuId::Window, nullptr, QT_TRANSLATE_NOOP("AppMenu", "接続一覧"),
         none, QAction::NoRole, O::Launcher, E::SeparatorBefore},

        {Command::Help, MenuId::Help, nullptr, QT_TRANSLATE_NOOP("AppMenu", "使い方"),
         standard(K::HelpContents), QAction::NoRole, O::App, E::None},
        {Command::About, MenuId::Help, nullptr, QT_TRANSLATE_NOOP("AppMenu", "MAGE について"),
         none, QAction::AboutRole, O::App, E::None},
        {Command::AboutQt, MenuId::Help, nullptr, QT_TRANSLATE_NOOP("AppMenu", "Qt について"),
         none, QAction::AboutQtRole, O::App, E::None},
        {Command::Licenses, MenuId::Help, nullptr, QT_TRANSLATE_NOOP("AppMenu", "ライセンス"),
         none, QAction::NoRole, O::App, E::SeparatorBefore},
    };
    return entries;
}

AppMenu &AppMenu::instance()
{
    static QPointer<AppMenu> menu;
    if (!menu)
        menu = new AppMenu(qApp);
    return *menu;
}

AppMenu::AppMenu(QObject *parent) : QObject(parent)
{
    connect(qApp, &QApplication::focusChanged, this, &AppMenu::onFocusChanged);
    connect(&Theme::instance(), &Theme::changed, this, [this] { refresh(); });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { refresh(); });
}

AppMenu::~AppMenu()
{
    for (const Attached &a : std::as_const(m_attached))
        delete a.bar;
    delete m_globalBar;
}

AppMenu::Bar *AppMenu::build(QWidget *window)
{
    auto *bar = new Bar;
    bar->window = window;
    bar->widget = new QMenuBar(window);
    // Items with a role move to the application menu of the native macOS bar, and a separator
    // placed in front of them would be left dangling.
    const bool native = !window;

    QHash<MenuId, QMenu *> menus;
    for (MenuId id : {MenuId::File, MenuId::Edit, MenuId::View, MenuId::Go, MenuId::Tools, MenuId::Window, MenuId::Help})
        menus.insert(id, bar->widget->addMenu(tr(kMenuTitles[int(id)])));
    bar->windowMenu = menus.value(MenuId::Window);

    QHash<const char *, QMenu *> submenus;
    QHash<QMenu *, QActionGroup *> groups;
    for (const MenuEntry &entry : table()) {
        if ((entry.flags & MenuEntry::MacOnly) && !kMac)
            continue;
        QMenu *menu = menus.value(entry.menu);
        if (entry.submenu) {
            QMenu *&submenu = submenus[entry.submenu];
            if (!submenu)
                submenu = menu->addMenu(tr(entry.submenu));
            menu = submenu;
        }
        const bool movesAway = native && entry.role != QAction::NoRole;
        if ((entry.flags & MenuEntry::SeparatorBefore) && !movesAway && !menu->isEmpty())
            menu->addSeparator();

        auto *action = new QAction(tr(entry.label), bar->widget);
        action->setShortcuts(entry.keys);
        action->setMenuRole(entry.role);
        action->setCheckable(entry.flags & (MenuEntry::Checkable | MenuEntry::Exclusive));
        if (entry.flags & MenuEntry::Exclusive) {
            QActionGroup *&group = groups[menu];
            if (!group)
                group = new QActionGroup(menu);
            group->addAction(action);
        }
        connect(action, &QAction::triggered, this, [this, bar, &entry] { trigger(*bar, entry); });
        menu->addAction(action);
        bar->actions.insert(entry.command, action);
        if (entry.command == Command::ClearRecentFiles) {
            bar->recentMenu = menu;
            connect(menu, &QMenu::aboutToShow, this, [this, bar] { fillRecentMenu(*bar); });
        }
    }
    return bar;
}

// The files are read when the menu opens; only the item that clears them is part of the table.
void AppMenu::fillRecentMenu(const Bar &bar)
{
    QAction *clear = bar.actions.value(Command::ClearRecentFiles);
    for (QAction *item : bar.recentMenu->actions())
        if (item != clear)
            delete item;
    const QStringList files = AppSettings::recentSqlFiles();
    for (const QString &path : files) {
        QAction *item = new QAction(path, bar.recentMenu);
        item->setMenuRole(QAction::NoRole);
        connect(item, &QAction::triggered, this, [this, &bar, path] {
            const Attached *attached = find(targetOf(bar));
            if (attached && attached->workspace)
                attached->workspace->openFile(path);
        });
        bar.recentMenu->insertAction(clear, item);
    }
    if (!files.isEmpty())
        bar.recentMenu->insertSeparator(clear);
}

void AppMenu::attach(QWidget *window, CommandTarget *workspace)
{
    if (find(window))
        return;
    Attached attached{window, workspace, nullptr};
    if (useGlobalBar()) {
        if (!m_globalBar)
            m_globalBar = build(nullptr);
        // The native bar delivers the keys itself; this keeps them working where there is none.
        window->addActions(m_globalBar->actions.values());
    } else {
        attached.bar = build(window);
        if (auto *mainWindow = qobject_cast<QMainWindow *>(window))
            mainWindow->setMenuBar(attached.bar->widget);
        else if (window->layout())
            window->layout()->setMenuBar(attached.bar->widget);
    }
    m_attached << attached;
    window->installEventFilter(this);
    refresh();
}

void AppMenu::detach(QWidget *window)
{
    for (int i = 0; i < m_attached.size(); ++i) {
        if (m_attached.at(i).window != window)
            continue;
        window->removeEventFilter(this);
        delete m_attached.at(i).bar;
        m_attached.removeAt(i);
        break;
    }
    refresh();
}

void AppMenu::setLauncher(CommandTarget *launcher)
{
    m_launcher = launcher;
    refresh();
}

const AppMenu::Attached *AppMenu::find(const QWidget *window) const
{
    for (const Attached &a : m_attached)
        if (a.window == window)
            return &a;
    return nullptr;
}

QAction *AppMenu::action(const QWidget *window, Command command) const
{
    const Attached *attached = find(window);
    const Bar *bar = attached && attached->bar ? attached->bar : m_globalBar;
    return bar ? bar->actions.value(command) : nullptr;
}

QMenuBar *AppMenu::menuBar(const QWidget *window) const
{
    const Attached *attached = find(window);
    const Bar *bar = attached && attached->bar ? attached->bar : m_globalBar;
    return bar ? bar->widget.data() : nullptr;
}

QWidget *AppMenu::targetOf(const Bar &bar) const
{
    if (bar.window)
        return bar.window;
    return m_activeWindow && m_activeWindow->isVisible() ? m_activeWindow.data() : nullptr;
}

bool AppMenu::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::WindowActivate:
        m_activeWindow = static_cast<QWidget *>(watched);
        refresh();
        break;
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::WindowTitleChange:
        refresh();
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void AppMenu::onFocusChanged(QWidget *, QWidget *now)
{
    // Opening a menu from the keyboard moves the focus into the bar; the commands still mean
    // the widget the user was in.
    if (!now || qobject_cast<QMenuBar *>(now) || qobject_cast<QMenu *>(now))
        return;
    if (find(now->window()))
        m_activeWindow = now->window();
    m_editFocus = now;
    for (const auto &connection : std::as_const(m_editWatch))
        disconnect(connection);
    m_editWatch = EditCommands::watch(now, this, [this] { refresh(); });
    refresh();
}

void AppMenu::refresh()
{
    if (m_globalBar)
        refreshBar(*m_globalBar);
    for (const Attached &a : std::as_const(m_attached))
        if (a.bar)
            refreshBar(*a.bar);
}

void AppMenu::refreshBar(Bar &bar)
{
    QWidget *target = targetOf(bar);
    const Attached *attached = find(target);
    CommandTarget *workspace = attached ? attached->workspace : nullptr;
    // A window's own bar only speaks for widgets of that window.
    QWidget *focus = m_editFocus && (!bar.window || m_editFocus->window() == bar.window) ? m_editFocus.data() : nullptr;
    const Theme::Mode theme = Theme::instance().mode();

    for (const MenuEntry &entry : table()) {
        QAction *action = bar.actions.value(entry.command);
        if (!action)
            continue;
        bool enabled = false;
        bool checked = false;
        switch (entry.owner) {
        case CommandOwner::App:
            enabled = entry.command != Command::ClearRecentFiles || !AppSettings::recentSqlFiles().isEmpty();
            checked = (entry.command == Command::ThemeLight && theme == Theme::Mode::Light)
                      || (entry.command == Command::ThemeDark && theme == Theme::Mode::Dark);
            break;
        case CommandOwner::Launcher:
            enabled = m_launcher && m_launcher->canRun(entry.command);
            break;
        case CommandOwner::Workspace:
            enabled = workspace && workspace->canRun(entry.command);
            checked = workspace && workspace->isChecked(entry.command);
            break;
        case CommandOwner::Window:
            enabled = target != nullptr;
            break;
        case CommandOwner::Focus:
            enabled = focus && EditCommands::canRun(focus, *editOp(entry.command));
            break;
        }
        action->setEnabled(enabled);
        if (action->isCheckable())
            action->setChecked(checked);
    }

    if (bar.recentMenu)
        bar.recentMenu->menuAction()->setEnabled(bar.actions.value(Command::OpenSqlFile)->isEnabled());

    const bool hasTab = bar.actions.value(Command::CloseTab)->isEnabled();
    setKeys(bar.actions.value(Command::CloseTab), hasTab ? keysOf(Command::CloseTab) : QList<QKeySequence>());
    setKeys(bar.actions.value(Command::CloseWindow), keysOf(hasTab ? Command::CloseWindow : Command::CloseTab));

    listWindows(bar, target);
}

void AppMenu::listWindows(Bar &bar, QWidget *target)
{
    QStringList titles;
    QList<QWidget *> windows;
    for (const Attached &a : std::as_const(m_attached)) {
        if (!a.workspace || !a.window->isVisible())
            continue;
        windows << a.window;
        titles << a.window->windowTitle() + (a.window == target ? QStringLiteral("\n*") : QString());
    }
    if (titles == bar.windowTitles || !bar.windowMenu)
        return;
    bar.windowTitles = titles;
    qDeleteAll(bar.windowItems);
    bar.windowItems.clear();
    if (windows.isEmpty())
        return;
    bar.windowItems << bar.windowMenu->addSeparator();
    for (QWidget *window : std::as_const(windows)) {
        QAction *item = bar.windowMenu->addAction(window->windowTitle());
        item->setMenuRole(QAction::NoRole);
        item->setCheckable(true);
        item->setChecked(window == target);
        connect(item, &QAction::triggered, window, [window] {
            window->showNormal();
            window->raise();
            window->activateWindow();
        });
        bar.windowItems << item;
    }
}

void AppMenu::trigger(const Bar &bar, const MenuEntry &entry)
{
    QWidget *target = targetOf(bar);
    const Attached *attached = find(target);
    switch (entry.owner) {
    case CommandOwner::App:
        runAppCommand(entry.command);
        break;
    case CommandOwner::Launcher:
        if (m_launcher)
            m_launcher->run(entry.command);
        break;
    case CommandOwner::Workspace:
        if (attached && attached->workspace)
            attached->workspace->run(entry.command);
        break;
    case CommandOwner::Window: {
        // The application-wide bar also serves windows that are not attached (About, settings).
        QWidget *window = bar.window ? bar.window.data() : QApplication::activeWindow();
        if (!window)
            window = target;
        if (!window)
            break;
        if (entry.command == Command::CloseWindow)
            window->close();
        else if (entry.command == Command::Minimize)
            window->showMinimized();
        else if (entry.command == Command::Zoom)
            window->isMaximized() ? window->showNormal() : window->showMaximized();
        break;
    }
    case CommandOwner::Focus:
        if (m_editFocus)
            EditCommands::run(m_editFocus, *editOp(entry.command));
        break;
    }
    refresh();
}

void AppMenu::runAppCommand(Command command)
{
    switch (command) {
    case Command::ThemeLight: Theme::instance().apply(Theme::Mode::Light); break;
    case Command::ThemeDark: Theme::instance().apply(Theme::Mode::Dark); break;
    case Command::ClearRecentFiles: AppSettings::clearRecentSqlFiles(); break;
    case Command::Quit: QApplication::quit(); break;
    case Command::Help: showSingle<HelpDialog>(m_help); break;
    case Command::About: showSingle<AboutDialog>(m_about); break;
    case Command::AboutQt: QApplication::aboutQt(); break;
    case Command::Licenses: showSingle<LicensesDialog>(m_licenses); break;
    default: break;
    }
}
