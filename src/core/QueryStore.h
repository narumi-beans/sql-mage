#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

struct SavedQuery {
    QString name;
    QString sql;
};

struct HistoryEntry {
    QDateTime executedAt;
    QString sql;
};

// Saved queries and execution history for one connection.
// Stored at <AppDataLocation>/queries/<connectionId>.json.
class QueryStore : public QObject {
    Q_OBJECT
public:
    static constexpr int kHistoryLimit = 500;

    explicit QueryStore(QString filePath, QObject *parent = nullptr);
    static QString filePathFor(const QString &connectionId);

    void load();

    const QList<SavedQuery> &savedQueries() const { return m_saved; }
    const QList<HistoryEntry> &history() const { return m_history; }  // newest first

    void saveQuery(const SavedQuery &query);  // replaces an entry with the same name
    void removeQuery(const QString &name);
    void addHistory(const HistoryEntry &entry);

signals:
    void savedQueriesChanged();
    void historyChanged();

private:
    void persist() const;

    QString m_filePath;
    QList<SavedQuery> m_saved;
    QList<HistoryEntry> m_history;
};
