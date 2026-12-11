#include "db/SqliteClient.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <mutex>
#include <sqlite3.h>

struct SqliteClient::Handle {
    std::mutex mutex;  // close() against a canceller on another thread
    sqlite3 *db = nullptr;
};

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(SqliteClient)
};

// The affinity SQLite gives a declared type (https://sqlite.org/datatype3.html, 3.1).
bool numericDeclaration(const QString &declared)
{
    const QString t = declared.toUpper();
    if (t.contains(QLatin1String("CHAR")) || t.contains(QLatin1String("CLOB")) || t.contains(QLatin1String("TEXT"))
        || t.contains(QLatin1String("BLOB")))
        return false;
    return t.contains(QLatin1String("INT")) || t.contains(QLatin1String("REAL")) || t.contains(QLatin1String("FLOA"))
           || t.contains(QLatin1String("DOUB")) || t.contains(QLatin1String("NUM")) || t.contains(QLatin1String("DEC"));
}

ErrorKind kindOf(const QString &message)
{
    if (message.startsWith(QLatin1String("no such column")))
        return ErrorKind::UnknownColumn;
    if (message.startsWith(QLatin1String("unknown database")))
        return ErrorKind::UnknownDatabase;
    return ErrorKind::Other;
}

QString utf8(const char *text)
{
    return text ? QString::fromUtf8(text) : QString();
}

} // namespace

SqliteClient::SqliteClient() : m_handle(std::make_shared<Handle>()) {}

SqliteClient::~SqliteClient()
{
    close();
}

bool SqliteClient::connect(const ConnectTarget &target, QString *error, ErrorKind *errorKind)
{
    close();
    m_target = target;
    if (errorKind)
        *errorKind = ErrorKind::Other;
    const auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (target.filePath.isEmpty())
        return fail(Text::tr("データベースファイルが指定されていません。"));
    if (!QFileInfo::exists(target.filePath))
        return fail(Text::tr("データベースファイルが見つかりません: %1").arg(target.filePath));

    sqlite3 *db = nullptr;
    const int rc = sqlite3_open_v2(target.filePath.toUtf8().constData(), &db, SQLITE_OPEN_READWRITE, nullptr);
    if (rc != SQLITE_OK) {
        const QString message = db ? utf8(sqlite3_errmsg(db)) : QString::fromUtf8(sqlite3_errstr(rc));
        sqlite3_close_v2(db);
        return fail(message);
    }
    sqlite3_extended_result_codes(db, 1);
    // Another program (or a second window) holding a write lock is waited for, not failed on.
    sqlite3_busy_timeout(db, 5000);
    // A file that is not a database only says so when it is first read.
    char *message = nullptr;
    if (sqlite3_exec(db, "SELECT count(*) FROM sqlite_master", nullptr, nullptr, &message) != SQLITE_OK) {
        const QString text = utf8(message);
        sqlite3_free(message);
        sqlite3_close_v2(db);
        return fail(text);
    }
    std::lock_guard<std::mutex> lock(m_handle->mutex);
    m_handle->db = db;
    return true;
}

void SqliteClient::close()
{
    std::lock_guard<std::mutex> lock(m_handle->mutex);
    if (m_handle->db) {
        sqlite3_close_v2(m_handle->db);
        m_handle->db = nullptr;
    }
}

bool SqliteClient::isOpen() const
{
    return m_handle->db != nullptr;
}

QString SqliteClient::serverVersion() const
{
    return clientLibrary();  // the library is the database engine
}

QString SqliteClient::clientLibrary()
{
    return QStringLiteral("SQLite ") + QString::fromLatin1(sqlite3_libversion());
}

Canceller SqliteClient::canceller() const
{
    return [weak = std::weak_ptr<Handle>(m_handle)] {
        if (const auto handle = weak.lock()) {
            std::lock_guard<std::mutex> lock(handle->mutex);
            // Thread-safe, and a no-op once nothing is running.
            if (handle->db)
                sqlite3_interrupt(handle->db);
        }
        return QString();
    };
}

