#include "ui/SettingsDialog.h"

#include "core/AppSettings.h"
#include "core/ConnectionStore.h"
#include "core/QueryStore.h"
#include "ui/AppMenu.h"
#include "ui/Theme.h"
#include "ui/Translations.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

QLabel *hint(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setProperty("role", "hint");
    label->setWordWrap(true);
    return label;
}

int indexOf(SecretLocation location)
{
    return location == SecretLocation::CredentialStore ? 1 : 0;
}

// One tab of the dialog: a label column and a field column.
struct Page {
    QGridLayout *grid;
    int row = 0;

    Page(QTabWidget *tabs, const QString &title)
    {
        auto *widget = new QWidget(tabs);
        grid = new QGridLayout(widget);
        grid->setContentsMargins(24, 22, 24, 16);
        grid->setHorizontalSpacing(16);
        grid->setVerticalSpacing(6);
        grid->setColumnStretch(1, 1);
        grid->setColumnMinimumWidth(1, 320);
        tabs->addTab(widget, title);
    }

    // An empty title leaves the label column empty (a check box carries its own text).
    void add(const QString &title, QWidget *field, QWidget *below = nullptr)
    {
        grid->setRowStretch(row, 0);
        if (!title.isEmpty()) {
            auto *label = new QLabel(title, grid->parentWidget());
            label->setBuddy(field);
            grid->addWidget(label, row, 0, Qt::AlignRight | Qt::AlignVCenter);
        }
        grid->addWidget(field, row++, 1);
        if (below)
            grid->addWidget(below, row++, 1);
        grid->setRowMinimumHeight(row++, 10);
        grid->setRowStretch(row, 1);  // spare height goes below the last row, not between the rows
    }
};

QCheckBox *checkBox(const QString &text, const char *name, QWidget *parent)
{
    auto *box = new QCheckBox(text, parent);
    box->setObjectName(QLatin1String(name));
    return box;
}

QWidget *pathRow(const QString &name, const QString &path, const QString &openTarget, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *label = new QLabel(path, row);
    label->setObjectName(name + QStringLiteral("PathLabel"));
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    auto *open = new QPushButton(SettingsDialog::tr("開く"), row);
    open->setObjectName(QStringLiteral("open%1Button").arg(name[0].toUpper() + name.mid(1)));
    QObject::connect(open, &QPushButton::clicked, row, [openTarget] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(openTarget));
    });
    layout->addWidget(label, 1);
    layout->addWidget(open);
    return row;
}

}  // namespace

