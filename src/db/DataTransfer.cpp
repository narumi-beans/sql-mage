#include "db/DataTransfer.h"

#include "core/SqlDump.h"
#include "core/SqlText.h"
#include "db/MySqlClient.h"

#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <optional>

namespace DataTransfer {

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(DataTransfer)
};

QString fileError(const QFileDevice &file)
{
    return QStringLiteral("%1: %2").arg(file.fileName(), file.errorString());
}

} // namespace

QString exportRows(DbClient &client, DbTask &task, RowFormat format, const QList<RowExport> &items,
                   const ExportOptions &options)
{
    QStringList errors;
    for (const RowExport &item : items) {
        if (task.isCancelled())
            break;
        QSaveFile file(item.path);
        if (!file.open(QIODevice::WriteOnly)) {
            errors << fileError(file);
            continue;
        }
        RowWriter writer(format, &file, options);
        bool begun = false;
        Fetch fetch;
        fetch.sink = [&](const QueryResult &header, const Row &row) {
            if (!begun) {
                writer.begin(header.columnNames(), header.numericFlags());
                begun = true;
            }
            writer.row(row);
            if (task.reportDue())
                task.report(writer.rowCount(), 0, Text::tr("%1: %L2 行").arg(item.label).arg(writer.rowCount()));
            return !task.isCancelled() && file.error() == QFileDevice::NoError;
        };
        const QueryResult r = client.query(item.sql, fetch);
        if (task.isCancelled())
            break;
        if (!r.ok()) {
            errors << QStringLiteral("%1: %2").arg(item.label, r.error);
            continue;
        }
        if (!begun)
            writer.begin(r.columnNames(), r.numericFlags());
        writer.end();
        if (!file.commit())
            errors << fileError(file);
    }
    return errors.join(QLatin1Char('\n'));
}

namespace {

constexpr int kImportChunkBytes = 1024 * 1024;
constexpr int kErrorExcerptChars = 300;

// Runs the statements of one dump and keeps the first failure.
struct DumpSource {
    MySqlClient client;
    QString error;

    QueryResult query(const QString &sql, const Fetch &fetch = {})
    {
        if (!error.isEmpty())
            return {};
        QueryResult r = client.query(sql, fetch);
        if (!r.ok())
            error = QStringLiteral("%1\n\n%2").arg(r.error, sql);
        return r;
    }

    // The definition a SHOW CREATE statement returns in `column`; NULL there means
    // the account may not read it.
    QString definition(const QString &showSql, int column, const QString &name)
    {
        const QueryResult r = query(showSql);
        if (!error.isEmpty())
            return {};
        const QVariant text = r.rows.value(0).value(column);
        if (!text.isValid() || text.isNull())
            error = Text::tr("%1 の定義を読み取る権限がありません。").arg(name);
        return text.toString();
    }
};

} // namespace

