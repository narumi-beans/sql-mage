#include "ui/SchemaCache.h"

#include "core/SqlDialect.h"
#include "ui/WorkspaceContext.h"

SchemaCache *SchemaCache::of(WorkspaceContext *ctx)
{
    if (auto *existing = ctx->findChild<SchemaCache *>(QString(), Qt::FindDirectChildrenOnly))
        return existing;
    return new SchemaCache(ctx);
}

SchemaCache::SchemaCache(WorkspaceContext *ctx) : QObject(ctx), m_ctx(ctx)
{
    m_snapshot.type = ctx->dbType();
    connect(ctx, &WorkspaceContext::tablesChanged, this, &SchemaCache::refresh);
    connect(ctx->session(), &DbSession::databaseChanged, this, &SchemaCache::refresh);
}

void SchemaCache::ensure(const QString &database)
{
    if (!m_namesRequested)
        loadDatabaseNames();
    if (database.isEmpty() || m_snapshot.tables.contains(database) || m_loading.contains(database))
        return;
    load(database);
}

void SchemaCache::refresh()
{
    ++m_generation;
    QSet<QString> wanted = m_loading;
    for (auto it = m_snapshot.tables.constBegin(); it != m_snapshot.tables.constEnd(); ++it)
        wanted.insert(it.key());
    m_loading.clear();
    m_tableRows.clear();
    if (m_namesRequested)
        loadDatabaseNames();
    for (const QString &database : wanted)
        load(database);
}

void SchemaCache::loadDatabaseNames()
{
    m_namesRequested = true;
    const int generation = m_generation;
    m_ctx->session()->exec(
        SqlDialect::databases(m_ctx->dbType()), this,
        [this, generation](const QueryResult &r) {
            if (generation != m_generation || !r.ok())
                return;
            m_snapshot.databases.clear();
            for (const Row &row : r.rows)
                m_snapshot.databases << row.value(0).toString();
            for (const QString &loaded : m_snapshot.tables.keys())
                if (!m_snapshot.databases.contains(loaded))
                    m_snapshot.tables.remove(loaded);
            emit changed();
        },
        false);
}

void SchemaCache::load(const QString &database)
{
    m_loading.insert(database);
    const int generation = m_generation;
    const DbType type = m_ctx->dbType();
    m_ctx->session()->exec(
        SqlDialect::tables(type, database),
        this,
        [this, generation, database](const QueryResult &r) {
            if (generation == m_generation)
                m_tableRows.insert(database, r.rows);
        },
        false);
    m_ctx->session()->exec(
        SqlDialect::columns(type, database),
        this,
        [this, generation, database](const QueryResult &r) {
            // Statements run in submission order, so the table rows have arrived by now.
            if (generation != m_generation)
                return;
            m_loading.remove(database);
            // A failed load is stored as empty so that typing does not retry it on every key.
            m_snapshot.tables.insert(database, SqlCompletion::tablesFromRows(m_tableRows.take(database), r.rows));
            emit changed();
        },
        false);
}
