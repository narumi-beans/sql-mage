#pragma once

#include "db/DbClient.h"

#include <memory>

// A database file, opened with the bundled SQLite library. There is no server: the
// connection never drops, and every statement runs in this process.
class SqliteClient : public DbClient {
public:
    SqliteClient();
    ~SqliteClient() override;

    DbType type() const override { return DbType::Sqlite; }
    bool connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind = nullptr) override;
    void close() override;
    bool isOpen() const override;
    bool isAlive() const override { return isOpen(); }

    using DbClient::query;
    QueryResult queryBytes(const QByteArray &sql, const Fetch &fetch = {}) override;

    quint64 connectionId() const override { return 0; }
    QString serverVersion() const override;
    QString tlsVersion() const override { return {}; }
    QString currentDatabase() override { return QStringLiteral("main"); }
    Canceller canceller() const override;

    static QString clientLibrary();

private:
    struct Handle;
    // Shared with the cancellers handed out, which interrupt it from other threads.
    std::shared_ptr<Handle> m_handle;
};
