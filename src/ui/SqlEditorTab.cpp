#include "ui/SqlEditorTab.h"

#include "core/AppSettings.h"
#include "core/RowFormat.h"
#include "core/SqlText.h"
#include "db/DataTransfer.h"
#include "ui/CodeEditor.h"
#include "ui/EditCommands.h"
#include "ui/FindBar.h"
#include "ui/SqlCompleter.h"
#include "ui/Theme.h"
#include "ui/TransferUi.h"
#include "ui/WorkspaceContext.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabBar>
#include <QTableView>
#include <QTextDocumentFragment>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <algorithm>

namespace {

constexpr int kMaxCellChars = 500;

QPushButton *makeButton(const QString &name, const QString &text, QWidget *parent)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(name);
    b->setAutoDefault(false);
    return b;
}

QToolButton *makeMenuButton(const QString &name, const QString &icon, const QString &tooltip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(name);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setMenu(new QMenu(b));
    b->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
    Theme::setIconButton(b, icon, tooltip);
    return b;
}

QIcon runIcon()
{
    // The run button is a primary (highlight-filled) button, so its glyph is white
    // when enabled; the theme engine renders QIcon::Selected in white.
    const QIcon themed = Theme::icon(QStringLiteral("play"));
    QIcon icon;
    for (qreal dpr : {1.0, 2.0}) {
        icon.addPixmap(themed.pixmap(QSize(10, 10), dpr, QIcon::Selected), QIcon::Normal);
        icon.addPixmap(themed.pixmap(QSize(10, 10), dpr, QIcon::Disabled), QIcon::Disabled);
    }
    return icon;
}

} // namespace

void SqlResultModel::setResult(const QueryResult &result)
{
    beginResetModel();
    m_result = result;
    endResetModel();
}

void SqlResultModel::clear()
{
    setResult({});
}

int SqlResultModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_result.rows.size());
}

int SqlResultModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_result.columns.size());
}

QVariant SqlResultModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const QVariant cell = m_result.rows.at(index.row()).value(index.column());
    const QString placeholder = RowFormatter::placeholder(cell);
    const bool isPlaceholder = !placeholder.isEmpty();
    switch (role) {
    case Qt::DisplayRole: {
        if (isPlaceholder)
            return placeholder;
        QString text = RowFormatter::displayText(cell);
        if (text.size() > kMaxCellChars)
            text = text.left(kMaxCellChars) + QChar(0x2026);
        text.replace(QLatin1Char('\n'), QChar(0x21B5));
        return text;
    }
    case Qt::ToolTipRole:
        return isPlaceholder ? QVariant() : QVariant(RowFormatter::displayText(cell).left(4000));
    case Qt::ForegroundRole:
        return isPlaceholder ? QVariant(Theme::instance().tokens().gutter) : QVariant();
    case Qt::FontRole:
        if (isPlaceholder) {
            QFont f = Theme::monoFont(12);
            f.setItalic(true);
            return f;
        }
        return {};
    case Qt::TextAlignmentRole:
        if (m_result.columns.value(index.column()).numeric && !isPlaceholder)
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        return QVariant(Qt::AlignLeft | Qt::AlignVCenter);
    default:
        return {};
    }
}

QVariant SqlResultModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole)
        return {};
    if (orientation == Qt::Vertical)
        return section + 1;
    return m_result.columns.value(section).name;
}