SettingsDialog::SettingsDialog(ConnectionStore *store, Hooks hooks, QWidget *parent)
    : QDialog(parent), m_store(store), m_hooks(std::move(hooks))
{
    setWindowTitle(tr("設定"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 8, 0, 12);
    auto *tabs = new QTabWidget(this);
    tabs->setObjectName(QStringLiteral("settingsTabs"));
    outer->addWidget(tabs);

    Page general(tabs, tr("一般"));
    Page table(tabs, tr("テーブル"));
    Page editor(tabs, tr("エディタ"));
    Page safe(tabs, tr("セーフモード"));
    Page keymap(tabs, tr("キーマップ"));
    Page storage(tabs, tr("保存場所"));

    m_language = new QComboBox(this);
    m_language->setObjectName(QStringLiteral("languageCombo"));
    m_language->addItem(tr("システムに合わせる"), QString());
    for (const Translations::Language &language : Translations::languages())
        m_language->addItem(language.nativeName, language.code);
    m_language->setCurrentIndex(qMax(0, m_language->findData(AppSettings::language())));
    auto *restartRow = new QWidget(this);
    auto *restartLayout = new QHBoxLayout(restartRow);
    restartLayout->setContentsMargins(0, 0, 0, 0);
    m_restartHint = hint(QString(), restartRow);
    m_restartHint->setObjectName(QStringLiteral("restartHint"));
    m_restart = new QPushButton(tr("今すぐ再起動"), restartRow);
    m_restart->setObjectName(QStringLiteral("restartButton"));
    restartLayout->addWidget(m_restartHint, 1);
    restartLayout->addWidget(m_restart);
    general.add(tr("言語"), m_language, restartRow);

    m_theme = new QComboBox(this);
    m_theme->setObjectName(QStringLiteral("themeCombo"));
    m_theme->addItem(tr("ライト"), int(Theme::Mode::Light));
    m_theme->addItem(tr("ダーク"), int(Theme::Mode::Dark));
    general.add(tr("テーマ"), m_theme);
    auto *footerMage = checkBox(tr("フッターに Narumi ちゃんを表示する"), "footerMageCheck", this);
    footerMage->setChecked(AppSettings::footerMage());
    general.add({}, footerMage);

    m_secrets = new QComboBox(this);
    m_secrets->setObjectName(QStringLiteral("secretsCombo"));
    m_secrets->addItem(tr("connections.json（既定）"));
    m_secrets->addItem(tr("OS の資格情報ストア"));
    m_secrets->setCurrentIndex(indexOf(m_store->secretLocation()));
    general.add(tr("パスワードの保存先"), m_secrets,
                hint(tr("connections.json には平文で保存します（読み書きできるのは所有者だけです）。"
                        "資格情報ストアは macOS のキーチェーン、Windows の資格情報マネージャー、Linux の Secret Service です。"
                        "切り替えると、保存済みのパスワードをすべて移します。"
                        "署名のないビルドでは、macOS がキーチェーンへのアクセス許可を求めることがあります。"),
                     this));

    auto *pageSize = new QComboBox(this);
    pageSize->setObjectName(QStringLiteral("pageSizeCombo"));
    for (int rows : AppSettings::kPageSizes)
        pageSize->addItem(QLocale().toString(rows), rows);
    pageSize->setCurrentIndex(pageSize->findData(AppSettings::pageSize()));
    table.add(tr("ページあたりの行数"), pageSize, hint(tr("次にデータを読み込むときから反映されます。"), this));
    auto *confirmDelete = checkBox(tr("削除前に確認する"), "confirmDeleteCheck", this);
    confirmDelete->setChecked(AppSettings::confirmRowDelete());
    table.add({}, confirmDelete);

    m_fontSize = new QDoubleSpinBox(this);
    m_fontSize->setObjectName(QStringLiteral("settingsFontSizeSpin"));
    m_fontSize->setRange(AppSettings::kMinEditorFontSize, AppSettings::kMaxEditorFontSize);
    m_fontSize->setDecimals(1);
    m_fontSize->setSingleStep(0.5);
    m_fontSize->setSuffix(QStringLiteral(" px"));
    editor.add(tr("フォントサイズ"), m_fontSize);
    m_wrap = checkBox(tr("行の折り返し"), "settingsWrapCheck", this);
    m_whitespace = checkBox(tr("不可視文字の表示"), "settingsWhitespaceCheck", this);
    m_highlight = checkBox(tr("現在の行を強調"), "settingsHighlightCheck", this);
    editor.add({}, m_wrap);
    editor.add({}, m_whitespace);
    editor.add({}, m_highlight);
    m_indent = new QComboBox(this);
    m_indent->setObjectName(QStringLiteral("settingsIndentCombo"));
    for (const auto &item : QList<QPair<QString, int>>{{tr("スペース 2"), 2}, {tr("スペース 4"), 4}, {tr("スペース 8"), 8}, {tr("タブ"), 0}})
        m_indent->addItem(item.first, item.second);
    editor.add(tr("整形のインデント"), m_indent);

    m_rowLimit = new QSpinBox(this);
    m_rowLimit->setObjectName(QStringLiteral("rowLimitSpin"));
    m_rowLimit->setRange(0, AppSettings::kMaxResultRowLimit);
    m_rowLimit->setSpecialValueText(tr("制限なし"));
    m_rowLimit->setSingleStep(1000);
    m_rowLimit->setGroupSeparatorShown(true);
    m_rowLimit->setSuffix(tr(" 行"));
    m_rowLimit->setKeyboardTracking(false);  // a limit below the minimum is raised: not while typing
    editor.add(tr("クエリ結果の最大行数"), m_rowLimit, hint(tr("クエリタブは、これを超える行を読み込みません。"), this));
    auto *completion = checkBox(tr("補完を有効にする"), "completionCheck", this);
    completion->setChecked(AppSettings::completionEnabled());
    editor.add({}, completion);
    showEditorSettings();

    auto *safeMode = new QComboBox(this);
    safeMode->setObjectName(QStringLiteral("safeModeCombo"));
    safeMode->addItem(tr("無効"), int(AppSettings::SafeMode::Off));
    safeMode->addItem(tr("破壊的な文を確認"), int(AppSettings::SafeMode::Confirm));
    safeMode->addItem(tr("読み取り専用"), int(AppSettings::SafeMode::ReadOnly));
    safeMode->setCurrentIndex(safeMode->findData(int(AppSettings::safeMode())));
    safe.add(tr("レベル"), safeMode,
             hint(tr("クエリタブの実行に適用します。確認: WHERE のない UPDATE / DELETE、DROP、TRUNCATE、ALTER ... DROP を"
                     "実行する前に確認します。読み取り専用: SELECT、SHOW、DESCRIBE、EXPLAIN、USE、SET 以外は送信しません。"
                     "テーブルタブのコミットには影響しません。"),
                  this));

    auto *keys = new QTableWidget(this);
    keys->setObjectName(QStringLiteral("keymapTable"));
    keys->setColumnCount(2);
    keys->setHorizontalHeaderLabels({tr("コマンド"), tr("ショートカット")});
    keys->verticalHeader()->hide();
    keys->setEditTriggers(QAbstractItemView::NoEditTriggers);
    keys->setSelectionMode(QAbstractItemView::NoSelection);
    keys->horizontalHeader()->setStretchLastSection(true);
    keys->setMinimumSize(460, 300);
    for (const MenuEntry &entry : AppMenu::table()) {
#ifndef Q_OS_MACOS
        if (entry.flags & MenuEntry::MacOnly)
            continue;
#endif
        QString name = QCoreApplication::translate("AppMenu", entry.label);
        if (entry.submenu)
            name = QCoreApplication::translate("AppMenu", entry.submenu) + QStringLiteral(" › ") + name;
        QStringList shortcuts;
        for (const QKeySequence &key : entry.keys)
            shortcuts << key.toString(QKeySequence::NativeText);
        const int row = keys->rowCount();
        keys->insertRow(row);
        keys->setItem(row, 0, new QTableWidgetItem(name));
        keys->setItem(row, 1, new QTableWidgetItem(shortcuts.join(QStringLiteral(", "))));
    }
    keys->resizeColumnToContents(0);
    keymap.grid->addWidget(keys, 0, 0, 1, 2);

    const QString queries = QFileInfo(QueryStore::filePathFor(QStringLiteral("x"))).absolutePath();
    const QString settingsPath = QSettings().fileName();
    storage.add(tr("接続"), pathRow(QStringLiteral("connections"), m_store->filePath(), QFileInfo(m_store->filePath()).absolutePath(), this));
    storage.add(tr("保存したクエリ"), pathRow(QStringLiteral("queries"), queries, queries, this));
    storage.add(tr("設定"), pathRow(QStringLiteral("settings"), settingsPath, QFileInfo(settingsPath).absolutePath(), this));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(24, 0, 24, 0);
    buttonRow->addWidget(buttons);
    outer->addLayout(buttonRow);

    connect(m_language, &QComboBox::currentIndexChanged, this, [this] {
        AppSettings::setLanguage(m_language->currentData().toString());
        updateRestartRow();
    });
    connect(m_restart, &QPushButton::clicked, this, [this] {
        const QString blocker = m_hooks.restartBlocker ? m_hooks.restartBlocker() : QString();
        if (!blocker.isEmpty())
            QMessageBox::information(this, tr("再起動できません"), blocker);
        else if (m_hooks.restart)
            m_hooks.restart();
    });

    const auto showTheme = [this] {
        const QSignalBlocker blocker(m_theme);
        m_theme->setCurrentIndex(m_theme->findData(int(Theme::instance().mode())));
    };
    showTheme();
    connect(&Theme::instance(), &Theme::changed, this, showTheme);
    connect(m_theme, &QComboBox::currentIndexChanged, this,
            [this] { Theme::instance().apply(Theme::Mode(m_theme->currentData().toInt())); });

    connect(m_secrets, &QComboBox::currentIndexChanged, this, &SettingsDialog::moveSecrets);
    connect(footerMage, &QCheckBox::toggled, this, [](bool on) { AppSettings::setFooterMage(on); });

    connect(pageSize, &QComboBox::currentIndexChanged, this, [pageSize] { AppSettings::setPageSize(pageSize->currentData().toInt()); });
    connect(confirmDelete, &QCheckBox::toggled, this, [](bool on) { AppSettings::setConfirmRowDelete(on); });
    connect(completion, &QCheckBox::toggled, this, [](bool on) { AppSettings::setCompletionEnabled(on); });
    connect(safeMode, &QComboBox::currentIndexChanged, this,
            [safeMode] { AppSettings::setSafeMode(AppSettings::SafeMode(safeMode->currentData().toInt())); });

    // The editors' own menus write the same settings; this page follows them and they follow it.
    connect(m_fontSize, &QDoubleSpinBox::valueChanged, this, [](double pixels) { AppSettings::setEditorFontSize(pixels); });
    connect(m_wrap, &QCheckBox::toggled, this, [](bool on) { AppSettings::setEditorWrap(on); });
    connect(m_whitespace, &QCheckBox::toggled, this, [](bool on) { AppSettings::setEditorShowWhitespace(on); });
    connect(m_highlight, &QCheckBox::toggled, this, [](bool on) { AppSettings::setEditorHighlightLine(on); });
    connect(m_indent, &QComboBox::currentIndexChanged, this, [this] { AppSettings::setFormatIndent(m_indent->currentData().toInt()); });
    connect(m_rowLimit, &QSpinBox::valueChanged, this, [](int rows) { AppSettings::setResultRowLimit(rows); });
    connect(&AppSettings::notifier(), &AppSettings::Notifier::changed, this, &SettingsDialog::showEditorSettings);

    updateRestartRow();
    outer->setSizeConstraint(QLayout::SetFixedSize);
}

void SettingsDialog::showEditorSettings()
{
    const QSignalBlocker blockers[] = {QSignalBlocker(m_fontSize), QSignalBlocker(m_wrap), QSignalBlocker(m_whitespace),
                                       QSignalBlocker(m_highlight), QSignalBlocker(m_indent), QSignalBlocker(m_rowLimit)};
    m_fontSize->setValue(AppSettings::editorFontSize());
    m_wrap->setChecked(AppSettings::editorWrap());
    m_whitespace->setChecked(AppSettings::editorShowWhitespace());
    m_highlight->setChecked(AppSettings::editorHighlightLine());
    m_indent->setCurrentIndex(m_indent->findData(AppSettings::formatIndent()));
    m_rowLimit->setValue(AppSettings::resultRowLimit());
}

void SettingsDialog::updateRestartRow()
{
    const bool pending = AppSettings::language() != m_hooks.startupLanguage;
    m_restartHint->setText(pending ? tr("言語の変更は再起動後に反映されます。") : tr("言語は再起動後に切り替わります。"));
    m_restart->setVisible(pending);
}

void SettingsDialog::moveSecrets(int index)
{
    const SecretLocation target = index == 1 ? SecretLocation::CredentialStore : SecretLocation::File;
    if (target == m_store->secretLocation())
        return;
    QString error;
    const bool clean = m_store->moveSecrets(
        target, [target] { AppSettings::setUseKeychain(target == SecretLocation::CredentialStore); }, &error);
    if (m_store->secretLocation() != target) {
        const QSignalBlocker blocker(m_secrets);
        m_secrets->setCurrentIndex(indexOf(m_store->secretLocation()));
        QMessageBox::warning(this, tr("保存先を変更できません"),
                             tr("パスワードはこれまでの場所に残したままです。保存先は変更していません。\n\n%1").arg(error));
    } else if (!clean) {
        QMessageBox::warning(this, tr("パスワードの保存先"),
                             tr("保存先は変更しましたが、古い場所のパスワードを消せませんでした。\n\n%1").arg(error));
    }
}
