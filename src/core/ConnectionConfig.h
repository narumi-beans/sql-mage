#pragma once

#include "core/DbType.h"
#include "core/EnvLabel.h"

#include <QJsonObject>
#include <QString>
#include <optional>

enum class HostType { Tcp, Socket };
enum class SslMode { Preferred, Disabled, Required, VerifyCa, VerifyIdentity };

QString sslModeKey(SslMode mode);  // "PREFERRED", ...
std::optional<SslMode> sslModeFromKey(const QString &key);

struct SslConfig {
    SslMode mode = SslMode::Preferred;
    QString keyPath;
    QString certPath;
    QString caPath;
};

struct SshConfig {
    bool enabled = false;
    QString version = QStringLiteral("SSH 0.11");
    QString host;
    int port = 22;
    QString user;
    QString password;
    bool useKey = false;
    QString keyPath;  // empty: ssh falls back to ~/.ssh/config
};

struct ConnectionConfig {
    QString id;
    QString group;
    QString name;
    EnvLabel label = EnvLabel::Local;
    DbType dbType = DbType::MySql;
    HostType hostType = HostType::Tcp;
    QString host;        // Tcp
    int port = 3306;     // Tcp
    QString socketPath;  // Socket
    QString user;
    QString password;
    QString database;   // MySQL: the one selected first. PostgreSQL, SQL Server: the database connected to.
    QString filePath;   // SQLite: the database file
    SslConfig ssl;
    SshConfig ssh;

    QString effectiveHost() const { return host.isEmpty() ? QStringLiteral("127.0.0.1") : host; }
    static int defaultPort(DbType type)
    {
        switch (type) {
        case DbType::PostgreSql: return 5432;
        case DbType::SqlServer: return 1433;
        default: return 3306;
        }
    }

    QJsonObject toJson() const;
    // Returns nullopt when required fields are missing or malformed.
    static std::optional<ConnectionConfig> fromJson(const QJsonObject &json);
};
