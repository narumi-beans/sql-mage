#pragma once

#include "core/ConnectionConfig.h"

#include "core/SecretStore.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QStringList>
#include <functional>
#include <memory>

enum class SecretLocation { File, CredentialStore };

// Persists groups and connections as one JSON file.
// Passwords are kept apart from the configs: in the password fields of the same file (the
// default; the file is readable by its owner only) or in the OS credential store. secrets() is
// the one place that picks between the two; connections() and find() never carry passwords.
class ConnectionStore : public QObject {
    Q_OBJECT
public:
    explicit ConnectionStore(QString filePath, QObject *parent = nullptr);
    ~ConnectionStore() override;

    // Call before load(). `store` is not owned and must outlive this object.
    void setCredentialStore(SecretStore *store, SecretLocation location);
    SecretLocation secretLocation() const { return m_location; }

    QString filePath() const { return m_filePath; }
    static QString defaultFilePath();  // <AppConfigLocation>/connections.json

    bool load(QString *error = nullptr);
    bool save(QString *error = nullptr) const;

    const QList<ConnectionConfig> &connections() const { return m_connections; }
    // Explicit groups first (insertion order), then groups only referenced by connections.
    QStringList groups() const;
    std::optional<ConnectionConfig> find(const QString &id) const;
    // The stored config with both passwords filled in. Reads the credential store at most once
    // per connection and session, because every access can show an OS prompt.
    std::optional<ConnectionConfig> withSecrets(const QString &id, QString *error = nullptr) const;

    // Each mutation saves immediately and emits changed().
    // Stores config.password and config.ssh.password as given: pass a config from withSecrets()
    // or from the editor, never one from find(). Assigns an id when empty.
    bool upsert(ConnectionConfig config, QString *error = nullptr);
    bool rename(const QString &id, const QString &name, QString *error = nullptr);
    bool remove(const QString &id, QString *error = nullptr);
    bool addGroup(const QString &name, QString *error = nullptr);
    // Saves a copy (new id, "<name> (コピー)" or "(コピー N)") right after the original.
    std::optional<ConnectionConfig> duplicate(const QString &id, QString *error = nullptr);
    // Moves a connection into `group` (empty: no group), before `beforeId` or at the end of the group.
    bool moveConnection(const QString &id, const QString &group, const QString &beforeId, QString *error = nullptr);
    // Moves a group before `beforeGroup` or to the end. The "no group" entry cannot move.
    bool moveGroup(const QString &name, const QString &beforeGroup, QString *error = nullptr);
    // Renames a group and moves its connections. An empty oldName means "no group".
    bool renameGroup(const QString &oldName, const QString &newName, QString *error = nullptr);

    // Moves every password to `target`. Each one is written and read back there, then `persist`
    // runs (save the choice), and only then are the old copies deleted.
    // False with secretLocation() unchanged: nothing was deleted and nothing changed for the user.
    // False with secretLocation() == target: the passwords are in use from `target`, but an old
    // copy could not be deleted. Calling again with the same target retries just that.
    bool moveSecrets(SecretLocation target, const std::function<void()> &persist, QString *error = nullptr);
    // Password copies left in the file by an interrupted move to the credential store.
    bool hasLeftoverFileSecrets() const;

signals:
    void changed();

private:
    class FileSecrets;
    SecretStore &secrets(SecretLocation location) const;
    bool readSecrets(const QString &id, ConnectionSecrets *secrets, QString *error) const;

    QString m_filePath;
    std::unique_ptr<SecretStore> m_fileStore;
    SecretStore *m_credentialStore = nullptr;
    SecretLocation m_location = SecretLocation::File;
    QHash<QString, ConnectionSecrets> m_fileSecrets;  // the password fields of the file, by id
    mutable QHash<QString, ConnectionSecrets> m_secretCache;
    QStringList m_groups;
    QList<ConnectionConfig> m_connections;
};
