#include "core/ConnectionStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

// The password fields of connections.json. ConnectionStore stays the only writer of the file.
class ConnectionStore::FileSecrets : public SecretStore {
public:
    explicit FileSecrets(ConnectionStore *store) : m_store(store) {}

    bool read(const QString &id, ConnectionSecrets *secrets, QString *) override
    {
        *secrets = m_store->m_fileSecrets.value(id);
        return true;
    }

    bool write(const QString &id, const ConnectionSecrets &secrets, QString *error) override
    {
        const ConnectionSecrets previous = m_store->m_fileSecrets.value(id);
        if (previous == secrets)
            return true;
        set(id, secrets);
        if (m_store->save(error))
            return true;
        set(id, previous);
        return false;
    }

    bool remove(const QString &id, QString *error) override { return write(id, {}, error); }

private:
    void set(const QString &id, const ConnectionSecrets &secrets)
    {
        if (secrets.isEmpty())
            m_store->m_fileSecrets.remove(id);
        else
            m_store->m_fileSecrets.insert(id, secrets);
    }

    ConnectionStore *m_store;
};

ConnectionStore::ConnectionStore(QString filePath, QObject *parent)
    : QObject(parent), m_filePath(std::move(filePath)), m_fileStore(std::make_unique<FileSecrets>(this))
{
}

ConnectionStore::~ConnectionStore() = default;

void ConnectionStore::setCredentialStore(SecretStore *store, SecretLocation location)
{
    m_credentialStore = store;
    m_location = store ? location : SecretLocation::File;
}

SecretStore &ConnectionStore::secrets(SecretLocation location) const
{
    return location == SecretLocation::CredentialStore && m_credentialStore ? *m_credentialStore : *m_fileStore;
}

bool ConnectionStore::readSecrets(const QString &id, ConnectionSecrets *secrets, QString *error) const
{
    auto cached = m_secretCache.constFind(id);
    if (cached == m_secretCache.cend()) {
        ConnectionSecrets fresh;
        if (!this->secrets(m_location).read(id, &fresh, error))
            return false;
        cached = m_secretCache.insert(id, fresh);
    }
    *secrets = *cached;
    return true;
}

std::optional<ConnectionConfig> ConnectionStore::withSecrets(const QString &id, QString *error) const
{
    auto config = find(id);
    if (!config) {
        if (error)
            *error = tr("接続が見つかりません。");
        return std::nullopt;
    }
    ConnectionSecrets secrets;
    if (!readSecrets(id, &secrets, error))
        return std::nullopt;
    config->password = secrets.db;
    config->ssh.password = secrets.ssh;
    return config;
}

bool ConnectionStore::hasLeftoverFileSecrets() const
{
    return m_location == SecretLocation::CredentialStore && !m_fileSecrets.isEmpty();
}

bool ConnectionStore::moveSecrets(SecretLocation target, const std::function<void()> &persist, QString *error)
{
    if (!m_credentialStore) {
        if (target == SecretLocation::File)
            return true;
        if (error)
            *error = tr("OS の資格情報ストアを利用できません。");
        return false;
    }
    SecretStore &to = secrets(target);
    SecretStore &from = *(target == SecretLocation::File ? m_credentialStore : m_fileStore.get());
    // After an earlier run switched over, `to` is what the user has been editing since.
    const bool resuming = m_location == target;
    if (!resuming && !to.probe(error))
        return false;

    QStringList copied;
    for (const auto &c : std::as_const(m_connections)) {
        QString reason;
        const auto fail = [&] {
            if (error)
                *error = tr("「%1」のパスワードを移せません: %2").arg(c.name, reason);
            return false;
        };
        ConnectionSecrets source;
        ConnectionSecrets existing;
        if (!from.read(c.id, &source, &reason))
            return fail();
        if (source.isEmpty())
            continue;
        if (!to.read(c.id, &existing, &reason))
            return fail();
        copied << c.id;
        if (existing == source || (resuming && !existing.isEmpty()))
            continue;
        ConnectionSecrets written;
        if (!to.write(c.id, source, &reason) || !to.read(c.id, &written, &reason))
            return fail();
        if (written != source) {
            reason = tr("書き込んだ値を読み戻せません。");
            return fail();
        }
    }

    m_location = target;
    if (persist)
        persist();

    bool clean = true;
    for (const QString &id : std::as_const(copied))
        clean = from.remove(id, error) && clean;
    return clean;
}

