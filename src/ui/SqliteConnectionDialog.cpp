#include "core/ConnectionStore.h"
#include "db/DbSession.h"
#include "ui/ConnectionDialogs.h"

#include <QButtonGroup>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace {

// SQLite opens an empty file as a new database; the dialog makes one so that a connection
// can start from nothing.
bool createEmptyFile(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace

SqliteConnectionDialog::SqliteConnectionDialog(ConnectionStore *store, ConnectionConfig initial, QWidget *parent)
    : QDialog(parent), m_store(store), m_initial(std::move(initial))
{
    setObjectName(QStringLiteral("sqliteConnectionDialog"));
    setWindowTitle(m_initial.id.isEmpty() ? tr("SQLite 接続") : tr("SQLite 接続の編集"));
    setMinimumWidth(520);

    auto *layout = new QVBoxLayout(this);
    auto *title = new QLabel(m_initial.id.isEmpty() ? tr("SQLite 接続の新規登録") : tr("SQLite 接続の編集"), this);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.25);
    titleFont.setBold(true);
    title->setFont(titleFont);
    layout->addWidget(title);

    auto *form = new QFormLayout;
    m_name = new QLineEdit(m_initial.name, this);
    m_name->setObjectName(QStringLiteral("sqliteNameEdit"));
    form->addRow(tr("名前"), m_name);

    auto *labels = new QHBoxLayout;
    m_labels = new QButtonGroup(this);
    for (const EnvLabelInfo &info : envLabels()) {
        auto *button = new QRadioButton(QString::fromLatin1(info.display), this);
        m_labels->addButton(button, int(info.label));
        labels->addWidget(button);
        button->setChecked(info.label == m_initial.label);
    }
    labels->addStretch(1);
    form->addRow(tr("ラベル"), labels);

    m_file = new QLineEdit(m_initial.filePath, this);
    m_file->setObjectName(QStringLiteral("sqliteFileEdit"));
    m_file->setPlaceholderText(QDir::toNativeSeparators(QDir::homePath() + QStringLiteral("/database.sqlite")));
    auto *open = new QPushButton(tr("開く…"), this);
    open->setObjectName(QStringLiteral("sqliteOpenButton"));
    auto *create = new QPushButton(tr("新規作成…"), this);
    create->setObjectName(QStringLiteral("sqliteCreateButton"));
    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(m_file, 1);
    fileRow->addWidget(open);
    fileRow->addWidget(create);
    form->addRow(tr("ファイル"), fileRow);
    layout->addLayout(form);

    auto *buttons = new QHBoxLayout;
    auto *test = new QPushButton(tr("テスト"), this);
    test->setObjectName(QStringLiteral("sqliteTestButton"));
    auto *save = new QPushButton(tr("保存"), this);
    save->setObjectName(QStringLiteral("sqliteSaveButton"));
    auto *connectButton = new QPushButton(tr("接続"), this);
    connectButton->setObjectName(QStringLiteral("sqliteConnectButton"));
    connectButton->setDefault(true);
    auto *cancel = new QPushButton(tr("キャンセル"), this);
    buttons->addWidget(test);
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    buttons->addWidget(connectButton);
    layout->addLayout(buttons);

    const auto startDir = [this] {
        const QString current = m_file->text().trimmed();
        return current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    };
    const auto chose = [this](const QString &path) {
        m_file->setText(QDir::toNativeSeparators(path));
        if (m_name->text().trimmed().isEmpty())
            m_name->setText(QFileInfo(path).completeBaseName());
    };
    const QString filter = tr("SQLite データベース (*.sqlite *.sqlite3 *.db *.db3);;すべてのファイル (*)");
    connect(open, &QPushButton::clicked, this, [this, startDir, chose, filter] {
        const QString path = QFileDialog::getOpenFileName(this, tr("データベースファイルを開く"), startDir(), filter);
        if (!path.isEmpty())
            chose(path);
    });
    connect(create, &QPushButton::clicked, this, [this, startDir, chose, filter] {
        const QString path = QFileDialog::getSaveFileName(this, tr("新しいデータベースファイル"),
                                                          QDir(startDir()).filePath(QStringLiteral("database.sqlite")), filter);
        if (path.isEmpty())
            return;
        // The save dialog has already asked whether to replace an existing file; keep its content.
        QString error;
        if (!QFileInfo::exists(path) && !createEmptyFile(path, &error)) {
            QMessageBox::warning(this, tr("ファイルを作成できません"), error);
            return;
        }
        chose(path);
    });
    connect(test, &QPushButton::clicked, this, &SqliteConnectionDialog::runTest);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, [this] { submit(Outcome::Saved); });
    connect(connectButton, &QPushButton::clicked, this, [this] { submit(Outcome::SavedAndConnect); });

    m_name->setFocus();
}

SqliteConnectionDialog::~SqliteConnectionDialog()
{
    delete m_testSession;
}

ConnectionConfig SqliteConnectionDialog::collect() const
{
    ConnectionConfig c = m_initial;
    c.dbType = DbType::Sqlite;
    c.name = m_name->text().trimmed();
    c.label = m_labels->checkedId() >= 0 ? EnvLabel(m_labels->checkedId()) : EnvLabel::Local;
    c.filePath = QDir::fromNativeSeparators(m_file->text().trimmed());
    c.ssh.enabled = false;
    return c;
}

void SqliteConnectionDialog::runTest()
{
    delete m_testSession;
    m_testSession = new DbSession(collect());
    m_testSession->open(this, [this](const QString &error) {
        if (!error.isEmpty()) {
            QMessageBox::warning(this, tr("接続テスト"), tr("開けませんでした。\n\n%1").arg(error));
            return;
        }
        // The version reads "SQLite 3.51.0" already.
        QMessageBox::information(this, tr("接続テスト"), tr("開けました。\n\n%1").arg(m_testSession->serverInfo().version));
    });
}

void SqliteConnectionDialog::submit(Outcome outcome)
{
    ConnectionConfig config = collect();
    if (config.name.isEmpty()) {
        QMessageBox::warning(this, tr("入力エラー"), tr("接続名を入力してください。"));
        m_name->setFocus();
        return;
    }
    if (config.filePath.isEmpty()) {
        QMessageBox::warning(this, tr("入力エラー"), tr("データベースファイルを選んでください。"));
        m_file->setFocus();
        return;
    }
    if (!storeConnection(this, m_store, &config))
        return;
    m_saved = config;
    m_outcome = outcome;
    accept();
}
