#pragma once

#include "core/SecretStore.h"

// OS credential store via QtKeychain (macOS Keychain, Windows Credential Manager,
// Secret Service / KWallet on Linux). Each call blocks on a local event loop.
//
// One entry per connection, keyed by the connection id, holding {"db": ..., "ssh": ...}.
class KeychainSecretStore : public SecretStore {
public:
    explicit KeychainSecretStore(QString service = QStringLiteral("MAGE"));

    // Writes, reads back and deletes a throwaway entry.
    bool probe(QString *error) override;
    bool read(const QString &connectionId, ConnectionSecrets *secrets, QString *error) override;
    bool write(const QString &connectionId, const ConnectionSecrets &secrets, QString *error) override;
    bool remove(const QString &connectionId, QString *error) override;

private:
    QString m_service;
};
