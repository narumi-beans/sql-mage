#pragma once

#include "db/DbClient.h"

// Thin, synchronous wrapper over the MySQL C API.
class MySqlClient : public DbClient {
public:
    MySqlClient();
    ~MySqlClient() override;

    DbType type() const override { return DbType::MySql; }
    bool connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind = nullptr) override;
    void close() override;
    bool isOpen() const override { return m_handle != nullptr; }
    // Costs one poll() on the socket.
    bool isAlive() const override;

    using DbClient::query;
    QueryResult queryBytes(const QByteArray &sql, const Fetch &fetch = {}) override;

    quint64 connectionId() const override { return threadId(); }
    quint64 threadId() const;
    QString serverVersion() const override;  // "MySQL 8.4.3" / "MariaDB 10.11.6"
    QString tlsVersion() const override;
    Canceller canceller() const override;

    // The client library in use, e.g. "MariaDB Connector/C 3.4.11".
    static QString clientLibrary();

    // Opens a short-lived side connection and runs KILL QUERY <threadId>.
    static QString killQuery(const ConnectTarget &target, quint64 threadId);

private:
    void abandon(void *result);

    // MYSQL* — the struct tag differs between MySQL (MYSQL) and MariaDB (st_mysql),
    // so the header does not name it.
    void *m_handle = nullptr;
};
