#pragma once

#include "core/ConnectionConfig.h"

#include <QObject>
#include <QProcess>
#include <functional>

// Port forwarding through the OS `ssh` client (OpenSSH on macOS, Linux and Windows 10+).
// Using the system client keeps ~/.ssh/config, agents and known_hosts working as usual.
//
// A password is handed to ssh through SSH_ASKPASS pointing back at this executable;
// main() answers when MAGE_ASKPASS is set (see askpassMain()).
class SshTunnel : public QObject {
    Q_OBJECT
public:
    explicit SshTunnel(QObject *parent = nullptr);
    ~SshTunnel() override;

    using Ready = std::function<void(int localPort, const QString &error)>;
    // Forwards 127.0.0.1:<free port> to remoteHost:remotePort as seen from the SSH server.
    void start(const SshConfig &ssh, const QString &remoteHost, int remotePort, Ready ready);
    void stop();
    // True while the ssh process is up and the forward has been reported ready.
    bool isRunning() const;
    int localPort() const { return m_localPort; }

    static QString sshExecutable();
    // Returns true and prints the password when this process was launched as an askpass helper.
    static bool askpassMain();

private:
    void poll();
    void finish(const QString &error);

    QProcess *m_process = nullptr;
    int m_localPort = 0;
    int m_attempts = 0;
    Ready m_ready;
};
