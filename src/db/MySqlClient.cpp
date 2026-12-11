#include "db/MySqlClient.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <mutex>
#include <errmsg.h>
#include <mysql.h>

#ifdef Q_OS_WIN
#include <winsock2.h>
#else
#include <poll.h>
#endif

namespace {

std::once_flag g_libraryInit;

constexpr int kDrainBeforeKillMs = 20;
constexpr unsigned int kErrBadDatabase = 1049;   // ER_BAD_DB_ERROR
constexpr unsigned int kErrEmptyQuery = 1065;    // ER_EMPTY_QUERY
constexpr unsigned int kErrBadField = 1054;      // ER_BAD_FIELD_ERROR

MYSQL *handle(void *h)
{
    return static_cast<MYSQL *>(h);
}

void ensureLibrary()
{
    std::call_once(g_libraryInit, [] { mysql_library_init(0, nullptr, nullptr); });
}

QByteArray utf8OrNull(const QString &s)
{
    return s.toUtf8();
}

#if defined(MARIADB_BASE_VERSION) || defined(MARIADB_PACKAGE_VERSION)

// MariaDB Connector/C has no MYSQL_OPT_SSL_MODE. It has two switches, "use TLS"
// (MYSQL_OPT_SSL_ENFORCE) and "verify the peer" (MYSQL_OPT_SSL_VERIFY_SERVER_CERT), and
// its verification always covers the validity period and the chain of trust, plus the
// host name unless the target is a loopback address. There is no "chain only" check, so:
//
//   Disabled        no TLS.
//   Preferred       TLS when the server offers it, no verification, plaintext otherwise.
//   Required        TLS or fail before any credential is sent; the certificate is not checked.
//   VerifyCa        chain + validity period + host name. Stricter than MySQL's VERIFY_CA:
//                   the library cannot skip the host name for a remote host. On a loopback
//                   target (which includes SSH tunnels) the host name is not checked and
//                   the chain is only checked against an explicit CA file, so one is required.
//   VerifyIdentity  the same check. Refused on a loopback target, where the library
//                   never compares the host name.
struct TlsPolicy {
    bool encrypt;
    bool verify;
    bool acceptAnyCertificate;  // verify is on only to make a server without TLS an error
};

TlsPolicy tlsPolicy(SslMode mode)
{
    switch (mode) {
    case SslMode::Disabled: return {false, false, false};
    case SslMode::Preferred: return {true, false, false};
    case SslMode::Required: return {true, true, true};
    case SslMode::VerifyCa:
    case SslMode::VerifyIdentity: return {true, true, false};
    }
    return {true, true, false};
}

// The verification callback gets no user data; the handle being connected on this thread.
thread_local MYSQL *t_connecting = nullptr;

int acceptAnyCertificate(void *, unsigned int)
{
    // The TLS backend records trust failures during the handshake and the authentication
    // code refuses to continue while any are set.
    if (t_connecting)
        t_connecting->net.tls_verify_status = MARIADB_TLS_VERIFY_OK;
    return 0;
}

// Mirrors is_local_connection() in Connector/C's plugins/auth/my_auth.c.
bool isLoopbackTarget(const ConnectTarget &t)
{
    if (t.hostType == HostType::Socket)
        return false;
    static const char *const names[] = {
#ifdef Q_OS_WIN
        "localhost",
#endif
        "127.0.0.1", "::1"};
    for (const char *name : names)
        if (t.host == QLatin1String(name))
            return true;
    return t.host.isEmpty();
}

QString applySsl(MYSQL *m, const ConnectTarget &t)
{
    const SslConfig &ssl = t.ssl;
    const TlsPolicy policy = tlsPolicy(ssl.mode);
    if (policy.verify && !policy.acceptAnyCertificate && isLoopbackTarget(t)) {
        if (ssl.mode == SslMode::VerifyIdentity)
            return QCoreApplication::translate(
                "MySqlClient", "VERIFY_IDENTITY は 127.0.0.1 や SSH トンネル経由の接続ではホスト名を照合できません。"
                               "VERIFY_CA と CA 証明書を指定してください。");
        if (ssl.caPath.isEmpty())
            return QCoreApplication::translate(
                "MySqlClient", "127.0.0.1 や SSH トンネル経由の接続で VERIFY_CA を使うには CA 証明書の指定が必要です。");
    }
    // Any certificate path switches TLS on inside the library, even for Disabled.
    if (policy.encrypt) {
        const QByteArray key = ssl.keyPath.toUtf8();
        const QByteArray cert = ssl.certPath.toUtf8();
        const QByteArray ca = ssl.caPath.toUtf8();
        if (!key.isEmpty())
            mysql_options(m, MYSQL_OPT_SSL_KEY, key.constData());
        if (!cert.isEmpty())
            mysql_options(m, MYSQL_OPT_SSL_CERT, cert.constData());
        // A CA file makes the handshake itself fail on an untrusted chain, which
        // Preferred and Required must tolerate.
        if (!ca.isEmpty() && policy.verify && !policy.acceptAnyCertificate)
            mysql_options(m, MYSQL_OPT_SSL_CA, ca.constData());
    }
    my_bool encrypt = policy.encrypt;
    my_bool verify = policy.verify;
    mysql_options(m, MYSQL_OPT_SSL_ENFORCE, &encrypt);
    mysql_options(m, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &verify);
    if (policy.acceptAnyCertificate)
        mysql_options(m, MARIADB_OPT_TLS_VERIFICATION_CALLBACK, reinterpret_cast<void *>(&acceptAnyCertificate));
    return {};
}

#else

QString applySsl(MYSQL *m, const ConnectTarget &t)
{
    const SslConfig &ssl = t.ssl;
    const QByteArray key = ssl.keyPath.toUtf8();
    const QByteArray cert = ssl.certPath.toUtf8();
    const QByteArray ca = ssl.caPath.toUtf8();
    if (!key.isEmpty())
        mysql_options(m, MYSQL_OPT_SSL_KEY, key.constData());
    if (!cert.isEmpty())
        mysql_options(m, MYSQL_OPT_SSL_CERT, cert.constData());
    if (!ca.isEmpty())
        mysql_options(m, MYSQL_OPT_SSL_CA, ca.constData());
    unsigned int mode = SSL_MODE_PREFERRED;
    switch (ssl.mode) {
    case SslMode::Preferred: mode = SSL_MODE_PREFERRED; break;
    case SslMode::Disabled: mode = SSL_MODE_DISABLED; break;
    case SslMode::Required: mode = SSL_MODE_REQUIRED; break;
    case SslMode::VerifyCa: mode = SSL_MODE_VERIFY_CA; break;
    case SslMode::VerifyIdentity: mode = SSL_MODE_VERIFY_IDENTITY; break;
    }
    mysql_options(m, MYSQL_OPT_SSL_MODE, &mode);
    return {};
}

#endif

MYSQL *openHandle(const ConnectTarget &t, QString *error, unsigned int *errorCode = nullptr)
{
    ensureLibrary();
    MYSQL *m = mysql_init(nullptr);
    if (!m) {
        if (error)
            *error = QStringLiteral("mysql_init failed");
        return nullptr;
    }
    unsigned int timeout = 10;
    mysql_options(m, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
    mysql_options(m, MYSQL_SET_CHARSET_NAME, "utf8mb4");
    // Without this the client library turns the host name "localhost" into the Unix socket.
    unsigned int protocol = t.hostType == HostType::Socket ? MYSQL_PROTOCOL_SOCKET : MYSQL_PROTOCOL_TCP;
    mysql_options(m, MYSQL_OPT_PROTOCOL, &protocol);
    const QString sslError = applySsl(m, t);
    if (!sslError.isEmpty()) {
        if (error)
            *error = sslError;
        mysql_close(m);
        return nullptr;
    }

    const QByteArray user = utf8OrNull(t.user);
    const QByteArray password = utf8OrNull(t.password);
    const QByteArray database = utf8OrNull(t.database);
    const bool socket = t.hostType == HostType::Socket;
    const QByteArray host = socket ? QByteArray("localhost") : t.effectiveHost().toUtf8();
    const QByteArray socketPath = t.socketPath.toUtf8();

#if defined(MARIADB_BASE_VERSION) || defined(MARIADB_PACKAGE_VERSION)
    t_connecting = m;
#endif
    MYSQL *connected = mysql_real_connect(m, host.constData(), user.constData(), password.constData(),
                                          database.isEmpty() ? nullptr : database.constData(),
                                          socket ? 0 : static_cast<unsigned int>(t.port),
                                          socket ? socketPath.constData() : nullptr, 0);
#if defined(MARIADB_BASE_VERSION) || defined(MARIADB_PACKAGE_VERSION)
    t_connecting = nullptr;
#endif
    if (!connected) {
        if (error)
            *error = QString::fromUtf8(mysql_error(m));
        if (errorCode)
            *errorCode = mysql_errno(m);
        mysql_close(m);
        return nullptr;
    }
    // MySQL 8 caches table statistics for a day; the row estimate shown must follow TRUNCATE and bulk changes.
    // Servers without the variable refuse the statement, which does no harm.
    mysql_query(connected, "SET SESSION information_schema_stats_expiry = 0");
    // SqlText::literal escapes with backslashes. A server whose sql_mode has NO_BACKSLASH_ESCAPES would
    // read a value ending in a backslash as the end of the string and let stored data inject SQL.
    mysql_query(connected, "SET SESSION sql_mode = REPLACE(@@SESSION.sql_mode, 'NO_BACKSLASH_ESCAPES', '')");
    return m;
}

bool isNumericType(enum_field_types t)
{
    switch (t) {
    case MYSQL_TYPE_DECIMAL: case MYSQL_TYPE_NEWDECIMAL: case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT:
    case MYSQL_TYPE_LONG: case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE: case MYSQL_TYPE_LONGLONG:
    case MYSQL_TYPE_INT24: case MYSQL_TYPE_YEAR:
        return true;
    default:
        return false;
    }
}

bool isBinaryType(const MYSQL_FIELD &f)
{
    // BIT values are raw bytes whatever charset the server reports for them.
    if (f.type == MYSQL_TYPE_BIT)
        return true;
    if (f.charsetnr != 63)
        return false;
    switch (f.type) {
    case MYSQL_TYPE_TINY_BLOB: case MYSQL_TYPE_MEDIUM_BLOB: case MYSQL_TYPE_LONG_BLOB: case MYSQL_TYPE_BLOB:
    case MYSQL_TYPE_STRING: case MYSQL_TYPE_VAR_STRING: case MYSQL_TYPE_VARCHAR: case MYSQL_TYPE_GEOMETRY:
        return true;
    default:
        return false;
    }
}

} // namespace

MySqlClient::MySqlClient() = default;

MySqlClient::~MySqlClient()
{
    close();
}

bool MySqlClient::connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind)
{
    close();
    m_target = target;
    unsigned int code = 0;
    m_handle = openHandle(target, error, &code);
    if (errorKind)
        *errorKind = code == kErrBadDatabase ? ErrorKind::UnknownDatabase : ErrorKind::Other;
    return m_handle != nullptr;
}

