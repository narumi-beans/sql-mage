#pragma once

#include "core/ConnectionConfig.h"
#include "ui/AppMenu.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <memory>

class ConnectionListWindow;
class ConnectionStore;
class MainWindow;
class SecretStore;
class SettingsDialog;

// Application flow (SPEC §2): S1 ⇄ S2 → S3 → S4. Also carries out the menu commands that do
// not belong to one workspace: the connection list and the settings.
class Launcher : public QObject, public CommandTarget {
    Q_OBJECT
public:
    explicit Launcher(QObject *parent = nullptr);
    ~Launcher() override;
    void show();

    // Opens a session (with progress feedback) and the workspace window on success.
    void connectTo(const ConnectionConfig &requested);

    bool canRun(Command command) const override;
    void run(Command command) override;

private:
    void showSettings();
    // Why a restart would lose work; empty when nothing would be lost.
    QString restartBlocker() const;
    void restart();

    std::unique_ptr<SecretStore> m_credentialStore;
    ConnectionStore *m_store;
    QPointer<ConnectionListWindow> m_list;
    QList<QPointer<MainWindow>> m_workspaces;
    QPointer<SettingsDialog> m_settings;
    QString m_startupLanguage;
};