SqlEditorTab::SqlEditorTab(WorkspaceContext *ctx, QWidget *parent) : QWidget(parent), m_ctx(ctx)
{
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);

    auto *toolbar = new QFrame(this);
    toolbar->setObjectName(QStringLiteral("sqlToolbar"));
    toolbar->setFrameShape(QFrame::NoFrame);
    toolbar->setProperty("role", QStringLiteral("paneHeader"));
    auto *toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setSpacing(6);
    toolbarLayout->setContentsMargins(8, 5, 8, 5);
    m_runButton = makeButton(QStringLiteral("runButton"), tr("実行"), toolbar);
    m_runButton->setProperty("primary", true);
    m_runButton->setIcon(runIcon());
    m_runButton->setIconSize(QSize(10, 10));
    const QKeySequence runAllKey(Qt::CTRL | Qt::SHIFT | Qt::Key_Return);
    const QKeySequence runCurrentKey(Qt::CTRL | Qt::Key_Return);
    m_runButton->setToolTip(tr("すべて実行（%1）").arg(runAllKey.toString(QKeySequence::NativeText)));
    m_runCurrentButton = makeButton(QStringLiteral("runCurrentButton"), tr("カーソル位置の文を実行"), toolbar);
    m_runCurrentButton->setToolTip(
        tr("カーソル位置の文を実行（%1）").arg(runCurrentKey.toString(QKeySequence::NativeText)));
    m_formatButton = makeButton(QStringLiteral("formatButton"), tr("整形"), toolbar);
    m_saveButton = makeButton(QStringLiteral("saveQueryButton"), tr("保存…"), toolbar);
    auto *runMenuButton = makeMenuButton(QStringLiteral("runMenuButton"), QStringLiteral("chevron-down"), tr("実行のメニュー"), toolbar);
    QMenu *runMenu = runMenuButton->menu();
    runMenu->addAction(tr("すべて実行"), this, &SqlEditorTab::runAll);
    runMenu->addAction(tr("カーソル位置の文を実行"), this, &SqlEditorTab::runCurrent);
    runMenu->addSeparator();
    runMenu->addAction(tr("クエリに追加"), this, &SqlEditorTab::saveQuery);
    runMenu->addAction(tr("SQL をファイルに保存…"), this, &SqlEditorTab::saveSqlFile);

    auto *formatMenuButton = makeMenuButton(QStringLiteral("formatMenuButton"), QStringLiteral("chevron-down"), tr("整形のメニュー"), toolbar);
    QMenu *formatMenu = formatMenuButton->menu();
    formatMenu->addAction(tr("整形"), this, &SqlEditorTab::formatSql);
    formatMenu->addAction(tr("圧縮"), this, &SqlEditorTab::compressSql);
    QMenu *indentMenu = formatMenu->addMenu(tr("インデント"));
    auto *indentGroup = new QActionGroup(indentMenu);
    const QList<QPair<QString, int>> indents = {{tr("スペース 2"), 2}, {tr("スペース 4"), 4}, {tr("スペース 8"), 8}, {tr("タブ"), 0}};
    for (const auto &item : indents) {
        QAction *action = indentMenu->addAction(item.first);
        action->setCheckable(true);
        action->setActionGroup(indentGroup);
        action->setData(item.second);
        connect(action, &QAction::triggered, this, [spaces = item.second] { AppSettings::setFormatIndent(spaces); });
    }
    // Other tabs and the settings file may have changed it since the menu was last open.
    connect(indentMenu, &QMenu::aboutToShow, this, [indentMenu] {
        for (QAction *action : indentMenu->actions())
            action->setChecked(action->data().toInt() == AppSettings::formatIndent());
    });

    m_rowLimit = new QComboBox(toolbar);
    m_rowLimit->setObjectName(QStringLiteral("rowLimitCombo"));
    m_rowLimit->setToolTip(tr("結果の最大行数"));
    syncRowLimit();
    auto *settingsButton = makeMenuButton(QStringLiteral("editorSettingsButton"), QStringLiteral("settings"), tr("エディタの設定"), toolbar);
    buildEditorSettingsMenu(settingsButton->menu());

    toolbarLayout->addWidget(m_runButton);
    toolbarLayout->addWidget(runMenuButton);
    toolbarLayout->addWidget(m_runCurrentButton);
    toolbarLayout->addWidget(m_formatButton);
    toolbarLayout->addWidget(formatMenuButton);
    toolbarLayout->addStretch(1);
    toolbarLayout->addWidget(m_rowLimit);
    toolbarLayout->addWidget(settingsButton);
    toolbarLayout->addWidget(m_saveButton);
    layout->addWidget(toolbar);

    auto *splitter = new QSplitter(Qt::Vertical, this);
    splitter->setObjectName(QStringLiteral("sqlSplitter"));
    splitter->setChildrenCollapsible(false);
    m_editor = new CodeEditor(splitter);
    m_editor->setCompleter(new SqlCompleter(m_editor, m_ctx));
    m_findBar = new FindBar(m_editor, this);
    layout->addWidget(m_findBar);
    auto *results = new QWidget(splitter);
    auto *resultsLayout = new QVBoxLayout(results);
    resultsLayout->setContentsMargins(0, 0, 0, 0);
    resultsLayout->setSpacing(0);
    m_resultTabs = new QTabBar(results);
    m_resultTabs->setObjectName(QStringLiteral("resultTabs"));
    m_resultTabs->setExpanding(false);
    m_resultTabs->hide();
    m_resultTable = new QTableView(results);
    resultsLayout->addWidget(m_resultTabs);
    resultsLayout->addWidget(m_resultTable);
    m_resultTable->setObjectName(QStringLiteral("resultTable"));
    m_resultTable->setAlternatingRowColors(true);
    m_resultTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_resultTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_resultTable->setFont(Theme::monoFont(12));
    m_resultTable->setWordWrap(false);
    m_resultTable->verticalHeader()->setDefaultSectionSize(24);
    m_resultTable->verticalHeader()->setDefaultAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_resultTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_resultTable->horizontalHeader()->setMinimumSectionSize(48);
    m_model = new SqlResultModel(this);
    m_resultTable->setModel(m_model);
    m_resultTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_resultTable, &QWidget::customContextMenuRequested, this, &SqlEditorTab::showResultMenu);
    connect(m_resultTable->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &SqlEditorTab::onSelectionChanged);
    // A reset clears the selection without a signal.
    connect(m_model, &QAbstractItemModel::modelReset, this, &SqlEditorTab::onSelectionChanged);
    splitter->addWidget(m_editor);
    splitter->addWidget(results);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({200, 400});
    layout->addWidget(splitter, 1);

    // Hint / message / error shown centered over the (empty) result grid.
    auto *overlayLayout = new QVBoxLayout(m_resultTable->viewport());
    overlayLayout->setContentsMargins(16, 16, 16, 16);
    m_overlay = new QLabel(m_resultTable->viewport());
    m_overlay->setObjectName(QStringLiteral("resultMessageLabel"));
    m_overlay->setProperty("role", QStringLiteral("empty"));
    m_overlay->setAlignment(Qt::AlignCenter);
    m_overlay->setWordWrap(true);
    m_overlay->setTextInteractionFlags(Qt::TextSelectableByMouse);
    overlayLayout->addWidget(m_overlay);

    auto *footer = new QFrame(this);
    footer->setObjectName(QStringLiteral("resultFooter"));
    footer->setFrameShape(QFrame::NoFrame);
    footer->setProperty("role", QStringLiteral("paneFooter"));
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setSpacing(12);
    footerLayout->setContentsMargins(10, 4, 10, 4);
    m_info = new QLabel(footer);
    m_info->setObjectName(QStringLiteral("resultInfoLabel"));
    m_info->setProperty("role", QStringLiteral("hint"));
    m_exportButton = makeButton(QStringLiteral("exportButton"), tr("エクスポート…"), footer);
    m_exportButton->setEnabled(false);
    footerLayout->addWidget(m_info);
    footerLayout->addStretch(1);
    m_cursorLabel = new QLabel(footer);
    m_cursorLabel->setObjectName(QStringLiteral("cursorPositionLabel"));
    m_cursorLabel->setProperty("role", QStringLiteral("hint"));
    footerLayout->addWidget(m_cursorLabel);
    footerLayout->addWidget(m_exportButton);
    layout->addWidget(footer);

    connect(m_runButton, &QPushButton::clicked, this, &SqlEditorTab::runAll);
    connect(m_runCurrentButton, &QPushButton::clicked, this, &SqlEditorTab::runCurrent);
    connect(m_formatButton, &QPushButton::clicked, this, &SqlEditorTab::formatSql);
    connect(m_rowLimit, &QComboBox::currentIndexChanged, this, [this] { AppSettings::setResultRowLimit(m_rowLimit->currentData().toInt()); });
    connect(&AppSettings::notifier(), &AppSettings::Notifier::changed, this, &SqlEditorTab::syncRowLimit);
    connect(m_resultTabs, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < m_results.size())
            showResult(m_results.at(index));
    });
    connect(m_saveButton, &QPushButton::clicked, this, &SqlEditorTab::saveQuery);
    connect(m_exportButton, &QPushButton::clicked, this, &SqlEditorTab::exportResult);
    connect(m_editor, &QPlainTextEdit::cursorPositionChanged, this, &SqlEditorTab::updateCursorLabel);
    updateCursorLabel();

    // The 編集 menu owns the Copy key and sends it here while the result grid has the focus.
    auto *copy = new QAction(this);
    connect(copy, &QAction::triggered, this, [this] { copySelection(); });
    EditCommands::provide(m_resultTable, EditCommands::Op::Copy, copy);
    // Scoped to this tab: a table tab binds Ctrl+F to its own row filter.
    auto bind = [this](const QKeySequence &key, auto slot) {
        auto *shortcut = new QShortcut(key, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, slot);
    };
    for (Qt::Key enter : {Qt::Key_Return, Qt::Key_Enter}) {
        bind(QKeySequence(Qt::CTRL | enter), &SqlEditorTab::runCurrent);
        bind(QKeySequence(Qt::CTRL | Qt::SHIFT | enter), &SqlEditorTab::runAll);
    }
    bind(QKeySequence(Qt::CTRL | Qt::Key_F), &SqlEditorTab::showFind);