QString MySqlClient::tlsVersion() const
{
    if (!handle(m_handle))
        return {};
    const char *cipher = mysql_get_ssl_cipher(handle(m_handle));
    if (!cipher)
        return {};
    // The protocol version is only reported as a status variable.
    MYSQL *m = handle(m_handle);
    if (mysql_query(m, "SHOW SESSION STATUS LIKE 'Ssl_version'") != 0)
        return {};
    QString version;
    if (MYSQL_RES *res = mysql_store_result(m)) {
        if (MYSQL_ROW row = mysql_fetch_row(res))
            version = QString::fromUtf8(row[1]);
        mysql_free_result(res);
    }
    return version;
}

Canceller MySqlClient::canceller() const
{
    return [target = m_target, id = threadId()] { return id ? killQuery(target, id) : QString(); };
}

bool MySqlClient::isAlive() const
{
    if (!handle(m_handle))
        return false;
    const auto fd = mysql_get_socket(handle(m_handle));
    if (qintptr(fd) < 0)
        return false;
    // The protocol is strictly request/response, so between statements nothing is in
    // flight. A readable socket then means EOF, a reset, or the error packet a server
    // sends just before it drops an idle or killed connection.
#ifdef Q_OS_WIN
    WSAPOLLFD p{SOCKET(fd), POLLRDNORM, 0};
    return WSAPoll(&p, 1, 0) == 0;
#else
    pollfd p{int(fd), POLLIN, 0};
    return ::poll(&p, 1, 0) == 0;
#endif
}

