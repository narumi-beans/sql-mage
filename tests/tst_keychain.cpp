// Exercises the real OS credential store under the service "MageTest-keychain".
// Runs only with MAGE_TEST_KEYCHAIN=1 (it may show an OS prompt).
#include "core/ConnectionStore.h"
#include "core/KeychainSecretStore.h"

#include <QTemporaryDir>
#include <QtTest>

class TestKeychain : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        if (qEnvironmentVariable("MAGE_TEST_KEYCHAIN") != QLatin1String("1"))
            QSKIP("MAGE_TEST_KEYCHAIN is not 1");
    }

    void cleanup() { m_os.remove(m_id, nullptr); }

    void probe()
    {
        QString error;
        QVERIFY2(m_os.probe(&error), qPrintable(error));
    }

    void writeReadOverwriteRemove()
    {
        QString error;
        ConnectionSecrets value{"unset", "unset"};

        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QVERIFY(value.isEmpty());

        QVERIFY2(m_os.write(m_id, {"pw-ä-1", "ssh-pw-1"}, &error), qPrintable(error));
        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QCOMPARE(value.db, QString("pw-ä-1"));
        QCOMPARE(value.ssh, QString("ssh-pw-1"));

        QVERIFY2(m_os.write(m_id, {"pw-2", QString()}, &error), qPrintable(error));
        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QCOMPARE(value.db, QString("pw-2"));
        QCOMPARE(value.ssh, QString());

        QVERIFY2(m_os.write(m_id, {}, &error), qPrintable(error));
        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QVERIFY(value.isEmpty());
    }

    void moveThroughConnectionStore()
    {
        QTemporaryDir dir;
        ConnectionStore store(dir.filePath("connections.json"));
        store.setCredentialStore(&m_os, SecretLocation::File);
        ConnectionConfig c;
        c.id = m_id;
        c.name = "keychain";
        c.password = "db-pw";
        c.ssh.password = "ssh-pw";
        QVERIFY(store.upsert(c));

        QString error;
        QVERIFY2(store.moveSecrets(SecretLocation::CredentialStore, {}, &error), qPrintable(error));
        ConnectionSecrets value;
        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QCOMPARE(value.db, QString("db-pw"));
        QCOMPARE(value.ssh, QString("ssh-pw"));

        QVERIFY2(store.moveSecrets(SecretLocation::File, {}, &error), qPrintable(error));
        QVERIFY2(m_os.read(m_id, &value, &error), qPrintable(error));
        QVERIFY(value.isEmpty());
        QCOMPARE(store.withSecrets(m_id)->password, QString("db-pw"));
    }

private:
    KeychainSecretStore m_os{QStringLiteral("MageTest-keychain")};
    const QString m_id = QStringLiteral("tst-keychain-connection");
};

QTEST_GUILESS_MAIN(TestKeychain)
#include "tst_keychain.moc"
