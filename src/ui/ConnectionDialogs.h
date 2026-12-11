#pragma once

#include "core/ConnectionConfig.h"

#include <QDialog>
#include <QWidget>

class ConnectionStore;
class DbSession;
class QButtonGroup;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QStandardItemModel;

namespace Ui {
class ConnectionListWindow;
class NewConnectionDialog;
class MySqlConnectionDialog;
class OpenDatabaseDialog;
}

// S1. SPEC §3.
class ConnectionListWindow : public QWidget {
    Q_OBJECT
public:
    ConnectionListWindow(ConnectionStore *store, QWidget *parent = nullptr);
    ~ConnectionListWindow() override;

    // S2, then S3 for the chosen type.
    void addConnection();

signals:
    void connectRequested(const ConnectionConfig &config);
    void settingsRequested();

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void rebuild();
    void connectById(const QString &id);
    void openEditor(const ConnectionConfig &config);
    void showContextMenu(const QPoint &pos);
    void renameGroup(const QString &key);
    void renameConnection(const QString &id);
    void selectConnection(const QString &id);
    void selectGroup(const QString &key);

    Ui::ConnectionListWindow *ui;
    ConnectionStore *m_store;
    QStandardItemModel *m_model = nullptr;
    QSortFilterProxyModel *m_proxy = nullptr;
};

// S2. SPEC §4. Accepting with MySQL selected means "open S3".
class NewConnectionDialog : public QDialog {
    Q_OBJECT
public:
    NewConnectionDialog(ConnectionStore *store, QWidget *parent = nullptr);
    ~NewConnectionDialog() override;

    DbType selectedType() const;
    // Group created with グループ追加 in this dialog, if any (SPEC §9-7: S3 has no group field,
    // so the new connection is placed in this group).
    QString createdGroup() const { return m_createdGroup; }

private:
    Ui::NewConnectionDialog *ui;
    ConnectionStore *m_store;
    QString m_createdGroup;
};

// What a connection form does once its fields are valid: gives a new connection its id and
// stores it. Shows why and returns false when the store refuses.
bool storeConnection(QWidget *parent, ConnectionStore *store, ConnectionConfig *config);

// S3. SPEC §5. Also used to edit an existing connection.
class MySqlConnectionDialog : public QDialog {
    Q_OBJECT
public:
    enum class Outcome { Cancelled, Saved, SavedAndConnect };

    MySqlConnectionDialog(ConnectionStore *store, ConnectionConfig initial, QWidget *parent = nullptr);
    ~MySqlConnectionDialog() override;

    Outcome outcome() const { return m_outcome; }
    ConnectionConfig savedConfig() const { return m_saved; }

private:
    ConnectionConfig collect() const;
    void populate();
    void updateHostType();
    void updateSshEnabled();
    void pickSslFile(QString &path, QPushButton *button, const QString &title);
    void showFileName(QPushButton *button, const QString &path, const QString &placeholder);
    void runTest();
    void submit(Outcome outcome);

    QString m_hostText;
    QString m_socketText;
    QString m_keyPath;
    QString m_certPath;
    QString m_caPath;
    QString m_sshKeyPath;
    bool m_socketMode = false;

    Ui::MySqlConnectionDialog *ui;
    ConnectionStore *m_store;
    ConnectionConfig m_initial;
    ConnectionConfig m_saved;
    Outcome m_outcome = Outcome::Cancelled;
    DbSession *m_testSession = nullptr;
};

// S3 for SQLite: a name, a label and the database file. Also used to edit an existing connection.
class SqliteConnectionDialog : public QDialog {
    Q_OBJECT
public:
    using Outcome = MySqlConnectionDialog::Outcome;

    SqliteConnectionDialog(ConnectionStore *store, ConnectionConfig initial, QWidget *parent = nullptr);
    ~SqliteConnectionDialog() override;

    Outcome outcome() const { return m_outcome; }
    ConnectionConfig savedConfig() const { return m_saved; }

private:
    ConnectionConfig collect() const;
    void runTest();
    void submit(Outcome outcome);

    ConnectionStore *m_store;
    ConnectionConfig m_initial;
    ConnectionConfig m_saved;
    Outcome m_outcome = Outcome::Cancelled;
    DbSession *m_testSession = nullptr;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_file = nullptr;
    QButtonGroup *m_labels = nullptr;
};

// S4-D. SPEC §6.10.
class OpenDatabaseDialog : public QDialog {
    Q_OBJECT
public:
    OpenDatabaseDialog(DbSession *session, QWidget *parent = nullptr);
    ~OpenDatabaseDialog() override;

    QString selectedDatabase() const { return m_selected; }
    // SQL Server: the database the chosen schema belongs to; empty for the others.
    QString selectedServerDatabase() const { return m_serverDatabase; }

private:
    void reload(const QString &select = {});

    Ui::OpenDatabaseDialog *ui;
    DbSession *m_session;
    QStandardItemModel *m_model = nullptr;
    QSortFilterProxyModel *m_proxy = nullptr;
    QString m_selected;
    QString m_serverDatabase;
    QComboBox *m_serverCombo = nullptr;
};