void MySqlClient::close()
{
    if (handle(m_handle)) {
        mysql_close(handle(m_handle));
        m_handle = nullptr;
    }
}

QueryResult MySqlClient::queryBytes(const QByteArray &bytes, const Fetch &fetch)
{
    QueryResult result;
    if (!isAlive()) {
        close();
        result.error = QStringLiteral("Lost connection to server");
        result.errorCode = CR_SERVER_GONE_ERROR;
        result.delivery = Delivery::NotSent;
        return result;
    }
    QElapsedTimer timer;
    timer.start();
    const auto fail = [&] {
        result.error = QString::fromUtf8(mysql_error(handle(m_handle)));
        result.errorCode = mysql_errno(handle(m_handle));
        if (result.errorCode == kErrBadField)
            result.errorKind = ErrorKind::UnknownColumn;
        else if (result.errorCode == kErrBadDatabase)
            result.errorKind = ErrorKind::UnknownDatabase;
        else if (result.errorCode == kErrEmptyQuery)
            result.errorKind = ErrorKind::EmptyQuery;
        result.elapsedMs = timer.elapsed();
        // The library closes its socket on any broken read or write. A failed write is
        // reported as CR_SERVER_GONE_ERROR: the command never left complete, so the
        // server cannot have run it. Everything else happened after it was sent.
        if (qintptr(mysql_get_socket(handle(m_handle))) < 0) {
            result.delivery = result.errorCode == CR_SERVER_GONE_ERROR ? Delivery::NotSent : Delivery::Unknown;
            close();
        }
        return result;
    };
    if (mysql_real_query(handle(m_handle), bytes.constData(), static_cast<unsigned long>(bytes.size())) != 0)
        return fail();
    MYSQL_RES *res = mysql_use_result(handle(m_handle));
    if (!res) {
        if (mysql_field_count(handle(m_handle)) != 0)
            return fail();
        result.affectedRows = mysql_affected_rows(handle(m_handle));
        result.elapsedMs = timer.elapsed();
        return result;
    }
    result.hasResultSet = true;
    const unsigned int fieldCount = mysql_num_fields(res);
    MYSQL_FIELD *fields = mysql_fetch_fields(res);
    for (unsigned int i = 0; i < fieldCount; ++i) {
        const MYSQL_FIELD &f = fields[i];
        ColumnInfo col;
        col.name = QString::fromUtf8(f.name, int(f.name_length));
        col.table = QString::fromUtf8(f.org_table, int(f.org_table_length));
        col.numeric = isNumericType(f.type);
        col.binary = isBinaryType(f);
        col.primaryKey = (f.flags & PRI_KEY_FLAG) != 0;
        col.notNull = (f.flags & NOT_NULL_FLAG) != 0;
        col.autoIncrement = (f.flags & AUTO_INCREMENT_FLAG) != 0;
        result.columns << col;
    }
    bool more = true;  // the server may still have rows for this result set
    while (true) {
        MYSQL_ROW row = mysql_fetch_row(res);
        if (!row) {
            more = false;
            break;
        }
        if (fetch.atLimit(result))
            break;
        const unsigned long *lengths = mysql_fetch_lengths(res);
        Row r;
        r.reserve(int(fieldCount));
        for (unsigned int i = 0; i < fieldCount; ++i) {
            if (!row[i])
                r << QVariant();
            else if (result.columns[int(i)].binary)
                r << QVariant(QByteArray(row[i], int(lengths[i])));
            else
                r << QVariant(QString::fromUtf8(row[i], int(lengths[i])));
        }
        if (!fetch.take(result, std::move(r)))
            break;
    }
    if (more) {
        abandon(res);
    } else {
        // A streamed result reports a mid-stream failure (lost connection, killed query) here.
        if (mysql_errno(handle(m_handle)) != 0) {
            result.error = QString::fromUtf8(mysql_error(handle(m_handle)));
            result.errorCode = mysql_errno(handle(m_handle));
            result.elapsedMs = timer.elapsed();
            mysql_free_result(res);
            if (qintptr(mysql_get_socket(handle(m_handle))) < 0) {
                result.delivery = Delivery::Unknown;
                close();
            }
            return result;
        }
        mysql_free_result(res);
    }
    // Drain any extra result sets (e.g. CALL) so the connection stays usable.
    while (handle(m_handle) && mysql_more_results(handle(m_handle)) && mysql_next_result(handle(m_handle)) == 0)
        if (MYSQL_RES *extra = mysql_use_result(handle(m_handle)))
            mysql_free_result(extra);
    result.elapsedMs = timer.elapsed();
    return result;
}

