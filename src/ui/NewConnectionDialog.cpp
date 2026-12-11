#include "core/ConnectionStore.h"
#include "ui/ConnectionDialogs.h"
#include "ui/Theme.h"
#include "ui_NewConnectionDialog.h"

#include <QButtonGroup>
#include <QInputDialog>
#include <QMessageBox>

NewConnectionDialog::NewConnectionDialog(ConnectionStore *store, QWidget *parent)
    : QDialog(parent), ui(new Ui::NewConnectionDialog), m_store(store)
{
    ui->setupUi(this);

    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    const struct {
        QToolButton *button;
        QColor color;
    } tiles[] = {
        {ui->typeMySqlButton, QColor("#c46a1e")},
        {ui->typePostgresButton, QColor("#3a6aa8")},
        {ui->typeSqliteButton, QColor("#2f8a86")},
        {ui->typeSqlServerButton, QColor("#b23a48")},
    };
    for (const auto &tile : tiles) {
        tile.button->setCheckable(true);
        tile.button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        tile.button->setIcon(Theme::dbTypeIcon(tile.color));
        tile.button->setIconSize(QSize(40, 40));
        group->addButton(tile.button);
    }

    ui->createButton->setEnabled(false);
    connect(group, &QButtonGroup::buttonToggled, this, [this] {
        ui->createButton->setEnabled(ui->typeMySqlButton->isChecked() || ui->typePostgresButton->isChecked()
                                     || ui->typeSqliteButton->isChecked() || ui->typeSqlServerButton->isChecked());
    });

    connect(ui->cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui->createButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(ui->addGroupButton, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("グループ追加"), tr("グループ名"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || name.isEmpty())
            return;
        QString error;
        if (!m_store->addGroup(name, &error)) {
            QMessageBox::warning(this, tr("グループ追加"), error);
            return;
        }
        m_createdGroup = name;
        // The group is the whole action here; the caller shows and selects it in the list.
        reject();
    });
}

NewConnectionDialog::~NewConnectionDialog() { delete ui; }

DbType NewConnectionDialog::selectedType() const
{
    if (ui->typePostgresButton->isChecked())
        return DbType::PostgreSql;
    if (ui->typeSqliteButton->isChecked())
        return DbType::Sqlite;
    if (ui->typeSqlServerButton->isChecked())
        return DbType::SqlServer;
    return DbType::MySql;
}