#ifdef Q_OS_MACOS
    bind(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F), &SqlEditorTab::showReplace);
#else
    bind(QKeySequence(Qt::CTRL | Qt::Key_H), &SqlEditorTab::showReplace);
#endif
    for (const QKeySequence &key : {QKeySequence(Qt::Key_F3), QKeySequence(Qt::CTRL | Qt::Key_G)})
        bind(key, &SqlEditorTab::findNext);
    for (const QKeySequence &key : {QKeySequence(Qt::SHIFT | Qt::Key_F3), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)})
        bind(key, &SqlEditorTab::findPrevious);

    connect(&Theme::instance(), &Theme::changed, this, [this] {
        m_runButton->setIcon(runIcon());
        restyleOverlay();
    });

    showOverlay(tr("「実行」を押すと結果がここに表示されます"), false);
    m_info->clear();
}

void SqlEditorTab::showFind()
{
    m_findBar->open(false);
}

void SqlEditorTab::showReplace()
{
    m_findBar->open(true);
}

void SqlEditorTab::findNext()
{
    if (m_findBar->isVisible())
        m_findBar->findNext();
    else
        showFind();
}

void SqlEditorTab::findPrevious()
{
    if (m_findBar->isVisible())
        m_findBar->findPrevious();
    else
        showFind();
}

