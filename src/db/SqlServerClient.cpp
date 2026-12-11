#include "db/SqlServerClient.h"

#include "core/SqlDialect.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTemporaryFile>
#include <cstring>

#ifdef MAGE_HAVE_SQLSERVER
#include <sybfront.h>
#include <sybdb.h>
#include <mutex>
#endif

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(SqlServerClient)
};

constexpr int kErrInvalidColumn = 207;
constexpr int kErrCannotOpenDatabase = 4060;
constexpr int kIdleProbeMs = 5000;

#ifdef MAGE_HAVE_SQLSERVER

// What the DB-Library callbacks saw during one call. They are process-wide, so each thread
// points them at its own sink while it is inside the library.
struct Sink {
    QString serverError;  // the first server message of severity 11 or more
    int serverNumber = 0;
    QString libraryError;  // DB-Library's own complaint (connection lost, timeout)
    int libraryNumber = 0;
    bool writeFailed = false;
    bool fatal = false;  // severity 20 and up: the server has ended the session
};
thread_local Sink *t_sink = nullptr;

constexpr int kErrWrite = 20006;       // SYBEWRIT
constexpr int kErrServerMessage = 20018;  // SYBESMSG: only says "see the server's message"

int onError(DBPROCESS *, int, int dberr, int oserr, char *dberrstr, char *oserrstr)
{
    if (t_sink && dberr != kErrServerMessage) {
        QString text = QString::fromUtf8(dberrstr);
        if (oserr != 0 && oserrstr && *oserrstr)
            text += QStringLiteral(" (%1)").arg(QString::fromUtf8(oserrstr));
        if (t_sink->libraryError.isEmpty()) {
            t_sink->libraryError = text;
            t_sink->libraryNumber = dberr;
        }
        if (dberr == kErrWrite)
            t_sink->writeFailed = true;
    }
    return INT_CANCEL;
}

int onMessage(DBPROCESS *, DBINT number, int, int severity, char *text, char *, char *, int)
{
    if (t_sink && severity > 10 && t_sink->serverError.isEmpty()) {
        t_sink->serverError = QString::fromUtf8(text).trimmed();
        t_sink->serverNumber = int(number);
    }
    // 596: the session was killed while the statement ran; the server answers, then hangs up.
    if (t_sink && (severity >= 20 || number == 596))
        t_sink->fatal = true;
    return 0;
}

void initLibrary()
{
    static std::once_flag once;
    std::call_once(once, [] {
        dbinit();
        dberrhandle(onError);
        dbmsghandle(onMessage);
        dbsetlogintime(15);
    });
}

// DBDATEREC2 has the Sybase layout here: the library is built without MSDBLIB.

// RAII for the sink of the calling thread.
struct SinkScope {
    explicit SinkScope(Sink *s) { t_sink = s; }
    ~SinkScope() { t_sink = nullptr; }
};

// FreeTDS's configuration is read from freetds.conf by each login; a certificate file for the
// verifying modes can only be given there, so it is written to a file of its own for the
// duration of the connect, one connect at a time.
QMutex g_loginMutex;

QString fractional(int nanoseconds, int digits)
{
    if (digits <= 0)
        return {};
    return QLatin1Char('.') + QString::number(nanoseconds).rightJustified(9, QLatin1Char('0')).left(digits);
}

QString dateText(const DBDATEREC2 &d)
{
    return QStringLiteral("%1-%2-%3").arg(d.dateyear, 4, 10, QLatin1Char('0')).arg(d.datemonth + 1, 2, 10, QLatin1Char('0')).arg(d.datedmonth, 2, 10, QLatin1Char('0'));
}

QString timeText(const DBDATEREC2 &d, int digits)
{
    return QStringLiteral("%1:%2:%3").arg(d.datehour, 2, 10, QLatin1Char('0')).arg(d.dateminute, 2, 10, QLatin1Char('0')).arg(d.datesecond, 2, 10, QLatin1Char('0'))
           + fractional(d.datensecond, digits);
}