// Ends a result set that will not be read to its end, leaving the connection ready
// for the next statement.
void MySqlClient::abandon(void *result)
{
    MYSQL_RES *res = static_cast<MYSQL_RES *>(result);
    // The protocol has no "stop sending": the rest has to be read, or the statement
    // killed from a second connection. Reading out two million rows took about 3 s on
    // loopback and grows with the network; killing took 30-40 ms. A result that ends
    // within a few milliseconds is still cheaper to read out than to kill.
    QElapsedTimer budget;
    budget.start();
    bool ended = false;
    for (int n = 0; !ended && (n % 256 != 0 || budget.elapsed() < kDrainBeforeKillMs); ++n)
        ended = mysql_fetch_row(res) == nullptr;
    if (ended) {
        mysql_free_result(res);
        return;
    }
    killQuery(m_target, threadId());
    mysql_free_result(res);  // reads what was already on its way
    // A KILL QUERY that reaches the server after the statement ended stays pending and
    // would hit the next statement instead; this one takes it.
    if (mysql_real_query(handle(m_handle), "DO 0", 4) == 0) {
        if (MYSQL_RES *none = mysql_use_result(handle(m_handle)))
            mysql_free_result(none);
    }
}

quint64 MySqlClient::threadId() const
{
    return handle(m_handle) ? mysql_thread_id(handle(m_handle)) : 0;
}

