#include "ui/ConnectionDialogs.h"

#include "core/SqlDialect.h"
#include "db/DbSession.h"
#include "ui/Theme.h"
#include "ui_OpenDatabaseDialog.h"

#include <QComboBox>
#include <QInputDialog>
#include <QMessageBox>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>

OpenDatabaseDialog::OpenDatabaseDialog(DbSession *session, QWidget *parent)
    : QDialog(parent), ui(new Ui::OpenDatabaseDialog), m_session(session)
{
    ui->setupUi(this);
    resize(440, 420);

    m_model = new QStandardItemModel(this);
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    ui->databaseList->setModel(m_proxy);
    ui->databaseList->setIconSize(QSize(14, 14));

    ui->searchEdit->addAction(Theme::icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
    ui->searchEdit->setFocus();
    ui->openButton->setEnabled(false);

    auto currentName = [this] {
        const QModelIndexList rows = ui->databaseList->selectionModel()->selectedIndexes();
        return rows.isEmpty() ? QString() : rows.first().data().toString();
    };
    auto openCurrent = [this, currentName] {
        const QString name = currentName();
        if (name.isEmpty())
            return;
        m_selected = name;
        if (m_serverCombo)
            m_serverDatabase = m_serverCombo->currentText();
        accept();
    };

    connect(ui->databaseList->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this, currentName] { ui->openButton->setEnabled(!currentName().isEmpty()); });
    connect(ui->databaseList, &QListView::doubleClicked, this, openCurrent);
    connect(ui->openButton, &QPushButton::clicked, this, openCurrent);
    connect(ui->cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui->searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_proxy->setFilterFixedString(text);
        // Keep something selected so that typing a name and pressing Enter opens it.
        if (!ui->databaseList->selectionModel()->hasSelection() && m_proxy->rowCount() > 0)
            ui->databaseList->setCurrentIndex(m_proxy->index(0, 0));
    });
    const DbType type = m_session->config().dbType;
    const QString noun = SqlDialect::databaseNoun(type);
    ui->newDatabaseButton->setVisible(SqlDialect::supports(type, SqlDialect::Feature::CreateDatabase));
    connect(ui->newDatabaseButton, &QPushButton::clicked, this, [this, type, noun] {
        bool ok = false;
        const QString name =
            QInputDialog::getText(this, tr("新しい%1").arg(noun), tr("%1名").arg(noun), QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok || name.isEmpty())
            return;
        m_session->exec(SqlDialect::createDatabase(type, name), this,
                        [this, name, noun](const QueryResult &r) {
                            if (!r.ok()) {
                                QMessageBox::warning(this, tr("%1を作成できません").arg(noun), r.error);
                                return;
                            }
                            ui->searchEdit->clear();
                            reload(name);
                        });
    });

    if (type == DbType::SqlServer) {
        // The "databases" below are schemas; the database they live in is picked here.
        m_serverCombo = new QComboBox(this);
        m_serverCombo->setToolTip(tr("データベース"));
        ui->headerLayout->insertWidget(1, m_serverCombo);
        const QString current = m_session->serverInfo().connectedDatabase;
        m_session->exec(
            SqlDialect::serverDatabases(type), this,
            [this, current](const QueryResult &r) {
                for (const Row &row : r.rows)
                    m_serverCombo->addItem(row.value(0).toString());
                if (m_serverCombo->findText(current) < 0)
                    m_serverCombo->addItem(current);
                m_serverCombo->setCurrentText(current);
                connect(m_serverCombo, &QComboBox::currentTextChanged, this, [this, current](const QString &name) {
                    // CREATE SCHEMA runs in the database the connection is in.
                    ui->newDatabaseButton->setEnabled(name == current);
                    ui->searchEdit->clear();
                    reload(name == current ? QString() : QStringLiteral("dbo"));
                });
                reload();
            },
            false);
        return;
    }
    reload();
}

OpenDatabaseDialog::~OpenDatabaseDialog()
{
    delete ui;
}

void OpenDatabaseDialog::reload(const QString &select)
{
    const QString target = select.isEmpty() ? m_session->database() : select;
    const DbType type = m_session->config().dbType;
    m_session->exec(
        m_serverCombo ? SqlDialect::schemasIn(type, m_serverCombo->currentText()) : SqlDialect::databases(type), this,
        [this, target](const QueryResult &r) {
            m_model->clear();
            if (!r.ok()) {
                QMessageBox::warning(this, tr("%1一覧を取得できません").arg(SqlDialect::databaseNoun(m_session->config().dbType)), r.error);
                return;
            }
            const QFont mono = Theme::monoFont(12);
            for (const Row &row : r.rows) {
                auto *item = new QStandardItem(Theme::icon(QStringLiteral("database")), row.value(0).toString());
                item->setFont(mono);
                item->setEditable(false);
                m_model->appendRow(item);
            }
            const QList<QStandardItem *> found = m_model->findItems(target);
            if (!found.isEmpty()) {
                const QModelIndex index = m_proxy->mapFromSource(found.first()->index());
                ui->databaseList->setCurrentIndex(index);
                ui->databaseList->scrollTo(index);
            }
        },
        false);
}
