#include "core/SecretStore.h"

namespace {

bool fail(QString *error, const QString &text)
{
    if (error)
        *error = text;
    return false;
}

} // namespace

bool SecretStore::probe(QString *)
{
    return true;
}

bool MemorySecretStore::probe(QString *error)
{
    return unavailable.isEmpty() || fail(error, unavailable);
}

bool MemorySecretStore::read(const QString &connectionId, ConnectionSecrets *secrets, QString *error)
{
    if (!unavailable.isEmpty())
        return fail(error, unavailable);
    ++reads;
    *secrets = m_values.value(connectionId);
    return true;
}

bool MemorySecretStore::write(const QString &connectionId, const ConnectionSecrets &secrets, QString *error)
{
    if (!unavailable.isEmpty())
        return fail(error, unavailable);
    if (writesUntilFailure == 0)
        return fail(error, QStringLiteral("write failed"));
    if (writesUntilFailure > 0)
        --writesUntilFailure;
    ++writes;
    if (secrets.isEmpty())
        m_values.remove(connectionId);
    else
        m_values.insert(connectionId, secrets);
    return true;
}

bool MemorySecretStore::remove(const QString &connectionId, QString *error)
{
    if (!unavailable.isEmpty())
        return fail(error, unavailable);
    if (failRemove)
        return fail(error, QStringLiteral("remove failed"));
    m_values.remove(connectionId);
    return true;
}
