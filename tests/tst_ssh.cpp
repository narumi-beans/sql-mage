// Integration tests for the SSH tunnel against a real SSH server (ci/ssh-test-env.sh up).
// MAGE_TEST_SSH=sshHost:sshPort:sshUser:sshPassword:keyPath:remoteMysqlHost:remoteMysqlPort
// MAGE_TEST_MYSQL=host:port:user:password (only user/password are used here)
// Skipped when either is unset or when no ssh client is installed.
#include "db/DbSession.h"
#include "db/SshTunnel.h"

#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

class TestSsh : public QObject {
    Q_OBJECT
private:
    ConnectionConfig m_config;  // ssh.enabled, password auth
    QString m_keyPath;
    QTemporaryDir m_keyDir;

    // Opens the session and returns the error ("" on success). Fails the test after timeoutMs.
    static QString openSession(DbSession &session, QObject *context, int timeoutMs, qint64 *elapsedMs = nullptr)
    {
        QString error = "pending";
        QElapsedTimer timer;
        timer.start();
        session.open(context, [&](const QString &e) { error = e; });
        (void)QTest::qWaitFor([&] { return error != "pending"; }, timeoutMs);
        if (elapsedMs)
            *elapsedMs = timer.elapsed();
        return error;
    }

    static QueryResult query(DbSession &session, QObject *context, const QString &sql)
    {
        QueryResult result;
        bool done = false;
        session.exec(sql, context, [&](const QueryResult &r) { result = r; done = true; });
        (void)QTest::qWaitFor([&] { return done; }, 15000);
        return result;
    }

    static bool portAccepts(int port)
    {
        QTcpSocket probe;
        probe.connectToHost(QHostAddress::LocalHost, quint16(port));
        // peerPort() guards against a refused connect reported as connected (see SshTunnel::poll).
        const bool ok = probe.waitForConnected(1000) && probe.peerPort() == port;
        probe.abort();
        return ok;
    }

    // The tunnel is a private child of the session; it is the only SshTunnel there.
    static int tunnelPort(DbSession &session)
    {
        const auto tunnels = session.findChildren<SshTunnel *>();
        return tunnels.size() == 1 ? tunnels.first()->localPort() : 0;
    }

private slots:
    void initTestCase()
    {
        const QStringList ssh = qEnvironmentVariable("MAGE_TEST_SSH").split(':');
        const QStringList mysql = qEnvironmentVariable("MAGE_TEST_MYSQL").split(':');
        if (ssh.size() != 7 || mysql.size() < 4)
            QSKIP("MAGE_TEST_SSH or MAGE_TEST_MYSQL is not set");
        if (SshTunnel::sshExecutable().isEmpty())
            QSKIP("ssh client not found");

        m_config.id = "ssh-test";
        m_config.name = "ssh-test";
        m_config.host = ssh[5];
        m_config.port = ssh[6].toInt();
        m_config.user = mysql[2];
        m_config.password = mysql.mid(3).join(':');
        m_config.ssh.enabled = true;
        m_config.ssh.host = ssh[0];
        m_config.ssh.port = ssh[1].toInt();
        m_config.ssh.user = ssh[2];
        m_config.ssh.password = ssh[3];

        // ssh refuses keys readable by others; git does not keep the mode reliably.
        QVERIFY(m_keyDir.isValid());
        m_keyPath = m_keyDir.filePath("id_test");
        QVERIFY2(QFile::copy(ssh[4], m_keyPath), qPrintable(ssh[4]));
        QVERIFY(QFile::setPermissions(m_keyPath, QFile::ReadOwner | QFile::WriteOwner));
    }

    void passwordAuth()
    {
        DbSession session(m_config);
        const QString error = openSession(session, this, 20000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(session.state(), DbSession::State::Open);

        const QueryResult r = query(session, this, "SELECT 1");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.rows.size(), 1);
        QCOMPARE(r.rows[0][0].toString(), QString("1"));

        const int localPort = tunnelPort(session);
        QVERIFY(localPort > 0);
        QVERIFY(localPort != m_config.port);
        QVERIFY(localPort != 3306);
    }

