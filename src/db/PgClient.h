#pragma once

#include "db/DbClient.h"

#include <QByteArray>
#include <QHash>
#include <memory>

class QIODevice;
class QLocalSocket;
class QSslSocket;

// PostgreSQL over its frontend/backend protocol 3.0, written on Qt Network so that no client
// library has to be shipped. Supports SCRAM-SHA-256, MD5 and clear-text passwords, TLS, and
// cancel requests.
//
// Statements go through the extended query protocol. Its portals hand out rows in batches,
// so a row limit or an export that stops early ends the statement without cancelling it,
// also inside a transaction. A text with several statements, which the extended protocol
// refuses, falls back to a simple query.
class PgClient : public DbClient {
public:
    PgClient();
    ~PgClient() override;

    DbType type() const override { return DbType::PostgreSql; }
    bool connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind = nullptr) override;
    void close() override;
    bool isOpen() const override { return m_device != nullptr; }
    bool isAlive() const override;

    using DbClient::query;
    QueryResult queryBytes(const QByteArray &sql, const Fetch &fetch = {}) override;

    quint64 connectionId() const override { return m_pid; }
    QString serverVersion() const override;
    QString tlsVersion() const override;
    // The server takes the user's name when the startup message names no database.
    QString connectedDatabase() const override { return m_target.database.isEmpty() ? m_target.user : m_target.database; }
    Canceller canceller() const override;

    static QString clientLibrary();

    // A backend message: its type byte and its body (without the length).
    struct Message {
        char type = 0;
        QByteArray body;
    };

private:
    struct Column {
        quint32 tableOid = 0;
        int attnum = 0;
        quint32 typeOid = 0;
    };
    struct TableMeta {
        QString name;
        QHash<int, quint8> flags;  // attnum -> ColumnFlag bits
    };

    bool openSocket(const ConnectTarget &target, QString *error);
    bool negotiateTls(const ConnectTarget &target, QString *error);
    bool authenticate(const ConnectTarget &target, QString *error, ErrorKind *errorKind);
    bool send(const QByteArray &bytes) const;
    bool sendMessage(char type, const QByteArray &body) const;
    bool readMessage(Message *message) const;
    bool takeMessage(Message *message) const;  // from what was received already; false if incomplete
    void receive() const;
    // Reads leftover asynchronous messages between statements. False when one of them says
    // the server is closing the connection.
    bool drainUnsolicited() const;
    // Messages any exchange may carry: ParameterStatus is noted, a COPY FROM STDIN refused.
    // False for every other type.
    bool handleCommon(const Message &m);
    void noteReady(const Message &m);  // ReadyForQuery: the transaction status
    QueryResult extendedQuery(const QByteArray &sql, const Fetch &fetch, bool *multipleStatements);
    // describeTables == false leaves the columns without table names and key flags: the
    // catalog lookup that finds them runs through here, and must not look itself up.
    QueryResult simpleQuery(const QByteArray &sql, const Fetch &fetch, bool describeTables = true);
    void lost(QueryResult *result, Delivery delivery);
    void describeColumns(QueryResult *result, const QByteArray &body, QList<Column> *columns);
    Row decodeRow(const QByteArray &body, const QList<Column> &columns) const;
    void fillTableMeta(QueryResult *result, const QList<Column> &columns);

    // Exactly one of these is set while connected; m_device points to it.
    std::unique_ptr<QSslSocket> m_tcp;
    std::unique_ptr<QLocalSocket> m_local;
    QIODevice *m_device = nullptr;
    mutable QByteArray m_buffer;  // received; parsed up to m_read
    mutable qsizetype m_read = 0;
    mutable bool m_closing = false;  // the server announced the end of the connection

    QHash<QByteArray, QString> m_parameters;  // ParameterStatus
    quint32 m_pid = 0;
    quint32 m_secret = 0;
    char m_transaction = 'I';  // ReadyForQuery status: I idle, T in a transaction, E failed transaction
    QHash<quint32, TableMeta> m_tables;  // by pg_class oid
};
