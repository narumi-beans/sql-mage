#pragma once

#include "core/QueryResult.h"

#include <QList>
#include <QObject>
#include <QPair>

class QPlainTextEdit;
class WorkspaceContext;
namespace Ui { class MainWindow; }

// SPEC §6.9: 詳細 (row values / table info) and アシスタント.
class RightPane : public QObject {
    Q_OBJECT
public:
    RightPane(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent = nullptr);

    void showDetailsTab();

private:
    void showRow(const QStringList &columns, const Row &values);
    void showTableInfo(const QString &table);
    void showEmpty();
    void applySearch();
    void clearForm();
    void addField(const QString &name, const QVariant &value, const QString &placeholder = QString());
    void sendQuestion();

    Ui::MainWindow *ui;
    WorkspaceContext *m_ctx;
    QString m_database;
    QString m_table;
    bool m_rowSelected = false;
    quint64 m_infoRequest = 0;
    QList<QPair<QString, QWidget *>> m_fields;  // column name -> field container (for search)
    QPlainTextEdit *m_transcript = nullptr;
};