QueryResult SqliteClient::queryBytes(const QByteArray &bytes, const Fetch &fetch)
{
    QueryResult result;
    sqlite3 *db = m_handle->db;
    if (!db) {
        result.error = Text::tr("データベースは閉じられています。");
        result.delivery = Delivery::NotSent;
        return result;
    }
    QElapsedTimer timer;
    timer.start();
    const auto fail = [&](sqlite3_stmt *stmt) {
        result.error = utf8(sqlite3_errmsg(db));
        result.errorCode = unsigned(sqlite3_extended_errcode(db));
        result.errorKind = kindOf(result.error);
        sqlite3_finalize(stmt);
        result.elapsedMs = timer.elapsed();
        return result;
    };

    // Statements run in order; the first one with columns gives the result set, and the
    // first one without gives the affected row count.
    const char *sql = bytes.constData();
    const char *const end = sql + bytes.size();
    bool haveRows = false;
    bool haveCount = false;
    bool anyStatement = false;
    while (sql < end) {
        sqlite3_stmt *stmt = nullptr;
        const char *tail = nullptr;
        if (sqlite3_prepare_v2(db, sql, int(end - sql), &stmt, &tail) != SQLITE_OK)
            return fail(stmt);
        sql = tail;
        if (!stmt)
            continue;  // only white space or a comment
        anyStatement = true;
        const int columnCount = sqlite3_column_count(stmt);
        const bool keep = columnCount > 0 && !haveRows;
        bool described = false;
        // Column types come from the declaration, or else from the first row's values.
        const auto describe = [&](bool withRow) {
            described = true;
            result.hasResultSet = true;
            for (int i = 0; i < columnCount; ++i) {
                ColumnInfo col;
                col.name = utf8(sqlite3_column_name(stmt, i));
                col.table = utf8(sqlite3_column_table_name(stmt, i));
                const QString declared = utf8(sqlite3_column_decltype(stmt, i));
                const int valueType = withRow ? sqlite3_column_type(stmt, i) : SQLITE_NULL;
                if (!declared.isEmpty()) {
                    col.numeric = numericDeclaration(declared);
                    col.binary = declared.contains(QLatin1String("BLOB"), Qt::CaseInsensitive);
                } else {
                    col.numeric = valueType == SQLITE_INTEGER || valueType == SQLITE_FLOAT;
                    col.binary = valueType == SQLITE_BLOB;
                }
                const char *database = sqlite3_column_database_name(stmt, i);
                const char *table = sqlite3_column_table_name(stmt, i);
                const char *origin = sqlite3_column_origin_name(stmt, i);
                int notNull = 0, primaryKey = 0, autoIncrement = 0;
                if (database && table && origin
                    && sqlite3_table_column_metadata(db, database, table, origin, nullptr, nullptr, &notNull, &primaryKey,
                                                     &autoIncrement)
                           == SQLITE_OK) {
                    col.notNull = notNull != 0;
                    col.primaryKey = primaryKey != 0;
                    // An INTEGER PRIMARY KEY is the rowid: SQLite assigns it when it is left out.
                    col.autoIncrement = autoIncrement != 0 || (primaryKey && declared.compare(QLatin1String("INTEGER"), Qt::CaseInsensitive) == 0);
                }
                result.columns << col;
            }
        };
        while (true) {
            const int rc = sqlite3_step(stmt);
            if (rc == SQLITE_DONE)
                break;
            if (rc != SQLITE_ROW)
                return fail(stmt);
            if (!keep)
                continue;
            if (!described)
                describe(true);
            if (fetch.atLimit(result))
                break;
            Row row;
            row.reserve(columnCount);
            for (int i = 0; i < columnCount; ++i) {
                switch (sqlite3_column_type(stmt, i)) {
                case SQLITE_NULL: row << QVariant(); break;
                case SQLITE_BLOB: {
                    const void *data = sqlite3_column_blob(stmt, i);
                    row << QVariant(QByteArray(static_cast<const char *>(data), sqlite3_column_bytes(stmt, i)));
                    break;
                }
                default: {
                    const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(stmt, i));
                    row << QVariant(QString::fromUtf8(text, sqlite3_column_bytes(stmt, i)));
                }
                }
            }
            if (!fetch.take(result, std::move(row)))
                break;
        }
        if (keep) {
            if (!described)
                describe(false);
            haveRows = true;
        } else if (columnCount == 0 && !haveCount) {
            if (!sqlite3_stmt_readonly(stmt))
                result.affectedRows = quint64(sqlite3_changes64(db));
            haveCount = true;
        }
        sqlite3_finalize(stmt);
        if (result.truncated)
            break;
    }
    if (!anyStatement) {
        result.error = QStringLiteral("Query was empty");
        result.errorKind = ErrorKind::EmptyQuery;
    }
    result.elapsedMs = timer.elapsed();
    return result;
}
