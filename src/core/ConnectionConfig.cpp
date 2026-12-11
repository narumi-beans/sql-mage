#include "core/ConnectionConfig.h"

#include <array>
#include <utility>

namespace {

const std::array<std::pair<SslMode, const char *>, 5> kSslModes = {{
    {SslMode::Preferred, "PREFERRED"},
    {SslMode::Disabled, "DISABLED"},
    {SslMode::Required, "REQUIRED"},
    {SslMode::VerifyCa, "VERIFY_CA"},
    {SslMode::VerifyIdentity, "VERIFY_IDENTITY"},
}};

const std::array<std::pair<DbType, const char *>, 4> kDbTypes = {{
    {DbType::MySql, "mysql"},
    {DbType::PostgreSql, "postgresql"},
    {DbType::Sqlite, "sqlite"},
    {DbType::SqlServer, "sqlserver"},
}};

} // namespace

QString sslModeKey(SslMode mode)
{
    for (const auto &[m, key] : kSslModes)
        if (m == mode)
            return QString::fromLatin1(key);
    return QStringLiteral("PREFERRED");
}

std::optional<SslMode> sslModeFromKey(const QString &key)
{
    for (const auto &[m, k] : kSslModes)
        if (key == QLatin1String(k))
            return m;
    return std::nullopt;
}

QJsonObject ConnectionConfig::toJson() const
{
    QString dbTypeKey;
    for (const auto &[t, key] : kDbTypes)
        if (t == dbType)
            dbTypeKey = QString::fromLatin1(key);

    return QJsonObject{
        {"id", id},
        {"group", group},
        {"name", name},
        {"label", QString::fromLatin1(envLabelInfo(label).key)},
        {"dbType", dbTypeKey},
        {"hostType", hostType == HostType::Socket ? "socket" : "tcp"},
        {"host", host},
        {"port", port},
        {"socket", socketPath},
        {"user", user},
        {"password", password},
        {"database", database},
        {"file", filePath},
        {"ssl", QJsonObject{{"mode", sslModeKey(ssl.mode)},
                            {"key", ssl.keyPath},
                            {"cert", ssl.certPath},
                            {"ca", ssl.caPath}}},
        {"ssh", QJsonObject{{"enabled", ssh.enabled},
                            {"version", ssh.version},
                            {"host", ssh.host},
                            {"port", ssh.port},
                            {"user", ssh.user},
                            {"password", ssh.password},
                            {"useKey", ssh.useKey},
                            {"key", ssh.keyPath}}},
    };
}

std::optional<ConnectionConfig> ConnectionConfig::fromJson(const QJsonObject &json)
{
    ConnectionConfig c;
    c.id = json.value("id").toString();
    c.name = json.value("name").toString();
    if (c.id.isEmpty() || c.name.isEmpty())
        return std::nullopt;

    const auto label = envLabelFromKey(json.value("label").toString());
    if (!label)
        return std::nullopt;
    c.label = *label;

    const QString dbTypeKey = json.value("dbType").toString(QStringLiteral("mysql"));
    bool knownType = false;
    for (const auto &[t, key] : kDbTypes)
        if (dbTypeKey == QLatin1String(key)) {
            c.dbType = t;
            knownType = true;
        }
    if (!knownType)
        return std::nullopt;

    c.group = json.value("group").toString();
    c.hostType = json.value("hostType").toString() == QLatin1String("socket") ? HostType::Socket : HostType::Tcp;
    c.host = json.value("host").toString();
    c.port = json.value("port").toInt(ConnectionConfig::defaultPort(c.dbType));
    c.socketPath = json.value("socket").toString();
    c.user = json.value("user").toString();
    c.password = json.value("password").toString();
    c.database = json.value("database").toString();
    c.filePath = json.value("file").toString();

    const QJsonObject ssl = json.value("ssl").toObject();
    c.ssl.mode = sslModeFromKey(ssl.value("mode").toString()).value_or(SslMode::Preferred);
    c.ssl.keyPath = ssl.value("key").toString();
    c.ssl.certPath = ssl.value("cert").toString();
    c.ssl.caPath = ssl.value("ca").toString();

    const QJsonObject ssh = json.value("ssh").toObject();
    c.ssh.enabled = ssh.value("enabled").toBool(false);
    c.ssh.version = ssh.value("version").toString(c.ssh.version);
    c.ssh.host = ssh.value("host").toString();
    c.ssh.port = ssh.value("port").toInt(22);
    c.ssh.user = ssh.value("user").toString();
    c.ssh.password = ssh.value("password").toString();
    c.ssh.useKey = ssh.value("useKey").toBool(false);
    c.ssh.keyPath = ssh.value("key").toString();
    return c;
}