bool isNumericType(int type)
{
    switch (type) {
    case SYBINT1: case SYBINT2: case SYBINT4: case SYBINT8: case SYBINTN:
    case SYBFLT8: case SYBFLTN: case SYBREAL: case SYBDECIMAL: case SYBNUMERIC:
    case SYBMONEY: case SYBMONEY4: case SYBMONEYN: case SYBBIT: case SYBBITN:
    case 64: case 65: case 66: case 67: case 68:  // unsigned integers
        return true;
    default:
        return false;
    }
}

bool isBinaryType(int type)
{
    return type == SYBBINARY || type == SYBVARBINARY || type == SYBIMAGE || type == 225 /* long binary */ || type == 240 /* UDT */;
}

bool isTextType(int type)
{
    return type == SYBCHAR || type == SYBVARCHAR || type == SYBTEXT || type == SYBNVARCHAR || type == SYBNTEXT
           || type == 241 /* XML */;
}

bool isDateType(int type)
{
    return type == SYBDATETIME || type == SYBDATETIME4 || type == SYBDATETIMN || type == SYBMSDATE || type == SYBMSTIME
           || type == SYBMSDATETIME2 || type == SYBMSDATETIMEOFFSET || type == SYBDATE || type == SYBTIME;
}

QVariant cellOf(DBPROCESS *proc, int column, int type, int scale)
{
    const BYTE *data = dbdata(proc, column);
    const DBINT length = dbdatlen(proc, column);
    if (!data)
        return {};
    if (isBinaryType(type))
        return QByteArray(reinterpret_cast<const char *>(data), length);
    if (isTextType(type))
        return QString::fromUtf8(reinterpret_cast<const char *>(data), length);
    if (isDateType(type)) {
        DBDATEREC2 d;
        if (dbanydatecrack(proc, &d, type, data) != SUCCEED)
            return {};
        switch (type) {
        case SYBMSDATE:
        case SYBDATE:
            return dateText(d);
        case SYBMSTIME:
        case SYBTIME:
            return timeText(d, scale);
        case SYBDATETIME:
            return dateText(d) + QLatin1Char(' ') + timeText(d, 3);
        case SYBDATETIME4:
            return dateText(d) + QLatin1Char(' ') + timeText(d, 0);
        case SYBMSDATETIMEOFFSET: {
            const int minutes = qAbs(d.datetzone);
            return dateText(d) + QLatin1Char(' ') + timeText(d, scale)
                   + QStringLiteral(" %1%2:%3").arg(d.datetzone < 0 ? '-' : '+').arg(minutes / 60, 2, 10, QLatin1Char('0')).arg(minutes % 60, 2, 10, QLatin1Char('0'));
        }
        default:
            return dateText(d) + QLatin1Char(' ') + timeText(d, scale);
        }
    }
    if ((type == SYBFLT8 || type == SYBFLTN || type == SYBREAL) && (length == 8 || length == 4)) {
        // The library prints 17 digits; the shortest text that reads back as the same number is the one to show.
        if (length == 8) {
            double v;
            memcpy(&v, data, sizeof v);
            return QString::number(v, 'g', QLocale::FloatingPointShortest);
        }
        float v;
        memcpy(&v, data, sizeof v);
        return QString::number(v, 'g', QLocale::FloatingPointShortest);
    }
    char buffer[256];
    const DBINT written = dbconvert(proc, type, data, length, SYBCHAR, reinterpret_cast<BYTE *>(buffer), sizeof buffer - 1);
    if (written < 0)
        return {};
    return QString::fromUtf8(buffer, written).trimmed();
}

#endif  // MAGE_HAVE_SQLSERVER

} // namespace

struct SqlServerClient::Handle {
#ifdef MAGE_HAVE_SQLSERVER
    DBPROCESS *proc = nullptr;
#endif
};

SqlServerClient::SqlServerClient() : m_handle(std::make_unique<Handle>()) {}

SqlServerClient::~SqlServerClient()
{
    close();
}