QString ConnectionStore::defaultFilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/connections.json");
}

bool ConnectionStore::load(QString *error)
{
    m_groups.clear();
    m_connections.clear();
    m_fileSecrets.clear();
    m_secretCache.clear();

    QFile file(m_filePath);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = tr("接続ファイルを読み込めません: %1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject root = doc.object();
    for (const QJsonValue &g : root.value("groups").toArray())
        if (!g.toString().isEmpty() && !m_groups.contains(g.toString()))
            m_groups << g.toString();
    for (const QJsonValue &c : root.value("connections").toArray()) {
        auto config = ConnectionConfig::fromJson(c.toObject());
        if (!config)
            continue;
        const ConnectionSecrets inFile{config->password, config->ssh.password};
        if (!inFile.isEmpty())
            m_fileSecrets.insert(config->id, inFile);
        config->password.clear();
        config->ssh.password.clear();
        m_connections << *config;
    }
    return true;
}

bool ConnectionStore::save(QString *error) const
{
    QDir().mkpath(QFileInfo(m_filePath).absolutePath());

    QJsonArray connections;
    for (ConnectionConfig c : m_connections) {
        const ConnectionSecrets inFile = m_fileSecrets.value(c.id);
        c.password = inFile.db;
        c.ssh.password = inFile.ssh;
        connections << c.toJson();
    }
    const QJsonObject root{{"version", 1}, {"groups", QJsonArray::fromStringList(m_groups)}, {"connections", connections}};

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    QFile::setPermissions(m_filePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QStringList ConnectionStore::groups() const
{
    QStringList result = m_groups;
    for (const auto &c : m_connections)
        if (!result.contains(c.group))
            result << c.group;
    return result;
}

std::optional<ConnectionConfig> ConnectionStore::find(const QString &id) const
{
    for (const auto &c : m_connections)
        if (c.id == id)
            return c;
    return std::nullopt;
}

bool ConnectionStore::upsert(ConnectionConfig config, QString *error)
{
    if (config.id.isEmpty())
        config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const ConnectionSecrets given{config.password, config.ssh.password};
    config.password.clear();
    config.ssh.password.clear();
    const auto cached = m_secretCache.constFind(config.id);
    if (cached == m_secretCache.cend() || *cached != given) {
        if (!secrets(m_location).write(config.id, given, error))
            return false;
        m_secretCache.insert(config.id, given);
    }
    if (!config.group.isEmpty() && !m_groups.contains(config.group))
        m_groups << config.group;

    auto it = std::find_if(m_connections.begin(), m_connections.end(),
                           [&](const ConnectionConfig &c) { return c.id == config.id; });
    if (it != m_connections.end())
        *it = config;
    else
        m_connections << config;

    if (!save(error))
        return false;
    emit changed();
    return true;
}

bool ConnectionStore::remove(const QString &id, QString *error)
{
    m_connections.erase(std::remove_if(m_connections.begin(), m_connections.end(),
                                       [&](const ConnectionConfig &c) { return c.id == id; }),
                        m_connections.end());
    m_fileSecrets.remove(id);
    m_secretCache.remove(id);
    if (!save(error))
        return false;
    emit changed();
    // The connection is gone from the list even if its credential entry cannot be deleted.
    return secrets(m_location).remove(id, error);
}

bool ConnectionStore::rename(const QString &id, const QString &name, QString *error)
{
    const auto it = std::find_if(m_connections.begin(), m_connections.end(),
                                 [&](const ConnectionConfig &c) { return c.id == id; });
    if (it == m_connections.end()) {
        if (error)
            *error = tr("接続が見つかりません。");
        return false;
    }
    it->name = name;
    if (!save(error))
        return false;
    emit changed();
    return true;
}

bool ConnectionStore::addGroup(const QString &name, QString *error)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || groups().contains(trimmed))
        return true;
    m_groups << trimmed;
    if (!save(error))
        return false;
    emit changed();
    return true;
}

bool ConnectionStore::renameGroup(const QString &oldName, const QString &newName, QString *error)
{
    const QString name = newName.trimmed();
    if (name.isEmpty()) {
        if (error)
            *error = tr("グループ名を入力してください。");
        return false;
    }
    if (name == oldName)
        return true;
    if (groups().contains(name)) {
        if (error)
            *error = tr("「%1」というグループはすでにあります。").arg(name);
        return false;
    }
    const int at = m_groups.indexOf(oldName);
    if (at >= 0)
        m_groups[at] = name;
    else
        m_groups << name;
    for (auto &c : m_connections)
        if (c.group == oldName)
            c.group = name;
    if (!save(error))
        return false;
    emit changed();
    return true;
}

std::optional<ConnectionConfig> ConnectionStore::duplicate(const QString &id, QString *error)
{
    const auto at = std::find_if(m_connections.cbegin(), m_connections.cend(),
                                 [&](const ConnectionConfig &c) { return c.id == id; }) - m_connections.cbegin();
    if (at == m_connections.size()) {
        if (error)
            *error = tr("接続が見つかりません。");
        return std::nullopt;
    }
    QStringList names;
    for (const auto &c : m_connections)
        names << c.name;
    const ConnectionConfig &original = m_connections.at(at);
    ConnectionConfig copy = original;
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    copy.name = tr("%1 (コピー)").arg(original.name);
    for (int n = 2; names.contains(copy.name); ++n)
        copy.name = tr("%1 (コピー %2)").arg(original.name).arg(n);
    ConnectionSecrets secretsOfOriginal;
    if (!readSecrets(id, &secretsOfOriginal, error)
        || !secrets(m_location).write(copy.id, secretsOfOriginal, error))
        return std::nullopt;
    m_secretCache.insert(copy.id, secretsOfOriginal);
    m_connections.insert(at + 1, copy);
    if (!save(error)) {
        m_connections.removeAt(at + 1);
        secrets(m_location).remove(copy.id, nullptr);
        m_secretCache.remove(copy.id);
        return std::nullopt;
    }
    emit changed();
    return copy;
}

bool ConnectionStore::moveConnection(const QString &id, const QString &group, const QString &beforeId, QString *error)
{
    const auto indexOf = [this](const QString &connectionId) {
        for (int i = 0; i < m_connections.size(); ++i)
            if (m_connections.at(i).id == connectionId)
                return i;
        return -1;
    };
    const int from = indexOf(id);
    if (from < 0 || id == beforeId)
        return from >= 0;
    ConnectionConfig moved = m_connections.takeAt(from);
    moved.group = group;

    int to = beforeId.isEmpty() ? -1 : indexOf(beforeId);
    if (to < 0) {
        to = int(m_connections.size());
        for (int i = int(m_connections.size()) - 1; i >= 0; --i)
            if (m_connections.at(i).group == group) {
                to = i + 1;
                break;
            }
    }
    m_connections.insert(to, moved);
    if (!group.isEmpty() && !m_groups.contains(group))
        m_groups << group;
    if (!save(error))
        return false;
    emit changed();
    return true;
}

bool ConnectionStore::moveGroup(const QString &name, const QString &beforeGroup, QString *error)
{
    if (name.isEmpty() || name == beforeGroup)
        return !name.isEmpty();
    QStringList order = groups();
    order.removeAll(QString());
    if (!order.contains(name))
        return false;
    order.removeAll(name);
    const int at = beforeGroup.isEmpty() ? -1 : int(order.indexOf(beforeGroup));
    order.insert(at < 0 ? order.size() : at, name);
    m_groups = order;
    if (!save(error))
        return false;
    emit changed();
    return true;
}