void SqlEditorTab::runAll()
{
    run(m_editor->toPlainText());
}

void SqlEditorTab::runCurrent()
{
    const QTextCursor cursor = m_editor->textCursor();
    if (cursor.hasSelection()) {
        // QTextCursor uses U+2029 between paragraphs.
        run(cursor.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n')));
        return;
    }
    run(SqlText::statementAt(m_editor->toPlainText(), cursor.position(), m_ctx->dbType()).text);
}

void SqlEditorTab::run(const QString &sql)
{
    if (m_running)
        return;
    const QList<SqlText::Statement> statements = SqlText::splitStatements(sql, m_ctx->dbType());
    if (statements.isEmpty())
        return;
    QStringList list;
    for (const auto &s : statements)
        list << s.text;
    if (!passesSafeMode(list))
        return;
    m_ctx->queries()->addHistory({QDateTime::currentDateTime(), sql.trimmed()});
    setRunning(true);
    emit m_ctx->sqlStarted();
    m_info->setText(tr("実行中…"));
    const int count = int(list.size());
    m_ctx->session()->execBatch(
        list, false, this,
        [this, count, list](const QList<QueryResult> &results) {
            // DDL run from here changes the sidebar, quick open and what completion should offer.
            if (std::any_of(list.begin(), list.end(), SqlText::changesSchema))
                emit m_ctx->tablesChanged();
            setRunning(false);
            emit m_ctx->sqlFinished(std::all_of(results.begin(), results.end(), [](const QueryResult &r) { return r.ok(); }));
            showResults(results, count);
            emit finished();
        },
        AppSettings::resultRowLimit());
}

bool SqlEditorTab::passesSafeMode(const QStringList &statements)
{
    const AppSettings::SafeMode mode = AppSettings::safeMode();
    if (mode == AppSettings::SafeMode::ReadOnly) {
        if (std::all_of(statements.begin(), statements.end(), SqlText::isReadOnly))
            return true;
        QMessageBox::warning(this, tr("セーフモード"),
                             tr("読み取り専用モードです。SELECT、SHOW、DESCRIBE、EXPLAIN、USE、SET 以外は実行できません。"));
        return false;
    }
    if (mode != AppSettings::SafeMode::Confirm)
        return true;
    QStringList kinds;
    for (const QString &statement : statements) {
        const QString kind = SqlText::destructiveKind(statement);
        if (!kind.isEmpty() && !kinds.contains(kind))
            kinds << kind;
    }
    return kinds.isEmpty()
           || QMessageBox::question(this, tr("セーフモード"), tr("%1 を実行しますか？").arg(kinds.join(QLatin1String("、"))),
                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                  == QMessageBox::Yes;
}

void SqlEditorTab::setRunning(bool running)
{
    m_running = running;
    m_runButton->setEnabled(!running);
    m_runCurrentButton->setEnabled(!running);
}

void SqlEditorTab::showResults(const QList<QueryResult> &results, int statementCount)
{
    if (results.isEmpty())
        return;
    m_results = results;
    // A failure stops the batch, so it is the last result; it is shown first so that it is not
    // missed behind an earlier result set. Otherwise the last result set is shown.
    int selected = int(results.size()) - 1;
    if (results.at(selected).ok()) {
        for (int i = selected; i >= 0; --i) {
            if (results.at(i).hasResultSet) {
                selected = i;
                break;
            }
        }
    }
    {
        const QSignalBlocker blocker(m_resultTabs);
        while (m_resultTabs->count() > 0)
            m_resultTabs->removeTab(0);
        for (int i = 0; i < results.size(); ++i)
            m_resultTabs->addTab(tr("結果 %1").arg(i + 1));
        m_resultTabs->setCurrentIndex(selected);
    }
    m_resultTabs->setVisible(statementCount > 1);
    showResult(results.at(selected));
}

void SqlEditorTab::showResult(const QueryResult &result)
{
    m_overlayError = false;
    restyleOverlay();
    if (!result.ok()) {
        m_model->clear();
        m_exportButton->setEnabled(false);
        showOverlay(result.errorLabel().isEmpty() ? result.error : result.errorLabel() + QStringLiteral(": ") + result.error, true);
        m_info->setText(tr("エラー　%1 ms").arg(result.elapsedMs));
        return;
    }

    if (result.hasResultSet) {
        m_model->setResult(result);
        m_overlay->hide();
        m_exportButton->setEnabled(true);
        m_resultTable->resizeColumnsToContents();
        for (int c = 0; c < m_model->columnCount(); ++c)
            m_resultTable->setColumnWidth(c, qMin(m_resultTable->columnWidth(c) + 16, 360));
        m_info->setText(result.truncated
                            ? tr("先頭 %L1 行を表示しています（結果はそれより多くあります）　%2 ms")
                                  .arg(result.rows.size())
                                  .arg(result.elapsedMs)
                            : tr("%1 行　%2 ms").arg(result.rows.size()).arg(result.elapsedMs));
        return;
    }

    m_model->clear();
    m_exportButton->setEnabled(false);
    const QString affected = tr("%1 行に影響しました").arg(result.affectedRows);
    showOverlay(affected, false);
    m_info->setText(tr("%1　%2 ms").arg(affected).arg(result.elapsedMs));
}

void SqlEditorTab::showOverlay(const QString &text, bool error)
{
    m_overlayError = error;
    m_overlay->setText(text);
    m_overlay->show();
    restyleOverlay();
}

void SqlEditorTab::restyleOverlay()
{
    const QString color = m_overlayError
                              ? QStringLiteral("color: %1;").arg(Theme::instance().tokens().danger.name())
                              : QString();
    m_overlay->setStyleSheet(QStringLiteral("background: transparent;") + color);
    m_info->setStyleSheet(color);
}

void SqlEditorTab::rewriteSql(const std::function<QString(const QString &)> &rewrite)
{
    QTextCursor cursor = m_editor->textCursor();
    const QString source = cursor.hasSelection() ? cursor.selection().toPlainText() : m_editor->toPlainText();
    if (source.trimmed().isEmpty())
        return;
    const QString result = rewrite(source);
    if (result != source)
        m_editor->replaceSelectionOrAll(result);
}

void SqlEditorTab::formatSql()
{
    const int spaces = AppSettings::formatIndent();
    rewriteSql([indent = spaces ? QString(spaces, QLatin1Char(' ')) : QString(QLatin1Char('\t'))](const QString &sql) {
        return SqlText::format(sql, indent);
    });
}

void SqlEditorTab::compressSql()
{
    rewriteSql(SqlText::compress);
}

void SqlEditorTab::saveQuery()
{
    const QString sql = m_editor->toPlainText().trimmed();
    if (sql.isEmpty())
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("クエリを保存"), tr("名前"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    m_ctx->queries()->saveQuery({name, sql});
}

void SqlEditorTab::saveSqlFile()
{
    const auto target = TransferUi::askSaveFile(this, tr("SQL をファイルに保存"), QStringLiteral("query"), {TransferUi::FileFormat::Sql});
    if (target)
        saveSqlFileTo(target->path);
}

void SqlEditorTab::saveSqlFileTo(const QString &path)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(m_editor->toPlainText().toUtf8()) < 0 || !file.commit())
        QMessageBox::warning(this, tr("保存できません"), file.errorString());
    else
        AppSettings::addRecentSqlFile(path);
}

void SqlEditorTab::syncRowLimit()
{
    const int limit = AppSettings::resultRowLimit();
    const QSignalBlocker blocker(m_rowLimit);
    if (m_rowLimit->count() == 0) {
        m_rowLimit->addItem(tr("制限なし"), 0);
        for (int rows : {100, 500, 1000, 5000, 10000, 50000, 100000, 500000})
            m_rowLimit->addItem(QLocale().toString(rows), rows);
    }
    // A value from the settings dialog that the list does not offer gets an entry of its own.
    while (m_rowLimit->count() > 9)
        m_rowLimit->removeItem(9);
    if (m_rowLimit->findData(limit) < 0)
        m_rowLimit->addItem(QLocale().toString(limit), limit);
    m_rowLimit->setCurrentIndex(m_rowLimit->findData(limit));
}

void SqlEditorTab::buildEditorSettingsMenu(QMenu *menu)
{
    auto *sizeRow = new QWidget(menu);
    auto *sizeLayout = new QHBoxLayout(sizeRow);
    sizeLayout->setContentsMargins(12, 4, 12, 4);
    auto *size = new QDoubleSpinBox(sizeRow);
    size->setObjectName(QStringLiteral("editorFontSizeSpin"));
    size->setRange(AppSettings::kMinEditorFontSize, AppSettings::kMaxEditorFontSize);
    size->setDecimals(1);
    size->setSingleStep(0.5);
    size->setSuffix(QStringLiteral(" px"));
    sizeLayout->addWidget(new QLabel(tr("フォントサイズ"), sizeRow));
    sizeLayout->addWidget(size);
    auto *sizeAction = new QWidgetAction(menu);
    sizeAction->setDefaultWidget(sizeRow);
    menu->addAction(sizeAction);

    struct Toggle {
        const char *name;
        QString text;
        bool (*get)();
        void (*set)(bool);
    };
    const QList<Toggle> toggles = {
        {"editorWrapAction", tr("行の折り返し"), AppSettings::editorWrap, AppSettings::setEditorWrap},
        {"editorWhitespaceAction", tr("不可視文字の表示"), AppSettings::editorShowWhitespace, AppSettings::setEditorShowWhitespace},
        {"editorHighlightLineAction", tr("現在の行を強調"), AppSettings::editorHighlightLine, AppSettings::setEditorHighlightLine},
    };
    QList<QAction *> actions;
    for (const Toggle &toggle : toggles) {
        QAction *action = menu->addAction(toggle.text);
        action->setObjectName(QLatin1String(toggle.name));
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [set = toggle.set](bool on) { set(on); });
        actions << action;
    }
    // The settings may change from another tab; the menu shows them whenever it opens too.
    const auto show = [=] {
        const QSignalBlocker blocker(size);
        size->setValue(AppSettings::editorFontSize());
        for (int i = 0; i < actions.size(); ++i)
            actions[i]->setChecked(toggles[i].get());
    };
    show();
    connect(&AppSettings::notifier(), &AppSettings::Notifier::changed, menu, show);
    connect(size, &QDoubleSpinBox::valueChanged, this, [](double pixels) { AppSettings::setEditorFontSize(pixels); });
}