QString SqlServerClient::clientLibrary()
{
#ifdef MAGE_HAVE_SQLSERVER
    return QStringLiteral("FreeTDS ") + QString::fromLatin1(dbversion()).remove(QStringLiteral("DB-Library version ")).section(QLatin1Char(' '), 0, 0);
#else
    return {};
#endif
}

#ifndef MAGE_HAVE_SQLSERVER

bool SqlServerClient::connect(const ConnectTarget &, QString *error, ErrorKind *)
{
    if (error)
        *error = Text::tr("このビルドは SQL Server に対応していません。");
    return false;
}
void SqlServerClient::close() {}
QString SqlServerClient::connectedDatabase() const { return {}; }
bool SqlServerClient::isOpen() const { return false; }
bool SqlServerClient::isAlive() const { return false; }
bool SqlServerClient::probe() { return false; }
Canceller SqlServerClient::canceller() const { return [] { return QString(); }; }
QueryResult SqlServerClient::queryBytes(const QByteArray &, const Fetch &)
{
    QueryResult result;
    result.error = Text::tr("このビルドは SQL Server に対応していません。");
    result.delivery = Delivery::NotSent;
    return result;
}

#else

bool SqlServerClient::connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind)
{
    close();
    m_target = target;
    initLibrary();
    if (errorKind)
        *errorKind = ErrorKind::Other;
    const auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    const SslMode mode = target.ssl.mode;
    Sink sink;
    SinkScope scope(&sink);

    LOGINREC *login = dblogin();
    if (!login)
        return fail(Text::tr("ログイン情報を作成できません。"));
    const QByteArray user = target.user.toUtf8();
    const QByteArray password = target.password.toUtf8();
    const QByteArray database = target.database.toUtf8();
    DBSETLUSER(login, user.constData());
    DBSETLPWD(login, password.constData());
    DBSETLAPP(login, "MAGE");
    DBSETLCHARSET(login, "UTF-8");
    DBSETLVERSION(login, DBVERSION_74);
    if (!database.isEmpty())
        DBSETLDBNAME(login, database.constData());
    switch (mode) {
    case SslMode::Disabled: DBSETLENCRYPTION(login, "off"); break;
    case SslMode::Preferred: DBSETLENCRYPTION(login, "request"); break;
    default: DBSETLENCRYPTION(login, "require"); break;
    }

    const QByteArray server = QStringLiteral("%1:%2").arg(target.effectiveHost()).arg(target.port).toUtf8();
    DBPROCESS *proc = nullptr;
    {
        // The certificate file and the host name check can only be given in FreeTDS's configuration
        // file. A file of its own is written for this connect, and named through the environment, which
        // is shared by every thread: one connect at a time.
        QMutexLocker locker(&g_loginMutex);
        QTemporaryFile conf;
        QTemporaryFile systemCas;
        const bool verify = mode == SslMode::VerifyCa || mode == SslMode::VerifyIdentity;
        if (verify) {
            QString caFile = target.ssl.caPath;
            if (caFile.isEmpty()) {
#ifdef Q_OS_WIN
                // OpenSSL's "system" store is empty on Windows: hand it the roots Windows trusts.
                if (!systemCas.open())
                    return fail(Text::tr("証明書の検証を設定できません。"));
                for (const QSslCertificate &cert : QSslConfiguration::systemCaCertificates())
                    systemCas.write(cert.toPem());
                systemCas.flush();
                caFile = systemCas.fileName();
#else
                caFile = QStringLiteral("system");
#endif
            }
            if (!conf.open())
                return fail(Text::tr("証明書の検証を設定できません。"));
            conf.write(QStringLiteral("[global]\n\tca file = %1\n\tcheck certificate hostname = %2\n")
                           .arg(QDir::fromNativeSeparators(caFile),
                                mode == SslMode::VerifyIdentity ? QStringLiteral("yes") : QStringLiteral("no"))
                           .toUtf8());
            conf.flush();
            qputenv("FREETDSCONF", conf.fileName().toLocal8Bit());
        }
        proc = dbopen(login, server.constData());
        if (verify)
            qunsetenv("FREETDSCONF");
    }
    dbloginfree(login);
    if (!proc) {
        if (errorKind && sink.serverNumber == kErrCannotOpenDatabase)
            *errorKind = ErrorKind::UnknownDatabase;
        return fail(!sink.serverError.isEmpty() ? sink.serverError
                    : !sink.libraryError.isEmpty() ? sink.libraryError
                                                   : Text::tr("SQL Server に接続できません。"));
    }
    m_handle->proc = proc;
    dbsetopt(proc, DBTEXTSIZE, "2147483647", -1);
    m_live->store(true);
    m_idle.start();

    // The settings every other client of SQL Server starts with. DB-Library's defaults differ: indexed
    // views and filtered indexes are off, and a column created without NULL or NOT NULL is NOT NULL.
    const QueryResult init = query(QStringLiteral(
        "SET ANSI_NULLS ON; SET ANSI_PADDING ON; SET ANSI_WARNINGS ON; SET ARITHABORT ON; SET CONCAT_NULL_YIELDS_NULL ON; "
        "SET QUOTED_IDENTIFIER ON; SET NUMERIC_ROUNDABORT OFF; SET ANSI_NULL_DFLT_ON ON; SET IMPLICIT_TRANSACTIONS OFF; "
        "SELECT @@SPID, CAST(SERVERPROPERTY('ProductVersion') AS varchar(32)), DB_NAME();"));
    if (!init.ok() || init.rows.isEmpty()) {
        const QString message = init.error;
        close();
        return fail(message);
    }
    m_spid = init.rows.first().value(0).toString().toULongLong();
    m_version = QStringLiteral("SQL Server ") + init.rows.first().value(1).toString();
    m_database = init.rows.first().value(2).toString();
    // Needs VIEW SERVER STATE; without it the connection is simply reported as not encrypted.
    const QueryResult tls = query(QStringLiteral("SELECT CAST(encrypt_option AS varchar(8)) FROM sys.dm_exec_connections WHERE session_id = @@SPID"));
    m_encrypted = tls.ok() && !tls.rows.isEmpty() && tls.rows.first().value(0).toString().compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0;
    return true;
}