QString MySqlClient::clientLibrary()
{
#if defined(MARIADB_BASE_VERSION) || defined(MARIADB_PACKAGE_VERSION)
    const QLatin1String name("MariaDB Connector/C");
#else
    const QLatin1String name("libmysqlclient");
#endif
    return QStringLiteral("%1 %2").arg(name, QString::fromLatin1(mysql_get_client_info()));
}

QString MySqlClient::serverVersion() const
{
    if (!handle(m_handle))
        return {};
    const QString info = QString::fromUtf8(mysql_get_server_info(handle(m_handle)));
    const int mariaIdx = info.indexOf(QLatin1String("MariaDB"), 0, Qt::CaseInsensitive);
    if (mariaIdx >= 0) {
        QString v = info.left(mariaIdx);
        if (v.startsWith(QLatin1String("5.5.5-")))
            v = v.mid(6);
        while (v.endsWith('-'))
            v.chop(1);
        return QStringLiteral("MariaDB ") + v;
    }
    return QStringLiteral("MySQL ") + info.section('-', 0, 0);
}

QString MySqlClient::killQuery(const ConnectTarget &target, quint64 threadId)
{
    QString error;
    MYSQL *m = openHandle(target, &error);
    if (!m)
        return error;
    const QByteArray sql = "KILL QUERY " + QByteArray::number(threadId);
    if (mysql_real_query(m, sql.constData(), static_cast<unsigned long>(sql.size())) != 0)
        error = QString::fromUtf8(mysql_error(m));
    mysql_close(m);
    return error;
}
