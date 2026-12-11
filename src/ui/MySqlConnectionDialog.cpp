#include "core/ConnectionStore.h"
#include "db/DbSession.h"
#include "ui/ConnectionDialogs.h"
#include "ui_MySqlConnectionDialog.h"

#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QIntValidator>
#include <QMessageBox>
#include <QUuid>

namespace {
const QStringList SslModes = {sslModeKey(SslMode::Preferred), sslModeKey(SslMode::Disabled), sslModeKey(SslMode::Required),
                              sslModeKey(SslMode::VerifyCa), sslModeKey(SslMode::VerifyIdentity)};
}

bool storeConnection(QWidget *parent, ConnectionStore *store, ConnectionConfig *config)
{
    if (config->id.isEmpty())
        config->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString error;
    if (store->upsert(*config, &error))
        return true;
    QMessageBox::warning(parent, QCoreApplication::translate("MySqlConnectionDialog", "保存できません"), error);
    return false;
}

MySqlConnectionDialog::MySqlConnectionDialog(ConnectionStore *store, ConnectionConfig initial, QWidget *parent)
    : QDialog(parent), ui(new Ui::MySqlConnectionDialog), m_store(store), m_initial(std::move(initial))
{
    ui->setupUi(this);
    setFixedSize(520, 780);
    ui->scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // The same form serves PostgreSQL and SQL Server: host, port, user, password, database, TLS and SSH.
    const QString kind = m_initial.dbType == DbType::PostgreSql ? QStringLiteral("PostgreSQL")
                         : m_initial.dbType == DbType::SqlServer ? QStringLiteral("SQL Server")
                                                                 : QStringLiteral("MySQL");
    setWindowTitle(m_initial.id.isEmpty() ? tr("%1 接続").arg(kind) : tr("%1 接続の編集").arg(kind));
    ui->titleLabel->setText(m_initial.id.isEmpty() ? tr("%1 接続の新規登録").arg(kind) : tr("%1 接続の編集").arg(kind));
    ui->portEdit->setPlaceholderText(QString::number(ConnectionConfig::defaultPort(m_initial.dbType)));

    auto *labelGroup = new QButtonGroup(this);
    labelGroup->setExclusive(true);
    for (auto *b : {ui->labelLocalButton, ui->labelDevelopmentButton, ui->labelStagingButton, ui->labelProductionButton}) {
        b->setCheckable(true);
        labelGroup->addButton(b);
    }

    ui->hostTypeCombo->clear();
    ui->hostTypeCombo->addItems({QStringLiteral("Host/IP"), QStringLiteral("Socket")});
    if (m_initial.dbType == DbType::SqlServer) {
        // SQL Server is reached over TCP only.
        ui->hostTypeCombo->clear();
        ui->hostTypeCombo->addItem(QStringLiteral("Host/IP"));
        ui->hostTypeCombo->setEnabled(false);
    }
    ui->sslModeCombo->clear();
    ui->sslModeCombo->addItems(SslModes);
    ui->sshVersionCombo->clear();
    ui->sshVersionCombo->addItems({QStringLiteral("SSH 0.11"), QStringLiteral("SSH 0.12"), QStringLiteral("SSH 0.9.5")});

    // sizeHint is computed before the QSS padding/arrow are known, so reserve room for them explicitly.
    for (auto *combo : {ui->hostTypeCombo, ui->sshVersionCombo}) {
        int widest = 0;
        for (int i = 0; i < combo->count(); ++i)
            widest = qMax(widest, combo->fontMetrics().horizontalAdvance(combo->itemText(i)));
        combo->setMinimumWidth(widest + 64);
    }
    ui->portEdit->setValidator(new QIntValidator(1, 65535, this));
    ui->sshPortEdit->setValidator(new QIntValidator(1, 65535, this));
    ui->passwordEdit->setEchoMode(QLineEdit::Password);
    ui->sshPasswordEdit->setEchoMode(QLineEdit::Password);

    populate();

    connect(ui->hostTypeCombo, &QComboBox::currentIndexChanged, this, &MySqlConnectionDialog::updateHostType);
    connect(ui->sshToggleButton, &QPushButton::toggled, this, &MySqlConnectionDialog::updateSshEnabled);
    connect(ui->sshUseKeyCheck, &QCheckBox::toggled, this, &MySqlConnectionDialog::updateSshEnabled);

    connect(ui->sslKeyButton, &QPushButton::clicked, this, [this] { pickSslFile(m_keyPath, ui->sslKeyButton, tr("SSL Key を選択")); });
    connect(ui->sslCertButton, &QPushButton::clicked, this, [this] { pickSslFile(m_certPath, ui->sslCertButton, tr("SSL Cert を選択")); });
    connect(ui->sslCaButton, &QPushButton::clicked, this, [this] { pickSslFile(m_caPath, ui->sslCaButton, tr("SSL CA Cert を選択")); });
    connect(ui->sslClearButton, &QToolButton::clicked, this, [this] {
        m_keyPath.clear();
        m_certPath.clear();
        m_caPath.clear();
        showFileName(ui->sslKeyButton, m_keyPath, QStringLiteral("Key…"));
        showFileName(ui->sslCertButton, m_certPath, QStringLiteral("Cert…"));
        showFileName(ui->sslCaButton, m_caPath, QStringLiteral("CA Cert…"));
    });
    connect(ui->sshKeyButton, &QPushButton::clicked, this, [this] {
        const QString start = m_sshKeyPath.isEmpty() ? QDir::homePath() + QStringLiteral("/.ssh") : m_sshKeyPath;
        const QString path = QFileDialog::getOpenFileName(this, tr("秘密鍵を選択"), start);
        if (path.isEmpty())
            return;
        m_sshKeyPath = path;
        showFileName(ui->sshKeyButton, m_sshKeyPath, tr("秘密鍵を読み込む…"));
    });
    connect(ui->sshKeyClearButton, &QToolButton::clicked, this, [this] {
        m_sshKeyPath.clear();
        showFileName(ui->sshKeyButton, m_sshKeyPath, tr("秘密鍵を読み込む…"));
    });

    connect(ui->testButton, &QPushButton::clicked, this, &MySqlConnectionDialog::runTest);
    connect(ui->saveButton, &QPushButton::clicked, this, [this] { submit(Outcome::Saved); });
    connect(ui->connectButton, &QPushButton::clicked, this, [this] { submit(Outcome::SavedAndConnect); });

    ui->nameEdit->setFocus();
}

