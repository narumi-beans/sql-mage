#include "ui/Launcher.h"

#include "core/AppSettings.h"
#include "core/ConnectionStore.h"
#include "core/KeychainSecretStore.h"
#include "db/DbSession.h"
#include "ui/ConnectionDialogs.h"
#include "ui/MainWindow.h"
#include "ui/SettingsDialog.h"

#include <QApplication>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>

Launcher::Launcher(QObject *parent)
    : QObject(parent), m_credentialStore(std::make_unique<KeychainSecretStore>()),
      m_startupLanguage(AppSettings::language())
{
    m_store = new ConnectionStore(ConnectionStore::defaultFilePath());
    // The one place where the setting picks the password storage.
    m_store->setCredentialStore(m_credentialStore.get(), AppSettings::useKeychain() ? SecretLocation::CredentialStore
                                                                                   : SecretLocation::File);
    QString error;
    if (!m_store->load(&error))
        QMessageBox::warning(nullptr, tr("接続一覧"), error);
    // A move to the credential store that was cut short left password copies in the file.
    if (m_store->hasLeftoverFileSecrets() && !m_store->moveSecrets(m_store->secretLocation(), {}, &error))
        QMessageBox::warning(nullptr, tr("パスワードの保存先"), error);

    m_list = new ConnectionListWindow(m_store);
    m_list->setAttribute(Qt::WA_DeleteOnClose, false);
    connect(m_list, &ConnectionListWindow::connectRequested, this, &Launcher::connectTo);
    connect(m_list, &ConnectionListWindow::settingsRequested, this, &Launcher::showSettings);
    AppMenu::instance().setLauncher(this);

    // macOS keeps the application running without windows; coming back to it shows the list.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive)
            return;
        const auto windows = QApplication::topLevelWidgets();
        if (std::none_of(windows.cbegin(), windows.cend(), [](const QWidget *w) { return w->isVisible(); }))
            show();
    });
}

Launcher::~Launcher()
{
    AppMenu::instance().setLauncher(nullptr);
    delete m_list;
    delete m_store;  // before the credential store it points to
}

void Launcher::show()
{
    m_list->show();
    m_list->raise();
    m_list->activateWindow();
}

bool Launcher::canRun(Command) const
{
    return true;
}

void Launcher::run(Command command)
{
    switch (command) {
    case Command::NewConnection:
        show();
        m_list->addConnection();
        break;
    case Command::ShowConnectionList:
        show();
        break;
    case Command::Preferences:
        showSettings();
        break;
    default:
        break;
    }
}

void Launcher::showSettings()
{
    if (!m_settings) {
        SettingsDialog::Hooks hooks;
        hooks.startupLanguage = m_startupLanguage;
        hooks.restartBlocker = [this] { return restartBlocker(); };
        hooks.restart = [this] { restart(); };
        m_settings = new SettingsDialog(m_store, hooks, QApplication::activeWindow());
        m_settings->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_settings->show();
    m_settings->raise();
    m_settings->activateWindow();
}

QString Launcher::restartBlocker() const
{
    for (const auto &workspace : m_workspaces)
        if (workspace && workspace->hasUnsavedWork())
            return tr("コミットしていない変更、または実行中のクエリがあるウィンドウがあります。"
                      "コミットするか破棄し、クエリが終わってから再起動してください。");
    return {};
}

void Launcher::restart()
{
    if (!restartBlocker().isEmpty())
        return;
    QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
    QApplication::quit();
}

void Launcher::connectTo(const ConnectionConfig &requested)
{
    // The list hands out configs without passwords; they are read here, once per connect.
    QString secretError;
    const auto stored = m_store->withSecrets(requested.id, &secretError);
    if (!stored) {
        QMessageBox::warning(m_list, tr("接続できません"), secretError);
        return;
    }
    const ConnectionConfig config = *stored;
    auto *session = new DbSession(config);
    auto *progress = new QProgressDialog(tr("%1 に接続しています…").arg(config.name), tr("キャンセル"), 0, 0, m_list);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(300);
    progress->setAttribute(Qt::WA_DeleteOnClose);

    // The progress dialog is the callback context: cancelling it drops the callback.
    connect(progress, &QProgressDialog::canceled, session, &QObject::deleteLater);
    session->open(progress, [this, session, progress, config](const QString &error) {
        progress->disconnect(session);
        progress->close();
        if (!error.isEmpty()) {
            session->deleteLater();
            QMessageBox::warning(m_list, tr("接続できません"), tr("%1 に接続できませんでした。\n\n%2").arg(config.name, error));
            return;
        }
        auto *window = new MainWindow(session);
        m_workspaces.removeAll(nullptr);
        m_workspaces << window;
        window->show();
        window->raise();
    });
}
