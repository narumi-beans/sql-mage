#include "core/AppSettings.h"

#include <QFileInfo>
#include <QSettings>
#include <algorithm>
#include <iterator>

namespace AppSettings {

Notifier &notifier()
{
    static Notifier instance;
    return instance;
}

QString language()
{
    return QSettings().value(QStringLiteral("language")).toString();
}

void setLanguage(const QString &code)
{
    QSettings().setValue(QStringLiteral("language"), code);
}

bool darkTheme()
{
    return QSettings().value(QStringLiteral("theme"), QStringLiteral("dark")).toString() != QLatin1String("light");
}

void setDarkTheme(bool dark)
{
    QSettings().setValue(QStringLiteral("theme"), dark ? QStringLiteral("dark") : QStringLiteral("light"));
}

int resultRowLimit()
{
    const int rows = QSettings().value(QStringLiteral("resultRowLimit"), kDefaultResultRowLimit).toInt();
    if (rows == 0)
        return 0;
    return rows > 0 ? qBound(kMinResultRowLimit, rows, kMaxResultRowLimit) : kDefaultResultRowLimit;
}

void setResultRowLimit(int rows)
{
    QSettings().setValue(QStringLiteral("resultRowLimit"),
                         rows <= 0 ? 0 : qBound(kMinResultRowLimit, rows, kMaxResultRowLimit));
    emit notifier().changed();
}

qreal editorFontSize()
{
    const qreal size = QSettings().value(QStringLiteral("editorFontSize"), kDefaultEditorFontSize).toReal();
    return qBound(kMinEditorFontSize, size, kMaxEditorFontSize);
}

void setEditorFontSize(qreal pixels)
{
    QSettings().setValue(QStringLiteral("editorFontSize"), qBound(kMinEditorFontSize, pixels, kMaxEditorFontSize));
    emit notifier().changed();
}

bool editorWrap()
{
    return QSettings().value(QStringLiteral("editorWrap"), false).toBool();
}

void setEditorWrap(bool on)
{
    QSettings().setValue(QStringLiteral("editorWrap"), on);
    emit notifier().changed();
}

bool editorShowWhitespace()
{
    return QSettings().value(QStringLiteral("editorShowWhitespace"), false).toBool();
}

void setEditorShowWhitespace(bool on)
{
    QSettings().setValue(QStringLiteral("editorShowWhitespace"), on);
    emit notifier().changed();
}

bool editorHighlightLine()
{
    return QSettings().value(QStringLiteral("editorHighlightLine"), true).toBool();
}

void setEditorHighlightLine(bool on)
{
    QSettings().setValue(QStringLiteral("editorHighlightLine"), on);
    emit notifier().changed();
}

int formatIndent()
{
    const int spaces = QSettings().value(QStringLiteral("formatIndent"), kDefaultFormatIndent).toInt();
    return spaces == 0 || spaces == 2 || spaces == 8 ? spaces : kDefaultFormatIndent;
}

void setFormatIndent(int spaces)
{
    QSettings().setValue(QStringLiteral("formatIndent"), spaces);
    emit notifier().changed();
}

int pageSize()
{
    const int rows = QSettings().value(QStringLiteral("pageSize"), kDefaultPageSize).toInt();
    return std::find(std::begin(kPageSizes), std::end(kPageSizes), rows) != std::end(kPageSizes) ? rows : kDefaultPageSize;
}

void setPageSize(int rows)
{
    QSettings().setValue(QStringLiteral("pageSize"), rows);
}

bool confirmRowDelete()
{
    return QSettings().value(QStringLiteral("confirmRowDelete"), true).toBool();
}

void setConfirmRowDelete(bool on)
{
    QSettings().setValue(QStringLiteral("confirmRowDelete"), on);
}

bool completionEnabled()
{
    return QSettings().value(QStringLiteral("completionEnabled"), true).toBool();
}

void setCompletionEnabled(bool on)
{
    QSettings().setValue(QStringLiteral("completionEnabled"), on);
}

bool footerMage()
{
    return QSettings().value(QStringLiteral("footerMage"), true).toBool();
}

void setFooterMage(bool on)
{
    QSettings().setValue(QStringLiteral("footerMage"), on);
    emit notifier().changed();
}

SafeMode safeMode()
{
    const int mode = QSettings().value(QStringLiteral("safeMode"), int(SafeMode::Off)).toInt();
    return mode == int(SafeMode::Confirm) || mode == int(SafeMode::ReadOnly) ? SafeMode(mode) : SafeMode::Off;
}

void setSafeMode(SafeMode mode)
{
    QSettings().setValue(QStringLiteral("safeMode"), int(mode));
}

RowFormat exportFormat()
{
    const int format = QSettings().value(QStringLiteral("export/format"), int(RowFormat::Csv)).toInt();
    return format == int(RowFormat::Json) || format == int(RowFormat::Insert) ? RowFormat(format) : RowFormat::Csv;
}

void setExportFormat(RowFormat format)
{
    QSettings().setValue(QStringLiteral("export/format"), int(format));
}

ExportOptions exportOptions()
{
    const QSettings s;
    ExportOptions o;
    const QString delimiter = s.value(QStringLiteral("export/delimiter"), QString(o.delimiter)).toString();
    if (!delimiter.isEmpty())
        o.delimiter = delimiter.front();
    // An empty string is the saved "no quote".
    const QString quote = s.value(QStringLiteral("export/quote"), QString(o.quote)).toString();
    o.quote = quote.isEmpty() ? QChar() : quote.front();
    o.header = s.value(QStringLiteral("export/header"), o.header).toBool();
    const int nullText = s.value(QStringLiteral("export/null"), int(o.nullText)).toInt();
    if (nullText >= int(ExportOptions::NullText::Empty) && nullText <= int(ExportOptions::NullText::Backslash))
        o.nullText = ExportOptions::NullText(nullText);
    o.crlf = s.value(QStringLiteral("export/crlf"), o.crlf).toBool();
    o.bom = s.value(QStringLiteral("export/bom"), o.bom).toBool();
    return o;
}

void setExportOptions(const ExportOptions &o)
{
    QSettings s;
    s.setValue(QStringLiteral("export/delimiter"), QString(o.delimiter));
    s.setValue(QStringLiteral("export/quote"), o.quote.isNull() ? QString() : QString(o.quote));
    s.setValue(QStringLiteral("export/header"), o.header);
    s.setValue(QStringLiteral("export/null"), int(o.nullText));
    s.setValue(QStringLiteral("export/crlf"), o.crlf);
    s.setValue(QStringLiteral("export/bom"), o.bom);
}

bool useKeychain()
{
    return QSettings().value(QStringLiteral("useKeychain"), false).toBool();
}

void setUseKeychain(bool on)
{
    QSettings().setValue(QStringLiteral("useKeychain"), on);
}

QStringList recentSqlFiles()
{
    return QSettings().value(QStringLiteral("recentSqlFiles")).toStringList();
}

void addRecentSqlFile(const QString &path)
{
    QStringList files = recentSqlFiles();
    const QString absolute = QFileInfo(path).absoluteFilePath();
    files.removeAll(absolute);
    files.prepend(absolute);
    while (files.size() > kRecentSqlFileLimit)
        files.removeLast();
    QSettings().setValue(QStringLiteral("recentSqlFiles"), files);
}

void removeRecentSqlFile(const QString &path)
{
    QStringList files = recentSqlFiles();
    files.removeAll(QFileInfo(path).absoluteFilePath());
    QSettings().setValue(QStringLiteral("recentSqlFiles"), files);
}

void clearRecentSqlFiles()
{
    QSettings().remove(QStringLiteral("recentSqlFiles"));
}

QStringList pinnedTables(const QString &connectionId, const QString &database)
{
    return QSettings().value(QStringLiteral("pinnedTables/%1/%2").arg(connectionId, database)).toStringList();
}

void setPinnedTables(const QString &connectionId, const QString &database, const QStringList &tables)
{
    const QString key = QStringLiteral("pinnedTables/%1/%2").arg(connectionId, database);
    if (tables.isEmpty())
        QSettings().remove(key);
    else
        QSettings().setValue(key, tables);
}

}  // namespace AppSettings