MySqlConnectionDialog::~MySqlConnectionDialog()
{
    delete m_testSession;
    delete ui;
}

void MySqlConnectionDialog::populate()
{
    const ConnectionConfig &c = m_initial;
    ui->nameEdit->setText(c.name);
    QToolButton *labelButtons[] = {ui->labelLocalButton, ui->labelDevelopmentButton, ui->labelStagingButton,
                                   ui->labelProductionButton};
    labelButtons[static_cast<int>(c.label)]->setChecked(true);

    m_hostText = c.host;
    m_socketText = c.socketPath;
    ui->hostEdit->setText(c.host);
    ui->portEdit->setText(QString::number(c.port));
    ui->userEdit->setText(c.user);
    ui->passwordEdit->setText(c.password);
    ui->databaseEdit->setText(c.database);
    ui->hostTypeCombo->setCurrentIndex(c.hostType == HostType::Socket ? 1 : 0);
    updateHostType();

    ui->sslModeCombo->setCurrentIndex(qMax(0, SslModes.indexOf(sslModeKey(c.ssl.mode))));
    m_keyPath = c.ssl.keyPath;
    m_certPath = c.ssl.certPath;
    m_caPath = c.ssl.caPath;
    showFileName(ui->sslKeyButton, m_keyPath, QStringLiteral("Key…"));
    showFileName(ui->sslCertButton, m_certPath, QStringLiteral("Cert…"));
    showFileName(ui->sslCaButton, m_caPath, QStringLiteral("CA Cert…"));

    ui->sshToggleButton->setChecked(c.ssh.enabled);
    const int versionIndex = ui->sshVersionCombo->findText(c.ssh.version);
    ui->sshVersionCombo->setCurrentIndex(qMax(0, versionIndex));
    ui->sshHostEdit->setText(c.ssh.host);
    ui->sshPortEdit->setText(QString::number(c.ssh.port));
    ui->sshUserEdit->setText(c.ssh.user);
    ui->sshPasswordEdit->setText(c.ssh.password);
    ui->sshUseKeyCheck->setChecked(c.ssh.useKey);
    m_sshKeyPath = c.ssh.keyPath;
    showFileName(ui->sshKeyButton, m_sshKeyPath, tr("秘密鍵を読み込む…"));
    updateSshEnabled();
}

void MySqlConnectionDialog::updateHostType()
{
    const bool socket = ui->hostTypeCombo->currentIndex() == 1;
    if (socket != m_socketMode)
        (m_socketMode ? m_socketText : m_hostText) = ui->hostEdit->text();
    m_socketMode = socket;
    ui->hostEdit->setText(socket ? m_socketText : m_hostText);
    const QString socketHint = m_initial.dbType == DbType::PostgreSql ? QStringLiteral("/var/run/postgresql/.s.PGSQL.5432")
                                                                      : QStringLiteral("/tmp/mysql.sock");
    ui->hostEdit->setPlaceholderText(socket ? socketHint : QStringLiteral("127.0.0.1"));
    ui->portEdit->setEnabled(!socket);
}

