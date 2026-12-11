#pragma once

#include "core/RowFormat.h"

#include <QObject>
#include <QString>
#include <QStringList>

// User preferences kept in QSettings. Every preference of the application is listed here.
namespace AppSettings {

// Emits changed() after a setter that open editors show; they refresh from the getters.
class Notifier : public QObject {
    Q_OBJECT
signals:
    void changed();
};
Notifier &notifier();

// UI language code as in Translations::languages(); empty means "follow the system".
QString language();
void setLanguage(const QString &code);

bool darkTheme();
void setDarkTheme(bool dark);

// Upper bound on the rows a query tab keeps in memory; the rest of the result is discarded.
// 0 means no limit.
constexpr int kDefaultResultRowLimit = 10000;
constexpr int kMinResultRowLimit = 100;
constexpr int kMaxResultRowLimit = 1000000;
int resultRowLimit();
void setResultRowLimit(int rows);

// SQL editor display. The defaults are how the editor looked before these were settings.
constexpr qreal kDefaultEditorFontSize = 12.5;
constexpr qreal kMinEditorFontSize = 9;
constexpr qreal kMaxEditorFontSize = 28;
qreal editorFontSize();
void setEditorFontSize(qreal pixels);
bool editorWrap();
void setEditorWrap(bool on);
bool editorShowWhitespace();
void setEditorShowWhitespace(bool on);
bool editorHighlightLine();
void setEditorHighlightLine(bool on);

// One indentation step of 整形: 2, 4 or 8 spaces, or 0 for a tab.
constexpr int kDefaultFormatIndent = 4;
int formatIndent();
void setFormatIndent(int spaces);

// Rows per page of a table tab; read when a page is loaded.
constexpr int kPageSizes[] = {100, 300, 500, 1000};
constexpr int kDefaultPageSize = 300;
int pageSize();
void setPageSize(int rows);

// Ask before 行を削除 marks rows for deletion in a table tab.
bool confirmRowDelete();
void setConfirmRowDelete(bool on);

// Offer completions while typing SQL.
bool completionEnabled();
void setCompletionEnabled(bool on);

// The sprite that walks along the footer of the windows.
bool footerMage();
void setFooterMage(bool on);

// What SqlEditorTab::run lets through: Confirm asks before statements that destroy data, ReadOnly sends
// nothing that changes it.
enum class SafeMode { Off, Confirm, ReadOnly };
SafeMode safeMode();
void setSafeMode(SafeMode mode);

// The last choices of the data export dialog. The column subset and the table are per export.
RowFormat exportFormat();  // Csv, Json or Insert
void setExportFormat(RowFormat format);
ExportOptions exportOptions();
void setExportOptions(const ExportOptions &options);

// The SQL files opened or saved last, newest first.
constexpr int kRecentSqlFileLimit = 10;
QStringList recentSqlFiles();
void addRecentSqlFile(const QString &path);
void removeRecentSqlFile(const QString &path);
void clearRecentSqlFiles();

// Tables kept at the top of the sidebar list, per connection and database.
QStringList pinnedTables(const QString &connectionId, const QString &database);
void setPinnedTables(const QString &connectionId, const QString &database, const QStringList &tables);

// Passwords go to the OS credential store instead of connections.json.
bool useKeychain();
void setUseKeychain(bool on);

}  // namespace AppSettings
