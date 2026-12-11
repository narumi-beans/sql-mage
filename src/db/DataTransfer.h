#pragma once

#include "core/RowFormat.h"
#include "db/DbSession.h"

#include <QList>
#include <QString>

// Work for DbSession::runTask that moves data between the server and files without
// holding it in memory. Each function runs on the worker thread, reports progress
// through the task, stops when the task is cancelled, and returns an error text
// (empty on success). A file is only put in place once it is complete.
namespace DataTransfer {

struct RowExport {
    QString label;  // shown in progress and errors, e.g. the table name
    QString sql;    // the SELECT whose rows are written
    QString path;
};

// Writes each result as CSV, JSON or INSERT statements while its rows arrive. A failing item does not
// stop the others.
QString exportRows(DbClient &client, DbTask &task, RowFormat format, const QList<RowExport> &items,
                   const ExportOptions &options = {});

// The SQL functions below work on a connection of their own, opened to `target`: a dump
// reads one consistent snapshot in UTC, and a script may change the character set,
// sql_mode or database without leaving the session in that state when it stops halfway.

struct DumpRequest {
    ConnectTarget target;
    QString database;
    QStringList objects;  // tables and views; empty: the whole database with its routines
    QString server;       // for the header comment
    QString path;
};

// One .sql file: per table DROP + CREATE + batched INSERTs + its triggers, then stored
// routines (whole database only), then views. Generated columns are left to the server
// to recompute. Events are not included.
QString exportSqlDump(DbTask &task, const DumpRequest &request);

struct ImportRequest {
    ConnectTarget target;
    QString database;
    QString path;
};

struct ImportSummary {
    qint64 statements = 0;  // executed successfully
};

// Executes the statements of a .sql file in order, reading it in pieces. Stops at the
// first error, naming the statement and its line; what ran before stays applied.
QString importSql(DbTask &task, const ImportRequest &request, ImportSummary *summary);

} // namespace DataTransfer