void SqlServerClient::close()
{
    m_live->store(false);
    if (m_handle->proc) {
        // dbclose sends nothing a dead connection could answer; it only frees.
        dbclose(m_handle->proc);
        m_handle->proc = nullptr;
    }
    m_spid = 0;
}

QString SqlServerClient::connectedDatabase() const
{
    // The library follows a USE the session ran, so this is the database it is in now.
    if (m_handle->proc && !dbdead(m_handle->proc))
        if (const char *name = dbname(m_handle->proc))
            if (*name)
                return QString::fromUtf8(name);
    return m_database;
}

bool SqlServerClient::isOpen() const
{
    return m_handle->proc != nullptr;
}

bool SqlServerClient::isAlive() const
{
    return m_handle->proc && !dbdead(m_handle->proc);
}

Canceller SqlServerClient::canceller() const
{
    return [live = m_live, target = m_target, spid = m_spid]() -> QString {
        if (!live->load() || spid == 0)
            return {};
        SqlServerClient killer;
        ConnectTarget t = target;
        t.database.clear();
        QString error;
        if (!killer.connect(t, &error))
            return error;
        // The session may have ended by itself in the meantime.
        if (!live->load())
            return {};
        return killer.query(SqlDialect::killProcess(DbType::SqlServer, spid)).error;
    };
}

bool SqlServerClient::probe()
{
    const QueryResult r = queryBytes("SELECT 1", {});
    return r.ok();
}