void MySqlConnectionDialog::updateSshEnabled()
{
    const bool on = ui->sshToggleButton->isChecked();
    ui->sshVersionCombo->setEnabled(on);
    ui->sshGroup->setEnabled(on);
    const bool key = on && ui->sshUseKeyCheck->isChecked();
    ui->sshKeyButton->setEnabled(key);
    ui->sshKeyClearButton->setEnabled(key);
}

void MySqlConnectionDialog::showFileName(QPushButton *button, const QString &path, const QString &placeholder)
{
    button->setText(path.isEmpty() ? placeholder : QFileInfo(path).fileName());
    button->setToolTip(path);
}

void MySqlConnectionDialog::pickSslFile(QString &path, QPushButton *button, const QString &title)
{
    const QString chosen = QFileDialog::getOpenFileName(this, title, path.isEmpty() ? QDir::homePath() : path);
    if (chosen.isEmpty())
        return;
    path = chosen;
    showFileName(button, path, QString());
}

ConnectionConfig MySqlConnectionDialog::collect() const
{
    ConnectionConfig c;
    c.id = m_initial.id;
    c.group = m_initial.group;
    c.dbType = m_initial.dbType;
    c.name = ui->nameEdit->text().trimmed();
    if (ui->labelDevelopmentButton->isChecked())
        c.label = EnvLabel::Development;
    else if (ui->labelStagingButton->isChecked())
        c.label = EnvLabel::Staging;
    else if (ui->labelProductionButton->isChecked())
        c.label = EnvLabel::Production;
    else
        c.label = EnvLabel::Local;

    const bool socket = ui->hostTypeCombo->currentIndex() == 1;
    c.hostType = socket ? HostType::Socket : HostType::Tcp;
    c.host = (socket ? m_hostText : ui->hostEdit->text()).trimmed();
    c.socketPath = (socket ? ui->hostEdit->text() : m_socketText).trimmed();
    c.port = ui->portEdit->text().isEmpty() ? ConnectionConfig::defaultPort(c.dbType) : ui->portEdit->text().toInt();
    c.user = ui->userEdit->text();
    c.password = ui->passwordEdit->text();
    c.database = ui->databaseEdit->text().trimmed();

    c.ssl.mode = sslModeFromKey(ui->sslModeCombo->currentText()).value_or(SslMode::Preferred);
    c.ssl.keyPath = m_keyPath;
    c.ssl.certPath = m_certPath;
    c.ssl.caPath = m_caPath;

    c.ssh.enabled = ui->sshToggleButton->isChecked();
    c.ssh.version = ui->sshVersionCombo->currentText();
    c.ssh.host = ui->sshHostEdit->text().trimmed();
    c.ssh.port = ui->sshPortEdit->text().isEmpty() ? 22 : ui->sshPortEdit->text().toInt();
    c.ssh.user = ui->sshUserEdit->text();
    c.ssh.password = ui->sshPasswordEdit->text();
    c.ssh.useKey = ui->sshUseKeyCheck->isChecked();
    c.ssh.keyPath = m_sshKeyPath;
    return c;
}

void MySqlConnectionDialog::runTest()
{
    delete m_testSession;
    m_testSession = new DbSession(collect());
    ui->testButton->setEnabled(false);
    m_testSession->open(this, [this](const QString &error) {
        ui->testButton->setEnabled(true);
        if (!error.isEmpty()) {
            QMessageBox::warning(this, tr("接続テスト"), tr("接続できませんでした。\n\n%1").arg(error));
            return;
        }
        const auto &info = m_testSession->serverInfo();
        const QString tls = info.tlsVersion.isEmpty() ? tr("暗号化なし") : info.tlsVersion;
        QMessageBox::information(this, tr("接続テスト"), tr("接続に成功しました。\n\nサーバー: %1\nTLS: %2").arg(info.version, tls));
    });
}

void MySqlConnectionDialog::submit(Outcome outcome)
{
    ConnectionConfig config = collect();
    if (config.name.isEmpty()) {
        QMessageBox::warning(this, tr("入力エラー"), tr("接続名を入力してください。"));
        ui->nameEdit->setFocus();
        return;
    }
    if (config.hostType == HostType::Socket && config.socketPath.isEmpty()) {
        QMessageBox::warning(this, tr("入力エラー"), tr("ソケットのパスを入力してください。"));
        ui->hostEdit->setFocus();
        return;
    }
    if (!storeConnection(this, m_store, &config))
        return;
    m_saved = config;
    m_outcome = outcome;
    accept();
}
