#include "core/KeychainSecretStore.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>

#include <qtkeychain/keychain.h>

namespace {

QKeychain::Error runJob(QKeychain::Job &job, QString *error)
{
    job.setAutoDelete(false);
    QEventLoop loop;
    QObject::connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
    job.start();
    loop.exec();
    if (job.error() != QKeychain::NoError && job.error() != QKeychain::EntryNotFound && error)
        *error = QCoreApplication::translate("KeychainSecretStore", "OS の資格情報ストアにアクセスできません: %1")
                     .arg(job.errorString());
    return job.error();
}

const QString kProbeKey = QStringLiteral("mage-probe");

} // namespace

KeychainSecretStore::KeychainSecretStore(QString service) : m_service(std::move(service)) {}

bool KeychainSecretStore::probe(QString *error)
{
    const ConnectionSecrets sample{QStringLiteral("probe"), QString()};
    ConnectionSecrets stored;
    if (!write(kProbeKey, sample, error) || !read(kProbeKey, &stored, error))
        return false;
    if (stored != sample) {
        if (error)
            *error = QCoreApplication::translate("KeychainSecretStore",
                                                 "OS の資格情報ストアに書き込んだ値を読み戻せません。");
        return false;
    }
    return remove(kProbeKey, error);
}

bool KeychainSecretStore::read(const QString &connectionId, ConnectionSecrets *secrets, QString *error)
{
    QKeychain::ReadPasswordJob job(m_service);
    job.setKey(connectionId);
    const QKeychain::Error result = runJob(job, error);
    if (result != QKeychain::NoError && result != QKeychain::EntryNotFound)
        return false;
    const QJsonObject o = QJsonDocument::fromJson(job.textData().toUtf8()).object();
    *secrets = {o.value("db").toString(), o.value("ssh").toString()};
    return true;
}

bool KeychainSecretStore::write(const QString &connectionId, const ConnectionSecrets &secrets, QString *error)
{
    if (secrets.isEmpty())
        return remove(connectionId, error);
    QKeychain::WritePasswordJob job(m_service);
    job.setKey(connectionId);
    job.setTextData(QString::fromUtf8(
        QJsonDocument(QJsonObject{{"db", secrets.db}, {"ssh", secrets.ssh}}).toJson(QJsonDocument::Compact)));
    return runJob(job, error) == QKeychain::NoError;
}

bool KeychainSecretStore::remove(const QString &connectionId, QString *error)
{
    QKeychain::DeletePasswordJob job(m_service);
    job.setKey(connectionId);
    const QKeychain::Error result = runJob(job, error);
    return result == QKeychain::NoError || result == QKeychain::EntryNotFound;
}
