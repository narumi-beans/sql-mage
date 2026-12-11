#pragma once

#include <QAction>
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <vector>

class QMenu;
class QMenuBar;
class QWidget;

enum class Command {
    NewConnection, NewQueryTab, OpenDatabase, OpenSqlFile, ClearRecentFiles, SaveSqlAs, ImportSqlFile, ExportDatabase,
    Commit, CloseTab, CloseWindow, Preferences, Quit,
    Undo, Redo, Cut, Copy, Paste, SelectAll,
    ThemeLight, ThemeDark, ToggleLeftPane, ToggleRightPane, ToggleConsole,
    QuickOpen, ProcessList, SearchDatabase,
    Minimize, Zoom, ShowConnectionList,
    Help, About, AboutQt, Licenses,
};

enum class MenuId { File, Edit, View, Go, Tools, Window, Help };

// Who carries a command out. The item is disabled while that party is missing.
enum class CommandOwner {
    App,        // AppMenu itself: theme, About, quit
    Launcher,   // the object given to setLauncher(): connection list, settings
    Workspace,  // the CommandTarget of the window the menu acts on
    Window,     // any open window
    Focus,      // the focus widget, through EditCommands
};

struct MenuEntry {
    // Exclusive: checkable, and one of a radio group formed by the entries of its submenu.
    enum Flag { None = 0, SeparatorBefore = 1, Checkable = 2, Exclusive = 4, MacOnly = 8 };

    Command command;
    MenuId menu;
    const char *submenu;  // label of a submenu inside `menu`, or nullptr
    const char *label;
    QList<QKeySequence> keys;
    QAction::MenuRole role;
    CommandOwner owner;
    int flags;
};

// Implemented by whoever handles Workspace or Launcher commands.
class CommandTarget {
public:
    virtual ~CommandTarget() = default;
    virtual bool canRun(Command command) const = 0;
    virtual bool isChecked(Command) const { return false; }
    virtual void run(Command command) = 0;
    // An entry of the recent files submenu.
    virtual void openFile(const QString &) {}
};

// The menu bar, built from one table. macOS shows a single application-wide bar that follows the
// active window and stays when none is open; elsewhere (and with AA_DontUseNativeMenuBar) every
// attached window gets its own bar. Either way each command exists once per bar and its key has
// no other owner in the window.
class AppMenu : public QObject {
    Q_OBJECT
public:
    static AppMenu &instance();
    static const std::vector<MenuEntry> &table();

    // `window` is a top-level window of the application; `workspace` handles the Workspace
    // commands for it (nullptr: they are disabled while this window is active).
    void attach(QWidget *window, CommandTarget *workspace = nullptr);
    // Call first thing in the window's destructor: its CommandTarget must not be asked again.
    void detach(QWidget *window);
    void setLauncher(CommandTarget *launcher);

    // Re-evaluates enabled and checked states. Call when a CommandTarget's answers change.
    void refresh();

    QAction *action(const QWidget *window, Command command) const;
    QMenuBar *menuBar(const QWidget *window) const;

private:
    struct Bar {
        QPointer<QMenuBar> widget;
        QPointer<QWidget> window;  // null: the application-wide bar, which follows the active window
        QHash<Command, QAction *> actions;
        QPointer<QMenu> windowMenu;
        QPointer<QMenu> recentMenu;
        QList<QAction *> windowItems;
        QStringList windowTitles;
    };
    struct Attached {
        QWidget *window;
        CommandTarget *workspace;
        Bar *bar;  // null: served by the application-wide bar
    };

    explicit AppMenu(QObject *parent);
    ~AppMenu() override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    Bar *build(QWidget *window);
    const Attached *find(const QWidget *window) const;
    QWidget *targetOf(const Bar &bar) const;
    void refreshBar(Bar &bar);
    void listWindows(Bar &bar, QWidget *target);
    void trigger(const Bar &bar, const MenuEntry &entry);
    void runAppCommand(Command command);
    void onFocusChanged(QWidget *old, QWidget *now);
    void fillRecentMenu(const Bar &bar);

    QList<Attached> m_attached;
    Bar *m_globalBar = nullptr;
    CommandTarget *m_launcher = nullptr;
    QPointer<QWidget> m_activeWindow;
    QPointer<QWidget> m_editFocus;
    QList<QMetaObject::Connection> m_editWatch;
    QPointer<QWidget> m_help;
    QPointer<QWidget> m_about;
    QPointer<QWidget> m_licenses;
};
