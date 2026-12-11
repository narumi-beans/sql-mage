#include "db/DbClient.h"

#include "core/SqlDialect.h"
#include "db/MySqlClient.h"
#include "db/PgClient.h"
#include "db/SqliteClient.h"
#include "db/SqlServerClient.h"

ConnectTarget ConnectTarget::direct(const ConnectionConfig &c)
{
    ConnectTarget t;
    t.type = c.dbType;
    t.hostType = c.hostType;
    t.host = c.effectiveHost();
    t.port = c.port;
    t.socketPath = c.socketPath;
    t.user = c.user;
    t.password = c.password;
    t.database = c.database;
    t.ssl = c.ssl;
    t.filePath = c.filePath;
    return t;
}

ConnectTarget ConnectTarget::viaTunnel(const ConnectionConfig &c, int localPort)
{
    ConnectTarget t = direct(c);
    t.hostType = HostType::Tcp;
    t.host = QStringLiteral("127.0.0.1");
    t.port = localPort;
    t.socketPath.clear();
    return t;
}

ConnectTarget ConnectTarget::withoutSelectedDatabase() const
{
    ConnectTarget t = *this;
    if (type == DbType::MySql)
        t.database.clear();
    return t;
}

std::unique_ptr<DbClient> DbClient::create(DbType type)
{
    switch (type) {
    case DbType::MySql: return std::make_unique<MySqlClient>();
    case DbType::PostgreSql: return std::make_unique<PgClient>();
    case DbType::Sqlite: return std::make_unique<SqliteClient>();
    case DbType::SqlServer: return std::make_unique<SqlServerClient>();
    }
    return std::make_unique<MySqlClient>();
}

QueryResult DbClient::query(const QString &sql, const Fetch &fetch)
{
    QueryResult result = queryBytes(sql.toUtf8(), fetch);
    result.sql = sql;
    return result;
}

bool DbClient::open(const ConnectTarget &target, const QString &database, QString *error, ErrorKind *errorKind)
{
    // MySQL's ConnectTarget::database is the database to select; PostgreSQL's is the one to
    // connect to, and its "database" level is a schema chosen afterwards.
    const bool atConnect = type() == DbType::MySql;
    ConnectTarget t = target;
    if (atConnect && !database.isEmpty())
        t.database = database;
    if (!connect(t, error, errorKind))
        return false;
    const QString use = atConnect || database.isEmpty() ? QString() : SqlDialect::use(type(), database);
    if (use.isEmpty())
        return true;
    const QueryResult selected = query(use);
    if (selected.ok())
        return true;
    if (error)
        *error = selected.error;
    if (errorKind)
        *errorKind = ErrorKind::UnknownDatabase;
    return false;
}

QString DbClient::currentDatabase()
{
    const QueryResult r = query(SqlDialect::currentDatabase(type()));
    return r.ok() ? r.rows.value(0).value(0).toString() : QString();
}
