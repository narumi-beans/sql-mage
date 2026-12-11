#pragma once

#include <QHash>
#include <QString>

// Both passwords of one connection. Stored as one entry so that opening a connection
// touches the OS credential store once (each access may show an OS prompt).
struct ConnectionSecrets {
    QString db;
    QString ssh;

    bool isEmpty() const { return db.isEmpty() && ssh.isEmpty(); }
    bool operator==(const ConnectionSecrets &o) const { return db == o.db && ssh == o.ssh; }
    bool operator!=(const ConnectionSecrets &o) const { return !(*this == o); }
};

// Where the passwords of the saved connections are kept. Implementations: the password fields
// of connections.json (inside ConnectionStore), the OS credential store (KeychainSecretStore)
// and MemorySecretStore for tests.
class SecretStore {
public:
    virtual ~SecretStore() = default;
    // False with a reason when the store cannot be used at all (no Secret Service, access denied).
    virtual bool probe(QString *error);
    // Missing entry: returns true with empty secrets.
    virtual bool read(const QString &connectionId, ConnectionSecrets *secrets, QString *error) = 0;
    // Empty secrets remove the entry.
    virtual bool write(const QString &connectionId, const ConnectionSecrets &secrets, QString *error) = 0;
    virtual bool remove(const QString &connectionId, QString *error) = 0;
};

// Test double. The public fields inject the failures a real credential store can produce.
class MemorySecretStore : public SecretStore {
public:
    bool probe(QString *error) override;
    bool read(const QString &connectionId, ConnectionSecrets *secrets, QString *error) override;
    bool write(const QString &connectionId, const ConnectionSecrets &secrets, QString *error) override;
    bool remove(const QString &connectionId, QString *error) override;

    int size() const { return int(m_values.size()); }
    ConnectionSecrets value(const QString &connectionId) const { return m_values.value(connectionId); }

    QString unavailable;          // non-empty: every call fails with this text
    int writesUntilFailure = -1;  // >= 0: that many writes succeed, the following ones fail
    bool failRemove = false;
    int reads = 0;
    int writes = 0;

private:
    QHash<QString, ConnectionSecrets> m_values;
};
