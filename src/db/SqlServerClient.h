#pragma once

#include "db/DbClient.h"

#include <QElapsedTimer>
#include <atomic>
#include <memory>

// Microsoft SQL Server (and Azure SQL) through FreeTDS's DB-Library, loaded as a shared library
// so that its LGPL stays a library MAGE links against. The connection is to one database; the
// level MAGE calls "database" is its schemas, as for PostgreSQL.
//
// Cancelling kills the session from a second connection: DB-Library cannot be interrupted from
// another thread, and a statement stopped that way takes the connection's transaction with it.
class SqlServerClient : public DbClient {
public:
    SqlServerClient();
    ~SqlServerClient() override;

    DbType type() const override { return DbType::SqlServer; }
    bool connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind = nullptr) override;
    void close() override;
    bool isOpen() const override;
    bool isAlive() const override;

    using DbClient::query;
    QueryResult queryBytes(const QByteArray &sql, const Fetch &fetch = {}) override;

    quint64 connectionId() const override { return m_spid; }
    QString serverVersion() const override { return m_version; }
    QString tlsVersion() const override { return m_encrypted ? QStringLiteral("TLS") : QString(); }
    QString connectedDatabase() const override;
    Canceller canceller() const override;

    static QString clientLibrary();

private:
    struct Handle;
    // The statement a connection that has been idle may have lost it to: see queryBytes().
    bool probe();
    std::unique_ptr<Handle> m_handle;
    // False once the connection is closed, so that a late cancel does not kill a session that reused the id.
    std::shared_ptr<std::atomic<bool>> m_live = std::make_shared<std::atomic<bool>>(false);
    quint64 m_spid = 0;
    QString m_version;
    QString m_database;
    bool m_encrypted = false;
    QElapsedTimer m_idle;
};
