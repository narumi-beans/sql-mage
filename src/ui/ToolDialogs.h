#pragma once

#include "core/QueryStore.h"

#include <QDialog>
#include <QList>

class DbSession;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;
class QTimer;

// SHOW FULL PROCESSLIST of the connection's server, with KILL for the selected row.
class ProcessListDialog : public QDialog {
    Q_OBJECT
public:
    explicit ProcessListDialog(DbSession *session, QWidget *parent = nullptr);

private:
    void refresh();
    void killSelected();
    void updateButtons();
    quint64 selectedId() const;

    DbSession *m_session;
    QTableWidget *m_table;
    QPushButton *m_kill;
    QCheckBox *m_auto;
    QLabel *m_status;
    QTimer *m_timer;
    bool m_loading = false;
};

// Looks for a text in every character column of every table of the current database, one
// bounded query per column, and lists the columns that hold it as the answers arrive.
class DatabaseSearchDialog : public QDialog {
    Q_OBJECT
public:
    static constexpr int kHitCap = 10000;  // the count stops here: the column is hot enough

    explicit DatabaseSearchDialog(DbSession *session, QWidget *parent = nullptr);

signals:
    void resultActivated(const QString &table, const QString &column, const QString &value, bool exact);

private:
    void start();
    void step(quint64 run);
    void setRunning(bool running);

    DbSession *m_session;
    QLineEdit *m_edit;
    QComboBox *m_mode;
    QPushButton *m_search;
    QPushButton *m_stop;
    QTableWidget *m_results;
    QLabel *m_status;
    quint64 m_run = 0;  // a callback of an older run is dropped
    QString m_database;
    QString m_text;
    bool m_exact = false;
    QList<QPair<QString, QString>> m_columns;  // table, column
    int m_next = 0;
    int m_hitColumns = 0;
};

// A search field over the tables and saved queries; Enter opens the chosen one.
class QuickOpenDialog : public QDialog {
    Q_OBJECT
public:
    QuickOpenDialog(const QStringList &tables, const QList<SavedQuery> &queries, QWidget *parent = nullptr);

signals:
    void tableChosen(const QString &table);
    void queryChosen(const QString &sql);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void applyFilter(const QString &text);
    void choose();

    QLineEdit *m_edit;
    QListWidget *m_list;
};
