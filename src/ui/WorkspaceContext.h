#pragma once

#include "core/QueryResult.h"
#include "core/QueryStore.h"
#include "db/DbSession.h"

#include <QObject>

// Shared by the controllers of one MainWindow (LeftPane, WorkTabs and its tabs, RightPane).
// Controllers never reach into each other: they emit requests here and MainWindow routes them.
class WorkspaceContext : public QObject {
    Q_OBJECT
public:
    WorkspaceContext(DbSession *session, QueryStore *queries, QObject *parent = nullptr)
        : QObject(parent), m_session(session), m_queries(queries)
    {
    }

    DbSession *session() const { return m_session; }
    QueryStore *queries() const { return m_queries; }
    QString database() const { return m_session->database(); }
    DbType dbType() const { return m_session->config().dbType; }

signals:
    // Requests, handled by MainWindow.
    void openDatabaseRequested();                 // S4-D
    void openTableRequested(const QString &table);
    void openStructureRequested(const QString &table);  // the table's tab with 構造 showing
    // Empty sql: focus/open an editor tab. cursor >= 0 puts the caret at that offset of the new tab's text.
    void openSqlRequested(const QString &sql, int cursor = -1);
    // LeftPane validates and runs it. `origin` is the tab that asked and already got the user's consent to lose its edits.
    void renameTableRequested(const QString &table, const QString &name, QWidget *origin);
    void tableRenamed(const QString &table, const QString &name, QWidget *origin);  // the server has renamed it
    void showDetailsRequested();                  // open right pane on 詳細
    void tableDataChanged(const QString &table);  // rows were emptied behind the open tabs's back (TRUNCATE)
    void tableDropped(const QString &table);      // the server has dropped it; its tab has nothing left to show
    void tablesChanged();                         // a table was created/renamed/dropped; LeftPane reloads

    // State notifications.
    // The current center tab; empty table for a query tab or none. A table tab keeps the
    // database it was opened in, which can differ from the session's current one.
    void tableShown(const QString &database, const QString &table);
    void rowSelected(const QStringList &columns, const Row &values);
    void selectionCleared();
    // A statement run from an SQL editor tab: started, and finished (ok: none of its statements failed).
    void sqlStarted();
    void sqlFinished(bool ok);

private:
    DbSession *m_session;
    QueryStore *m_queries;
};