void SqlEditorTab::exportResult()
{
    if (!m_model->result().hasResultSet)
        return;
    const QueryResult &result = m_model->result();
    const auto request = TransferUi::askExport(this, tr("結果をエクスポート"), QStringLiteral("result"),
                                               result.columnNames(), {{}, result.sourceTable(), m_ctx->dbType()});
    if (request)
        exportResultTo(request->path, request->format, request->options);
}

void SqlEditorTab::exportResultTo(const QString &path, RowFormat format, ExportOptions options)
{
    const QueryResult &result = m_model->result();
    if (!result.hasResultSet)
        return;
    if (options.table.table.isEmpty())
        options.table = {{}, result.sourceTable(), m_ctx->dbType()};
    if (result.truncated) {
        QMessageBox box(QMessageBox::Question, tr("結果をエクスポート"),
                        tr("表示しているのは結果の先頭 %L1 行だけです。\n"
                           "すべての行を書き出すには、次の文をもう一度実行します。")
                            .arg(result.rows.size()),
                        QMessageBox::Cancel, this);
        box.setObjectName(QStringLiteral("exportTruncatedBox"));
        box.setInformativeText(result.sql.size() > 300 ? result.sql.left(300) + QChar(0x2026) : result.sql);
        QPushButton *all = box.addButton(tr("再実行してすべて書き出す"), QMessageBox::AcceptRole);
        all->setObjectName(QStringLiteral("exportAllButton"));
        QPushButton *shown = box.addButton(tr("表示中の行だけ書き出す"), QMessageBox::ActionRole);
        shown->setObjectName(QStringLiteral("exportShownButton"));
        box.setDefaultButton(all);
        box.exec();
        if (box.clickedButton() == all) {
            const QList<DataTransfer::RowExport> items{{tr("結果"), result.sql, path}};
            DbTask *task = m_ctx->session()->runTask(
                [format, items, options](DbClient &client, DbTask &t) {
                    return DataTransfer::exportRows(client, t, format, items, options);
                });
            TransferUi::track(this, tr("結果をエクスポート"), tr("エクスポートできません"), task);
            return;
        }
        if (box.clickedButton() != shown)
            return;
    }
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        RowWriter writer(format, &file, options);
        writer.begin(result.columnNames(), result.numericFlags());
        for (const Row &row : result.rows)
            writer.row(row);
        writer.end();
    }
    if (file.error() != QFileDevice::NoError || !file.commit())
        QMessageBox::warning(this, tr("エクスポートできません"), file.errorString());
}