    void keyAuth()
    {
        ConnectionConfig config = m_config;
        config.ssh.password.clear();
        config.ssh.useKey = true;
        config.ssh.keyPath = m_keyPath;
        DbSession session(config);
        const QString error = openSession(session, this, 20000);
        QVERIFY2(error.isEmpty(), qPrintable(error));

        const QueryResult r = query(session, this, "SELECT CURRENT_USER()");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.rows.size(), 1);
        QVERIFY(r.rows[0][0].toString().startsWith(config.user + "@"));
    }

    void wrongPasswordFails()
    {
        ConnectionConfig config = m_config;
        config.ssh.password = "wrong-password";
        DbSession session(config);
        qint64 elapsed = 0;
        const QString error = openSession(session, this, 20000, &elapsed);
        qInfo().noquote() << "wrong password error:" << error;
        QVERIFY2(error != "pending", "open() did not finish within 20 s");
        QVERIFY(elapsed < 20000);
        QVERIFY(error.startsWith(QString("SSH トンネルが終了しました（終了コード 255）")));
        QVERIFY2(error.contains("Permission denied"), qPrintable(error));
        QCOMPARE(session.state(), DbSession::State::Closed);
    }

    void unreachableServerFails()
    {
        ConnectionConfig config = m_config;
        config.ssh.host = "127.0.0.1";
        config.ssh.port = 1;
        DbSession session(config);
        qint64 elapsed = 0;
        const QString error = openSession(session, this, 20000, &elapsed);
        qInfo().noquote() << "unreachable error:" << error;
        QVERIFY2(error != "pending", "open() did not finish within 20 s");
        QVERIFY(elapsed < 20000);
        QVERIFY(error.startsWith(QString("SSH トンネルが終了しました（終了コード 255）")));
        QVERIFY2(error.contains("Connection refused"), qPrintable(error));
        QCOMPARE(session.state(), DbSession::State::Closed);
    }

    // A server that accepts TCP but never speaks SSH: the tunnel must not be reported
    // ready before ssh actually listens, and must give up with the tunnel timeout.
    void silentServerTimesOut()
    {
        QTcpServer silent;
        QVERIFY(silent.listen(QHostAddress::LocalHost, 0));
        ConnectionConfig config = m_config;
        config.ssh.host = "127.0.0.1";
        config.ssh.port = silent.serverPort();
        DbSession session(config);
        qint64 elapsed = 0;
        const QString error = openSession(session, this, 25000, &elapsed);
        qInfo().noquote() << "silent server error:" << error << "after" << elapsed << "ms";
        QCOMPARE(error, QString("SSH トンネルの確立がタイムアウトしました。"));
        QVERIFY(elapsed >= 14000);
        QCOMPARE(session.state(), DbSession::State::Closed);
    }

    void deadTunnelIsRestartedForTheNextStatement()
    {
        DbSession session(m_config);
        const QString error = openSession(session, this, 20000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(query(session, this, "USE mysql").ok());
        const quint64 oldId = session.connectionId();
        const int oldPort = tunnelPort(session);
        QSignalSpy reconnected(&session, &DbSession::reconnected);

        const auto processes = session.findChildren<QProcess *>();
        QCOMPARE(processes.size(), 1);
        processes.first()->kill();
        QVERIFY(processes.first()->waitForFinished(5000));
        QVERIFY(!portAccepts(oldPort));

        const QueryResult r = query(session, this, "SELECT DATABASE(), CONNECTION_ID()");
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.rows[0][0].toString(), QString("mysql"));
        QVERIFY(r.rows[0][1].toULongLong() != oldId);
        QCOMPARE(reconnected.count(), 1);
        QCOMPARE(session.state(), DbSession::State::Open);
        QVERIFY(portAccepts(tunnelPort(session)));
    }

    void closeStopsTunnel()
    {
        int port = 0;
        {
            DbSession session(m_config);
            const QString error = openSession(session, this, 20000);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            port = tunnelPort(session);
            QVERIFY(port > 0);
            QVERIFY(portAccepts(port));
        }
        QVERIFY(!portAccepts(port));

        // close() alone also stops forwarding.
        DbSession session(m_config);
        const QString error = openSession(session, this, 20000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        port = tunnelPort(session);
        QVERIFY(portAccepts(port));
        session.close();
        QVERIFY(!portAccepts(port));
    }
};

int main(int argc, char *argv[])
{
    // ssh re-executes this binary as its askpass helper (see SshTunnel).
    if (SshTunnel::askpassMain())
        return 0;
    QCoreApplication app(argc, argv);
    TestSsh test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}

#include "tst_ssh.moc"