QString exportSqlDump(DbTask &task, const DumpRequest &request)
{
    DumpSource source;
    ConnectTarget target = request.target;
    target.database = request.database;
    if (!source.client.connect(target, &source.error))
        return source.error;
    task.setCanceller(source.client.canceller());
    source.query(QStringLiteral("SET time_zone = '+00:00'"));
    source.query(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT"));

    const QString schema = SqlText::literal(request.database);
    QStringList tables, views;
    QStringList missing = request.objects;
    const QueryResult objects = source.query(
        QStringLiteral("SELECT TABLE_NAME, TABLE_TYPE FROM information_schema.TABLES WHERE TABLE_SCHEMA = %1 ORDER BY TABLE_NAME")
            .arg(schema));
    for (const Row &row : objects.rows) {
        const QString name = row.value(0).toString();
        if (!request.objects.isEmpty() && !request.objects.contains(name))
            continue;
        missing.removeAll(name);
        (row.value(1).toString() == QLatin1String("VIEW") ? views : tables) << name;
    }
    if (source.error.isEmpty() && !missing.isEmpty())
        source.error = Text::tr("%1 が見つかりません。").arg(missing.join(QStringLiteral(", ")));

    if (!source.error.isEmpty())
        return source.error;
    QSaveFile file(request.path);
    if (!file.open(QIODevice::WriteOnly))
        return fileError(file);
    const auto done = [&] { return !source.error.isEmpty() || task.isCancelled() || file.error() != QFileDevice::NoError; };

    file.write(SqlDump::header({request.database, request.server, QDateTime::currentDateTime()}));

    for (int i = 0; i < tables.size() && !done(); ++i) {
        const QString &table = tables[i];
        const QString quoted = SqlText::quoteIdent(table);
        file.write(SqlDump::sectionComment(QStringLiteral("Table %1").arg(quoted)));
        file.write(SqlDump::tableStructure(table, source.definition(QStringLiteral("SHOW CREATE TABLE %1").arg(quoted), 1, table)));

        const QueryResult columns = source.query(
            QStringLiteral("SELECT COLUMN_NAME, EXTRA FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = %1 "
                           "AND TABLE_NAME = %2 ORDER BY ORDINAL_POSITION")
                .arg(schema, SqlText::literal(table)));
        QStringList insertable;
        for (const Row &row : columns.rows)
            if (!SqlDump::isGeneratedColumn(row.value(1).toString()))
                insertable << SqlText::quoteIdent(row.value(0).toString());
        if (!insertable.isEmpty() && !done()) {
            std::optional<SqlDump::InsertWriter> writer;
            Fetch fetch;
            fetch.sink = [&](const QueryResult &header, const Row &row) {
                if (!writer)
                    writer.emplace(&file, table, header.columns);
                writer->row(row);
                if (task.reportDue())
                    task.report(i, tables.size(),
                                Text::tr("%1（%2 / %3）: %L4 行").arg(table).arg(i + 1).arg(tables.size()).arg(writer->rowCount()));
                return !task.isCancelled() && file.error() == QFileDevice::NoError;
            };
            source.query(QStringLiteral("SELECT %1 FROM %2").arg(insertable.join(QStringLiteral(", ")), quoted), fetch);
            if (writer) {
                writer->end();
                file.write("\n");
            }
        }

        const QueryResult triggers = source.query(
            QStringLiteral("SELECT TRIGGER_NAME FROM information_schema.TRIGGERS WHERE EVENT_OBJECT_SCHEMA = %1 "
                           "AND EVENT_OBJECT_TABLE = %2 ORDER BY EVENT_MANIPULATION, ACTION_TIMING, ACTION_ORDER")
                .arg(schema, SqlText::literal(table)));
        for (const Row &row : triggers.rows) {
            const QString name = row.value(0).toString();
            file.write(SqlDump::routine(QStringLiteral("TRIGGER"), name,
                                        source.definition(QStringLiteral("SHOW CREATE TRIGGER %1").arg(SqlText::quoteIdent(name)), 2, name)));
        }
    }

    if (request.objects.isEmpty() && !done()) {
        const QueryResult routines = source.query(
            QStringLiteral("SELECT ROUTINE_NAME, ROUTINE_TYPE FROM information_schema.ROUTINES WHERE ROUTINE_SCHEMA = %1 "
                           "ORDER BY ROUTINE_TYPE, ROUTINE_NAME")
                .arg(schema));
        if (!routines.rows.isEmpty())
            file.write(SqlDump::sectionComment(QStringLiteral("Routines")));
        for (const Row &row : routines.rows) {
            const QString name = row.value(0).toString();
            const QString kind = row.value(1).toString().toUpper();
            file.write(SqlDump::routine(
                kind, name, source.definition(QStringLiteral("SHOW CREATE %1 %2").arg(kind, SqlText::quoteIdent(name)), 2, name)));
        }
    }

    if (!views.isEmpty() && !done()) {
        file.write(SqlDump::sectionComment(QStringLiteral("Views")));
        for (const QString &view : views) {
            const QueryResult columns = source.query(
                QStringLiteral("SELECT COLUMN_NAME FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = %1 "
                               "AND TABLE_NAME = %2 ORDER BY ORDINAL_POSITION")
                    .arg(schema, SqlText::literal(view)));
            QStringList names;
            for (const Row &row : columns.rows)
                names << row.value(0).toString();
            file.write(SqlDump::viewPlaceholder(view, names));
        }
        file.write("\n");
        for (const QString &view : views)
            file.write(SqlDump::viewStructure(
                view, source.definition(QStringLiteral("SHOW CREATE VIEW %1").arg(SqlText::quoteIdent(view)), 1, view)));
    }
    file.write(SqlDump::footer());

    if (task.isCancelled())
        return {};
    if (!source.error.isEmpty())
        return source.error;
    if (file.error() != QFileDevice::NoError || !file.commit())
        return fileError(file);
    return {};
}

QString importSql(DbTask &task, const ImportRequest &request, ImportSummary *summary)
{
    QFile file(request.path);
    if (!file.open(QIODevice::ReadOnly))
        return fileError(file);
    const DbType type = request.target.type;
    std::unique_ptr<DbClient> client = DbClient::create(type);
    QString error;
    if (!client->open(request.target, request.database, &error))
        return error;
    task.setCanceller(client->canceller());

    const qint64 total = file.size();
    qint64 attempted = 0;
    // False once the import has to stop: an error (in `error`) or a cancel.
    const auto runOne = [&](const QByteArray &sql, int line) {
        if (task.isCancelled())
            return false;
        ++attempted;
        const QueryResult r = client->queryBytes(sql);
        if (task.isCancelled())
            return false;
        if (!r.ok() && r.errorKind != ErrorKind::EmptyQuery) {
            QString excerpt = QString::fromUtf8(sql.left(kErrorExcerptChars * 4)).left(kErrorExcerptChars);
            if (excerpt.size() == kErrorExcerptChars)
                excerpt += QChar(0x2026);
            error = Text::tr("%L1 番目の文（%L2 行目）でエラーが発生しました。それより前の %L3 文は実行済みです。\n\n"
                             "ERROR %4: %5\n\n%6")
                        .arg(attempted)
                        .arg(line)
                        .arg(attempted - 1)
                        .arg(r.sqlState.isEmpty() ? QString::number(r.errorCode) : r.sqlState)
                        .arg(r.error, excerpt);
            return false;
        }
        summary->statements = attempted;
        if (task.reportDue())
            task.report(file.pos(), total, Text::tr("%L1 文を実行しました").arg(attempted));
        return true;
    };

    if (type != DbType::MySql) {
        // The streaming splitter knows MySQL's syntax (DELIMITER, backslash escapes); the
        // others are split as a whole text, which also keeps $$ bodies and triggers in one piece.
        QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError)
            return fileError(file);
        if (bytes.startsWith("\xEF\xBB\xBF"))
            bytes.remove(0, 3);
        const QString text = QString::fromUtf8(bytes);
        bytes = {};  // not needed past here; a large script would hold it twice otherwise
        int line = 1;
        int counted = 0;  // text before this offset has been counted into `line`
        for (const SqlText::Statement &s : SqlText::splitStatements(text, type)) {
            int first = s.start;  // the statement's first character, after leading white space
            while (first < s.end && text[first].isSpace())
                ++first;
            line += int(QStringView(text).mid(counted, first - counted).count(QLatin1Char('\n')));
            counted = first;
            if (!runOne(s.text.toUtf8(), line))
                return error;
        }
        return error;
    }

    SqlDump::StatementSplitter splitter;
    SqlDump::StatementSplitter::Statement statement;
    const auto runAvailable = [&] {
        while (splitter.next(&statement))
            if (!runOne(statement.sql, statement.line))
                return false;
        return true;
    };

    bool first = true;
    while (!file.atEnd()) {
        QByteArray chunk = file.read(kImportChunkBytes);
        if (first && chunk.startsWith("\xEF\xBB\xBF"))
            chunk.remove(0, 3);
        first = false;
        splitter.feed(chunk);
        if (!runAvailable())
            return error;
    }
    if (file.error() != QFileDevice::NoError)
        return fileError(file);
    splitter.finish();
    runAvailable();
    return error;
}

} // namespace DataTransfer