QueryResult SqlServerClient::queryBytes(const QByteArray &sql, const Fetch &fetch)
{
    QueryResult result;
    DBPROCESS *proc = m_handle->proc;
    if (!proc || dbdead(proc)) {
        result.error = Text::tr("サーバーとの接続が切れています。");
        result.delivery = Delivery::NotSent;
        return result;
    }
    // A server or a firewall may have dropped a connection that sat idle, which DB-Library only
    // finds out when it reads. A statement that meets that is not known to have run, so a
    // connection that has been quiet for a while is tried with a cheap one first.
    if (m_idle.isValid() && m_idle.elapsed() > kIdleProbeMs && sql != "SELECT 1") {
        const QueryResult ping = queryBytes("SELECT 1", {});
        if (!ping.ok()) {
            result.error = ping.error;
            result.delivery = Delivery::NotSent;
            return result;
        }
    }

    QElapsedTimer timer;
    timer.start();
    Sink sink;
    SinkScope scope(&sink);
    const auto finish = [&] {
        if (sink.fatal) {
            // The connection is as good as gone: the next statement must be run on a new one.
            close();
            result.delivery = Delivery::Unknown;
        }
        result.elapsedMs = timer.elapsed();
        m_idle.start();
        return result;
    };
    const auto errorOf = [&](QueryResult *r) {
        r->error = !sink.serverError.isEmpty() ? sink.serverError
                   : !sink.libraryError.isEmpty() ? sink.libraryError
                                                  : Text::tr("クエリを実行できませんでした。");
        r->errorCode = unsigned(sink.serverNumber ? sink.serverNumber : sink.libraryNumber);
        if (sink.serverNumber == kErrInvalidColumn)
            r->errorKind = ErrorKind::UnknownColumn;
        else if (sink.serverNumber == kErrCannotOpenDatabase)
            r->errorKind = ErrorKind::UnknownDatabase;
    };

    const QByteArray text = QByteArray(sql).append('\0');
    dbcmd(proc, text.constData());
    if (dbsqlexec(proc) == FAIL) {
        errorOf(&result);
        if (dbdead(proc))
            result.delivery = sink.writeFailed ? Delivery::NotSent : Delivery::Unknown;
        return finish();
    }

    bool haveSet = false;
    bool haveCount = false;
    RETCODE rc;
    while ((rc = dbresults(proc)) != NO_MORE_RESULTS) {
        if (rc == FAIL) {
            errorOf(&result);
            if (dbdead(proc))
                result.delivery = Delivery::Unknown;
            return finish();
        }
        const int columns = dbnumcols(proc);
        if (columns == 0) {
            if (!haveCount && DBCOUNT(proc) >= 0) {
                result.affectedRows = quint64(DBCOUNT(proc));
                haveCount = true;
            }
            continue;
        }
        const bool keep = !haveSet;
        QList<int> types, scales;
        if (keep) {
            haveSet = true;
            result.hasResultSet = true;
            for (int c = 1; c <= columns; ++c) {
                ColumnInfo col;
                col.name = QString::fromUtf8(dbcolname(proc, c));
                const int type = dbcoltype(proc, c);
                col.numeric = isNumericType(type);
                col.binary = isBinaryType(type);
                DBCOL info;
                info.SizeOfStruct = sizeof info;
                if (dbtablecolinfo(proc, c, &info) == SUCCEED) {
                    col.notNull = !info.Null;
                    col.autoIncrement = info.Identity;
                    col.table = QString::fromUtf8(info.TableName);
                }
                const DBTYPEINFO *typeInfo = dbcoltypeinfo(proc, c);
                types << type;
                scales << (typeInfo ? int(typeInfo->scale) : 7);
                result.columns << col;
            }
        }
        // Rows are read even from a set that is not kept, so that the next result is reached.
        while (dbnextrow(proc) != NO_MORE_ROWS) {
            if (!keep)
                continue;
            if (fetch.atLimit(result)) {
                dbcancel(proc);
                break;
            }
            Row row;
            row.reserve(columns);
            for (int c = 1; c <= columns; ++c)
                row << cellOf(proc, c, types.at(c - 1), scales.at(c - 1));
            if (!fetch.take(result, std::move(row))) {
                dbcancel(proc);
                break;
            }
        }
        if (dbdead(proc)) {
            errorOf(&result);
            result.delivery = Delivery::Unknown;
            return finish();
        }
        if (result.truncated)
            break;
    }
    if (!sink.serverError.isEmpty() || !sink.libraryError.isEmpty())
        errorOf(&result);
    return finish();
}

#endif  // MAGE_HAVE_SQLSERVER
