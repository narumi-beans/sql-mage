#pragma once

#include "core/SqlCompletion.h"

#include <QObject>
#include <QSet>

class WorkspaceContext;

// The schema that SQL completion reads: one entry per database, fetched in the background
// from information_schema the first time it is asked for. Shared by the query tabs of a workspace.
class SchemaCache : public QObject {
    Q_OBJECT
public:
    static SchemaCache *of(WorkspaceContext *ctx);

    const SqlCompletion::SchemaSnapshot &snapshot() const { return m_snapshot; }
    // No-op when the database is loaded or already on its way.
    void ensure(const QString &database);
    // Fetches again whatever has been asked for so far. The old data stays readable until then.
    void refresh();

signals:
    void changed();

private:
    explicit SchemaCache(WorkspaceContext *ctx);
    void load(const QString &database);
    void loadDatabaseNames();

    WorkspaceContext *m_ctx;
    SqlCompletion::SchemaSnapshot m_snapshot;
    QSet<QString> m_loading;
    QHash<QString, QList<Row>> m_tableRows;  // first half of a load, waiting for its columns
    bool m_namesRequested = false;
    int m_generation = 0;  // answers to requests from before a refresh are dropped
};
