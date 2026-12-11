#include "db/SshTunnel.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <cstdio>

namespace {

constexpr int kPollIntervalMs = 200;
constexpr int kMaxAttempts = 75;  // 15 s

int freeLocalPort()
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return 0;
    return probe.serverPort();
}

} // namespace

SshTunnel::SshTunnel(QObject *parent) : QObject(parent) {}

SshTunnel::~SshTunnel()
{
    stop();
}

QString SshTunnel::sshExecutable()
{
    QString exe = QStandardPaths::findExecutable(QStringLiteral("ssh"));
#ifdef Q_OS_WIN
    if (exe.isEmpty()) {
        const QString builtin = qEnvironmentVariable("SystemRoot", "C:/Windows") + "/System32/OpenSSH/ssh.exe";
        if (QFileInfo::exists(builtin))
            exe = builtin;
    }
#endif
    return exe;
}

bool SshTunnel::askpassMain()
{
    if (!qEnvironmentVariableIsSet("MAGE_ASKPASS"))
        return false;
    const QByteArray secret = qgetenv("MAGE_ASKPASS_SECRET");
    std::fwrite(secret.constData(), 1, size_t(secret.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    return true;
}

void SshTunnel::start(const SshConfig &ssh, const QString &remoteHost, int remotePort, Ready ready)
{
    stop();
    m_ready = std::move(ready);

    const QString exe = sshExecutable();
    if (exe.isEmpty()) {
        finish(tr("ssh コマンドが見つかりません。OpenSSH クライアントをインストールしてください。"));
        return;
    }
    // ssh reads a host or user that starts with "-" as an option (-oProxyCommand=... runs a command).
    if (ssh.host.trimmed().startsWith('-') || ssh.user.startsWith('-') || remoteHost.startsWith('-')) {
        finish(tr("SSH のホスト名またはユーザー名が不正です。"));
        return;
    }
    m_localPort = freeLocalPort();
    if (m_localPort == 0) {
        finish(tr("トンネル用のローカルポートを確保できません。"));
        return;
    }

    QStringList args{
        "-N",
        "-o", "ExitOnForwardFailure=yes",
        "-o", "ServerAliveInterval=30",
        "-o", "StrictHostKeyChecking=accept-new",
        "-L", QStringLiteral("127.0.0.1:%1:%2:%3").arg(m_localPort).arg(remoteHost).arg(remotePort),
    };
    if (ssh.port > 0)
        args << "-p" << QString::number(ssh.port);
    if (!ssh.user.isEmpty())
        args << "-l" << ssh.user;
    if (ssh.useKey && !ssh.keyPath.isEmpty())
        args << "-i" << ssh.keyPath << "-o" << "IdentitiesOnly=yes";

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!ssh.password.isEmpty()) {
        env.insert("SSH_ASKPASS", QCoreApplication::applicationFilePath());
        env.insert("SSH_ASKPASS_REQUIRE", "force");
        if (!env.contains("DISPLAY"))
            env.insert("DISPLAY", ":0");
        env.insert("MAGE_ASKPASS", "1");
        env.insert("MAGE_ASKPASS_SECRET", ssh.password);
        args << "-o" << "NumberOfPasswordPrompts=1";
    } else {
        args << "-o" << "BatchMode=yes";
    }
    args << "--" << ssh.host;

    m_process = new QProcess(this);
    m_process->setProcessEnvironment(env);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (m_ready) {
            const QString err = QString::fromLocal8Bit(m_process->readAllStandardError()).trimmed();
            finish(tr("SSH トンネルが終了しました（終了コード %1）: %2").arg(code).arg(err));
        }
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && m_ready)
            finish(tr("ssh を起動できません: %1").arg(m_process->errorString()));
    });
    m_attempts = 0;
    m_process->start(exe, args);
    QTimer::singleShot(kPollIntervalMs, this, &SshTunnel::poll);
}

void SshTunnel::poll()
{
    if (!m_ready || !m_process || m_process->state() == QProcess::NotRunning)
        return;
    QTcpSocket probe;
    probe.connectToHost(QHostAddress::LocalHost, quint16(m_localPort));
    // Some kernels (macOS 27) answer the second connect() after an async refusal with
    // EISCONN, which Qt reports as connected; a real connection has a peer port.
    if (probe.waitForConnected(150) && probe.peerPort() == m_localPort) {
        probe.abort();
        finish({});
        return;
    }
    if (++m_attempts >= kMaxAttempts) {
        finish(tr("SSH トンネルの確立がタイムアウトしました。"));
        stop();
        return;
    }
    QTimer::singleShot(kPollIntervalMs, this, &SshTunnel::poll);
}

void SshTunnel::finish(const QString &error)
{
    Ready ready = std::move(m_ready);
    m_ready = nullptr;
    if (ready)
        ready(error.isEmpty() ? m_localPort : 0, error);
}

bool SshTunnel::isRunning() const
{
    return m_process && !m_ready && m_process->state() == QProcess::Running;
}

void SshTunnel::stop()
{
    if (!m_process)
        return;
    m_process->disconnect(this);
    m_process->kill();
    m_process->waitForFinished(2000);
    m_process->deleteLater();
    m_process = nullptr;
}