void SqlEditorTab::updateCursorLabel()
{
    const QTextCursor cursor = m_editor->textCursor();
    m_cursorLabel->setText(tr("行 %1, 列 %2").arg(cursor.blockNumber() + 1).arg(cursor.positionInBlock() + 1));
}

void SqlEditorTab::setActive(bool active)
{
    m_active = active;
    if (active)
        onSelectionChanged();
}

void SqlEditorTab::onSelectionChanged()
{
    if (!m_active)
        return;
    const QItemSelectionModel *sm = m_resultTable->selectionModel();
    const QModelIndexList selected = sm->selectedIndexes();
    if (selected.isEmpty()) {
        emit m_ctx->selectionCleared();
        return;
    }
    const int current = m_resultTable->currentIndex().row();
    const int row = sm->rowIntersectsSelection(current) ? current : selected.first().row();
    emit m_ctx->rowSelected(m_model->result().columnNames(), m_model->result().rows.value(row));
}

void SqlEditorTab::showResultMenu(const QPoint &pos)
{
    if (!m_model->result().hasResultSet)
        return;
    const bool selected = m_resultTable->selectionModel()->hasSelection();
    QMenu menu(m_resultTable);
    menu.addAction(tr("コピー"), this, [this] { copySelection(); })->setEnabled(selected);
    menu.addAction(tr("列名付きでコピー"), this, [this] { copySelection(RowFormat::TsvWithHeader); })
        ->setEnabled(selected);
    QMenu *formats = menu.addMenu(tr("形式を指定してコピー"));
    formats->setEnabled(selected);
    const QList<QPair<QString, RowFormat>> formatItems = {
        {tr("CSV"), RowFormat::Csv},
        {tr("JSON"), RowFormat::Json},
        {tr("Markdown 表"), RowFormat::Markdown},
        {tr("INSERT 文"), RowFormat::Insert},
    };
    for (const auto &item : formatItems) {
        const RowFormat format = item.second;
        QAction *action = formats->addAction(item.first, this, [this, format] { copySelection(format); });
        // An INSERT needs a table to name.
        if (format == RowFormat::Insert)
            action->setEnabled(!m_model->result().sourceTable().isEmpty());
    }
    menu.exec(m_resultTable->viewport()->mapToGlobal(pos));
}

void SqlEditorTab::copySelection(RowFormat format)
{
    const QModelIndexList selected = m_resultTable->selectionModel()->selectedIndexes();
    if (selected.isEmpty())
        return;
    QList<int> rows, cols;
    for (const QModelIndex &i : selected) {
        if (!rows.contains(i.row()))
            rows << i.row();
        if (!cols.contains(i.column()))
            cols << i.column();
    }
    std::sort(rows.begin(), rows.end());
    std::sort(cols.begin(), cols.end());
    const QueryResult &result = m_model->result();
    QStringList names;
    QList<bool> numeric;
    for (int c : cols) {
        names << result.columns.value(c).name;
        numeric << result.columns.value(c).numeric;
    }
    QList<Row> out;
    for (int r : rows) {
        Row row;
        for (int c : cols)
            row << result.rows.value(r).value(c);
        out << row;
    }
    QApplication::clipboard()->setText(RowFormatter::format(format, names, out, {{}, result.sourceTable(), m_ctx->dbType()}, {}, numeric));
}
