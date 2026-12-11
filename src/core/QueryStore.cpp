#include "core/QueryStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

QueryStore::QueryStore(QString filePath, QObject *parent)
    : QObject(parent), m_filePath(std::move(filePath))
{
}

QString QueryStore::filePathFor(const QString &connectionId)
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/queries/") + connectionId + QStringLiteral(".json");
}

void QueryStore::load()
{
    m_saved.clear();
    m_history.clear();
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    for (const QJsonValue &v : root.value("saved").toArray()) {
        const QJsonObject o = v.toObject();
        m_saved << SavedQuery{o.value("name").toString(), o.value("sql").toString()};
    }
    for (const QJsonValue &v : root.value("history").toArray()) {
        const QJsonObject o = v.toObject();
        m_history << HistoryEntry{QDateTime::fromString(o.value("at").toString(), Qt::ISODate), o.value("sql").toString()};
    }
}

void QueryStore::saveQuery(const SavedQuery &query)
{
    removeQuery(query.name);
    m_saved.prepend(query);
    persist();
    emit savedQueriesChanged();
}

void QueryStore::removeQuery(const QString &name)
{
    const auto before = m_saved.size();
    m_saved.erase(std::remove_if(m_saved.begin(), m_saved.end(), [&](const SavedQuery &q) { return q.name == name; }),
                  m_saved.end());
    if (m_saved.size() != before) {
        persist();
        emit savedQueriesChanged();
    }
}

void QueryStore::addHistory(const HistoryEntry &entry)
{
    m_history.prepend(entry);
    while (m_history.size() > kHistoryLimit)
        m_history.removeLast();
    persist();
    emit historyChanged();
}

void QueryStore::persist() const
{
    QDir().mkpath(QFileInfo(m_filePath).absolutePath());
    QJsonArray saved;
    for (const auto &q : m_saved)
        saved << QJsonObject{{"name", q.name}, {"sql", q.sql}};
    QJsonArray history;
    for (const auto &h : m_history)
        history << QJsonObject{{"at", h.executedAt.toString(Qt::ISODate)}, {"sql", h.sql}};
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(QJsonObject{{"saved", saved}, {"history", history}}).toJson(QJsonDocument::Compact));
    file.commit();
}
