#include "ui/AboutDialog.h"

#include "db/MySqlClient.h"
#include "db/SqliteClient.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

#if defined(Q_OS_MACOS)
const QLatin1String kPlatform("macos");
#elif defined(Q_OS_WIN)
const QLatin1String kPlatform("windows");
#else
const QLatin1String kPlatform("linux");
#endif

QByteArray resource(const QString &name)
{
    QFile file(QStringLiteral(":/licenses/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QLabel *centered(const QString &text, const char *role, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setAlignment(Qt::AlignHCenter);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (role)
        label->setProperty("role", role);
    return label;
}

}  // namespace

AboutDialog::AboutDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("MAGE について"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 28, 32, 20);
    layout->setSpacing(6);

    auto *icon = new QLabel(this);
    QPixmap pixmap(QStringLiteral(":/app/icon.png"));
    pixmap = pixmap.scaled(QSize(96, 96) * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    pixmap.setDevicePixelRatio(devicePixelRatioF());
    icon->setPixmap(pixmap);
    icon->setAlignment(Qt::AlignHCenter);
    layout->addWidget(icon);
    layout->addSpacing(6);

    auto *name = centered(QStringLiteral("MAGE"), "appName", this);
    name->setObjectName(QStringLiteral("aboutName"));
    layout->addWidget(name);
    auto *version = centered(tr("バージョン %1").arg(QApplication::applicationVersion()), nullptr, this);
    version->setObjectName(QStringLiteral("aboutVersion"));
    layout->addWidget(version);
    layout->addSpacing(6);
    auto *tagline = centered(tr("MySQL・MariaDB・PostgreSQL・SQL Server・SQLite のためのデスクトップクライアント"), nullptr, this);
    layout->addWidget(tagline);
    layout->addSpacing(10);

    auto *qt = centered(tr("Qt %1").arg(QString::fromLatin1(qVersion())), "hint", this);
    qt->setObjectName(QStringLiteral("aboutQtVersion"));
    layout->addWidget(qt);
    auto *client = centered(MySqlClient::clientLibrary(), "hint", this);
    client->setObjectName(QStringLiteral("aboutClientVersion"));
    layout->addWidget(client);
    auto *sqlite = centered(SqliteClient::clientLibrary(), "hint", this);
    sqlite->setObjectName(QStringLiteral("aboutSqliteVersion"));
    layout->addWidget(sqlite);
    layout->addSpacing(14);

    auto *buttons = new QDialogButtonBox(this);
    auto *licenses = buttons->addButton(tr("ライセンス"), QDialogButtonBox::ActionRole);
    licenses->setObjectName(QStringLiteral("aboutLicensesButton"));
    QPushButton *close = buttons->addButton(QDialogButtonBox::Close);
    close->setDefault(true);
    buttons->setCenterButtons(true);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(licenses, &QPushButton::clicked, this, [this] {
        auto *dialog = new LicensesDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
    });
    layout->addWidget(buttons);
    layout->setSizeConstraint(QLayout::SetFixedSize);
}

QList<LicensesDialog::Component> LicensesDialog::components()
{
    QList<Component> list;
    const QJsonArray entries =
        QJsonDocument::fromJson(resource(QStringLiteral("components.json"))).object().value("components").toArray();
    for (const QJsonValue &value : entries) {
        const QJsonObject o = value.toObject();
        const QJsonArray platforms = o.value("platforms").toArray();
        if (!platforms.isEmpty() && !platforms.contains(QJsonValue(QString(kPlatform))))
            continue;
        Component c{o.value("name").toString(), o.value("license").toString(), o.value("note").toString(), {}};
        for (const QJsonValue &file : o.value("files").toArray())
            c.files << file.toString();
        list << c;
    }
    return list;
}

LicensesDialog::LicensesDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("ライセンス"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 12);
    layout->setSpacing(10);
    auto *intro = new QLabel(tr("MAGE と、MAGE に含まれるソフトウェアのライセンスです。"), this);
    intro->setProperty("role", "hint");
    layout->addWidget(intro);

    auto *body = new QHBoxLayout;
    body->setSpacing(10);
    auto *list = new QListWidget(this);
    list->setObjectName(QStringLiteral("licenseList"));
    list->setFixedWidth(230);
    m_text = new QPlainTextEdit(this);
    m_text->setObjectName(QStringLiteral("licenseText"));
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_text->setFont(Theme::monoFont(12));
    body->addWidget(list);
    body->addWidget(m_text, 1);
    layout->addLayout(body, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const QList<Component> all = components();
    for (const Component &c : all) {
        auto *item = new QListWidgetItem(c.name, list);
        item->setToolTip(c.license);
        item->setData(Qt::UserRole, c.license);
    }
    connect(list, &QListWidget::currentRowChanged, this, [this, all](int row) {
        if (row >= 0 && row < all.size())
            display(all.at(row));
    });
    list->setCurrentRow(0);
    resize(860, 600);
}

void LicensesDialog::display(const Component &component)
{
    QString text = QStringLiteral("%1 — %2\n").arg(component.name, component.license);
    if (!component.note.isEmpty())
        text += '\n' + component.note + '\n';
    for (const QString &file : component.files)
        text += '\n' + QString(72, QChar('-')) + QStringLiteral("\n\n") + QString::fromUtf8(resource(file));
    m_text->setPlainText(text);
}
