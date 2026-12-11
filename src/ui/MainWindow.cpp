#include "ui/MainWindow.h"

#include "core/AppSettings.h"
#include "core/QueryStore.h"
#include "core/SqlDialect.h"
#include "db/DbSession.h"
#include "ui/MageWalker.h"
#include "ui/ConnectionDialogs.h"
#include "ui/LeftPane.h"
#include "ui/RightPane.h"
#include "ui/SqlEditorTab.h"
#include "ui/SqlHighlighter.h"
#include "ui/TableTab.h"
#include "ui/ToolDialogs.h"
#include "ui/Theme.h"
#include "ui/WorkTabs.h"
#include "ui/WorkspaceContext.h"
#include "ui_MainWindow.h"

#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

MainWindow::MainWindow(DbSession *session, QWidget *parent)
    : QMainWindow(parent), ui(new Ui::MainWindow), m_session(session)
{
    ui->setupUi(this);
    auto *walker = new MageWalker(this);
    ui->centralLayout->addWidget(walker);
    setAttribute(Qt::WA_DeleteOnClose);
    m_session->setParent(this);
    setWindowTitle(QStringLiteral("%1 — MAGE").arg(m_session->config().name));

    m_queries = new QueryStore(QueryStore::filePathFor(m_session->config().id), this);
    m_queries->load();
    m_ctx = new WorkspaceContext(m_session, m_queries, this);

    m_left = new LeftPane(ui, m_ctx, this);
    m_work = new WorkTabs(ui, m_ctx, this);
    m_right = new RightPane(ui, m_ctx, this);

    // Size the window first: splitter sizes set on a zero-sized splitter are lost,
    // and the side panes then collapse to their 200px minimum (SPEC §6.1: 250 / * / 250).
    resize(1280, 800);
    ui->mainSplitter->setStretchFactor(1, 1);
    ui->centerSplitter->setStretchFactor(0, 1);
    QTimer::singleShot(0, this, [this] {
        ui->mainSplitter->setSizes({250, ui->mainSplitter->width() - 500, 250});
        ui->centerSplitter->setSizes({ui->centerSplitter->height() - 150, 150});
    });

    setupToolbar();
    setupConsole();

    ui->emptyIconLabel->setPixmap(Theme::icon("database-large").pixmap(72, 72));
    connect(&Theme::instance(), &Theme::changed, this,
            [this] { ui->emptyIconLabel->setPixmap(Theme::icon("database-large").pixmap(72, 72)); });
    connect(ui->emptyOpenDatabaseButton, &QPushButton::clicked, this, &MainWindow::openDatabaseDialog);

    connect(m_ctx, &WorkspaceContext::sqlStarted, walker, &MageWalker::sqlStarted);
    connect(m_ctx, &WorkspaceContext::sqlFinished, walker, &MageWalker::sqlFinished);
    walker->celebrateConnection();
    connect(m_ctx, &WorkspaceContext::openDatabaseRequested, this, &MainWindow::openDatabaseDialog);
    connect(m_ctx, &WorkspaceContext::openTableRequested, m_work, &WorkTabs::openTable);
    connect(m_ctx, &WorkspaceContext::openStructureRequested, this, [this](const QString &table) {
        if (TableTab *tab = m_work->openTable(table))
            tab->showStructure();
    });
    connect(m_ctx, &WorkspaceContext::openSqlRequested, this, &MainWindow::openSql);
    connect(m_ctx, &WorkspaceContext::showDetailsRequested, this, [this] {
        ui->toggleRightPaneButton->setChecked(true);
        m_right->showDetailsTab();
    });
    connect(m_ctx, &WorkspaceContext::tablesChanged, m_left, &LeftPane::reload);
    connect(m_session, &DbSession::databaseChanged, this, [this] {
        m_left->reload();
        // openDatabaseDialog() has already closed them; this is a USE typed in the SQL
        // editor. If the user keeps them, they still work against their own database.
        m_work->closeTableTabs();
    });
    connect(m_work, &WorkTabs::currentChanged, this, &MainWindow::updateCenter);
    connect(m_work, &WorkTabs::pendingChangesChanged, this, &MainWindow::updateChangeButtons);

    AppMenu::instance().attach(this, this);
    updateCenter();
    if (!m_session->database().isEmpty())
        m_left->reload();
}

MainWindow::~MainWindow()
{
    AppMenu::instance().detach(this);
    delete ui;
}

bool MainWindow::hasUnsavedWork() const
{
    const QList<TableTab *> tabs = m_work->tableTabs();
    return m_session->isBusy()
           || std::any_of(tabs.cbegin(), tabs.cend(), [](const TableTab *tab) { return tab->hasPendingChanges(); });
}

QAbstractButton *MainWindow::paneToggle(Command command) const
{
    switch (command) {
    case Command::ToggleLeftPane: return ui->toggleLeftPaneButton;
    case Command::ToggleRightPane: return ui->toggleRightPaneButton;
    case Command::ToggleConsole: return ui->toggleBottomPaneButton;
    default: return nullptr;
    }
}

bool MainWindow::canRun(Command command) const
{
    switch (command) {
    case Command::NewQueryTab:
    case Command::OpenDatabase:
    case Command::OpenSqlFile:
        return true;
    case Command::ProcessList:
        return SqlDialect::supports(m_session->config().dbType, SqlDialect::Feature::ProcessList);
    case Command::SaveSqlAs:
        return m_work->currentQuery() != nullptr;
    case Command::ExportDatabase:
        return SqlDialect::supports(m_session->config().dbType, SqlDialect::Feature::SqlDump) && !m_session->database().isEmpty();
    case Command::ImportSqlFile:
    case Command::SearchDatabase:
    case Command::QuickOpen:
        return !m_session->database().isEmpty();
    case Command::Commit: {
        const TableTab *table = m_work->currentTable();
        return table && table->hasPendingChanges();
    }
    case Command::CloseTab:
        return m_work->count() > 0;
    default:
        return paneToggle(command) != nullptr;
    }
}

bool MainWindow::isChecked(Command command) const
{
    const QAbstractButton *toggle = paneToggle(command);
    return toggle && toggle->isChecked();
}

void MainWindow::run(Command command)
{
    switch (command) {
    case Command::NewQueryTab: m_work->newQueryTab(); break;
    case Command::OpenDatabase: openDatabaseDialog(); break;
    case Command::OpenSqlFile: {
        const QString path =
            QFileDialog::getOpenFileName(this, tr("SQL ファイルを開く"), {}, tr("SQL (*.sql);;すべてのファイル (*)"));
        if (!path.isEmpty())
            openFile(path);
        break;
    }
    case Command::SaveSqlAs:
        if (SqlEditorTab *query = m_work->currentQuery())
            query->saveSqlFile();
        break;
    case Command::ImportSqlFile: m_left->importSql(); break;
    case Command::ExportDatabase: m_left->exportDatabase(); break;
    case Command::ProcessList: showProcessList(); break;
    case Command::SearchDatabase: showDatabaseSearch(); break;
    case Command::QuickOpen: showQuickOpen(); break;
    case Command::Commit: commitCurrent(); break;
    case Command::CloseTab: m_work->closeCurrentTab(); break;
    default:
        // The toolbar buttons hold the pane state; the menu items mirror them.
        if (QAbstractButton *toggle = paneToggle(command))
            toggle->toggle();
        break;
    }
}

void MainWindow::openFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        AppSettings::removeRecentSqlFile(path);
        QMessageBox::warning(this, tr("ファイルを開けません"), file.errorString());
        return;
    }
    QString sql = QString::fromUtf8(file.readAll());
    if (sql.startsWith(QChar(0xFEFF)))
        sql.remove(0, 1);
    AppSettings::addRecentSqlFile(path);
    m_work->openSqlFile(path, sql);
}

void MainWindow::showProcessList()
{
    if (!m_processes) {
        m_processes = new ProcessListDialog(m_session, this);
        m_processes->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_processes->show();
    m_processes->raise();
}

void MainWindow::showDatabaseSearch()
{
    if (!m_search) {
        auto *dialog = new DatabaseSearchDialog(m_session, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &DatabaseSearchDialog::resultActivated, this,
                [this](const QString &table, const QString &column, const QString &value, bool exact) {
                    if (TableTab *tab = m_work->openTable(table))
                        tab->filterBy(column, exact ? FilterOp::Eq : FilterOp::Contains, value);
                });
        m_search = dialog;
    }
    m_search->show();
    m_search->raise();
}

void MainWindow::showQuickOpen()
{
    auto *dialog = new QuickOpenDialog(m_left->allTables(), m_queries->savedQueries(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QuickOpenDialog::tableChosen, m_work, &WorkTabs::openTable);
    connect(dialog, &QuickOpenDialog::queryChosen, this, [this](const QString &sql) { openSql(sql); });
    dialog->show();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!m_work->confirmCloseAll()) {
        event->ignore();
        return;
    }
    event->accept();
}

void MainWindow::setupToolbar()
{
    ui->toolBarRow->setFixedHeight(46);
    Theme::setIconButton(ui->toggleLeftPaneButton, "pane-left", tr("左ペインの表示切替"));
    Theme::setIconButton(ui->toggleBottomPaneButton, "pane-bottom", tr("下ペインの表示切替"));
    Theme::setIconButton(ui->toggleRightPaneButton, "pane-right", tr("右ペインの表示切替"));
    Theme::setIconButton(ui->stopButton, "stop", tr("クエリを停止"));
    Theme::setIconButton(ui->commitButton, "commit",
                         tr("変更をコミット（%1）").arg(QKeySequence(QKeySequence::Save).toString(QKeySequence::NativeText)));
    ui->previewButton->setAccessibleName(tr("変更をプレビュー"));
    Theme::setIconButton(ui->openDatabaseButton, "database", tr("データベースを開く（Ctrl+K）"));
    ui->sqlEditorButton->setAccessibleName(tr("SQL エディタ"));

    connect(ui->toggleLeftPaneButton, &QToolButton::toggled, ui->leftPane, &QWidget::setVisible);
    connect(ui->toggleBottomPaneButton, &QToolButton::toggled, ui->consolePane, &QWidget::setVisible);
    connect(ui->toggleRightPaneButton, &QToolButton::toggled, ui->rightPane, &QWidget::setVisible);
    for (QToolButton *toggle : {ui->toggleLeftPaneButton, ui->toggleBottomPaneButton, ui->toggleRightPaneButton})
        connect(toggle, &QToolButton::toggled, this, [] { AppMenu::instance().refresh(); });

    // The × in the 変更 group discards the current tab's edits; without edits it stops a running
    // query. Edits win because short background queries (row counts, table info) would otherwise
    // turn the button into "stop" just as the user reaches for it.
    connect(ui->stopButton, &QToolButton::clicked, this, [this] {
        TableTab *table = m_work->currentTable();
        if (table && table->hasPendingChanges())
            table->discardChanges();
        else if (m_session->isBusy())
            m_session->cancel();
    });
    connect(m_session, &DbSession::busyChanged, this, &MainWindow::updateChangeButtons);
    connect(ui->commitButton, &QToolButton::clicked, this, &MainWindow::commitCurrent);
    connect(ui->previewButton, &QToolButton::clicked, this, &MainWindow::previewChanges);
    connect(ui->openDatabaseButton, &QToolButton::clicked, this, &MainWindow::openDatabaseDialog);
    connect(ui->sqlEditorButton, &QToolButton::clicked, this, [this] { openSql({}); });

    ui->statusLabel->setProperty("label", envLabelInfo(m_session->config().label).key);
    Theme::repolish(ui->statusLabel);
    connect(m_session, &DbSession::databaseChanged, this, &MainWindow::updateCenter);
    updateStatus();
}

void MainWindow::setupConsole()
{
    ui->consoleLog->setFont(Theme::monoFont(12));
    m_consoleHighlighter = new SqlHighlighter(ui->consoleLog->document());
    m_consoleHighlighter->setEnabled(ui->syntaxHighlightCheck->isChecked());
    connect(ui->syntaxHighlightCheck, &QCheckBox::toggled, m_consoleHighlighter, &SqlHighlighter::setEnabled);
    Theme::setIconButton(ui->clearLogButton, "trash", tr("ログを消去"));
    connect(ui->clearLogButton, &QToolButton::clicked, ui->consoleLog, &QPlainTextEdit::clear);

    connect(m_session, &DbSession::statementExecuted, this,
            [this](const QDateTime &at, const QString &sql, const QueryResult &result) {
                QString entry = QStringLiteral("-- ") + at.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) + '\n' + sql;
                if (!entry.trimmed().endsWith(';'))
                    entry += ';';
                if (!result.ok()) {
                    const QString label = result.errorLabel();
                    entry += QStringLiteral("\n-- %1: %2").arg(label.isEmpty() ? QStringLiteral("ERROR") : label, result.error);
                }
                ui->consoleLog->appendPlainText(entry + '\n');
                ui->consoleLog->verticalScrollBar()->setValue(ui->consoleLog->verticalScrollBar()->maximum());
            });
    connect(m_session, &DbSession::reconnected, this, [this] {
        ui->consoleLog->appendPlainText(
            QStringLiteral("-- %1 %2\n")
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                     tr("再接続しました（ユーザー変数・一時テーブル・セッション設定は引き継がれません）")));
    });
}

void MainWindow::updateCenter()
{
    ui->centerStack->setCurrentWidget(m_work->count() == 0 ? ui->emptyPage : ui->workPage);
    ui->emptyTextLabel->setText(m_session->database().isEmpty()
                                    ? tr("データベースが選択されていません")
                                    : tr("テーブルを選ぶか、SQL エディタを開いてください"));
    updateStatus();
    updateChangeButtons();
}

void MainWindow::updateChangeButtons()
{
    const TableTab *table = m_work->currentTable();
    const bool has = table && table->hasPendingChanges();
    const bool busy = m_session->isBusy();
    ui->commitButton->setEnabled(has);
    ui->previewButton->setEnabled(has);
    ui->stopButton->setEnabled(busy || has);
    const QString stopTip = has ? tr("変更を取り消す") : tr("クエリを停止");
    ui->stopButton->setToolTip(stopTip);
    ui->stopButton->setAccessibleName(stopTip);
    AppMenu::instance().refresh();
}

void MainWindow::commitCurrent()
{
    TableTab *table = m_work->currentTable();
    if (table && table->hasPendingChanges())
        table->commitChanges();
}

void MainWindow::updateStatus()
{
    const auto &info = m_session->serverInfo();
    const auto &config = m_session->config();
    QStringList parts{info.version,
                      info.tlsVersion.isEmpty() ? tr("TLS なし") : info.tlsVersion,
                      config.name};
    // PostgreSQL's "database" below is a schema inside this one.
    if (!info.connectedDatabase.isEmpty())
        parts << info.connectedDatabase;
    if (!m_session->database().isEmpty())
        parts << m_session->database();
    if (const TableTab *table = m_work->currentTable())
        parts << (table->database() == m_session->database() ? table->table()
                                                             : SqlDialect::qualified(config.dbType, table->database(), table->table()));
    else if (m_work->currentQuery())
        parts << QStringLiteral("SQL");
    ui->statusLabel->setText(QString::fromLatin1(envLabelInfo(config.label).display).toUpper() + QStringLiteral(" | ")
                             + parts.join(QStringLiteral(" : ")));
}

void MainWindow::openDatabaseDialog()
{
    OpenDatabaseDialog dialog(m_session, this);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedDatabase().isEmpty())
        return;
    const QString serverDatabase = dialog.selectedServerDatabase();
    const bool otherServerDatabase = !serverDatabase.isEmpty() && serverDatabase != m_session->serverInfo().connectedDatabase;
    if ((otherServerDatabase || dialog.selectedDatabase() != m_session->database()) && !m_work->closeTableTabs())
        return;
    const QString schema = dialog.selectedDatabase();
    const auto fail = [this](const QueryResult &r) {
        if (!r.ok())
            QMessageBox::warning(this, tr("データベースを開けません"), r.error);
    };
    if (!otherServerDatabase) {
        m_session->useDatabase(schema, this, fail);
        return;
    }
    // SQL Server: move the connection to the database first, then pick the schema in it.
    m_session->exec(SqlDialect::useServerDatabase(m_session->config().dbType, serverDatabase), this,
                    [this, schema, fail](const QueryResult &r) {
                        if (!r.ok())
                            return fail(r);
                        m_session->useDatabase(schema, this, fail);
                    });
}

void MainWindow::openSql(const QString &sql, int cursor)
{
    if (m_session->database().isEmpty() && sql.isEmpty()) {
        openDatabaseDialog();
        if (m_session->database().isEmpty())
            return;
    }
    m_work->openSql(sql, cursor);
}

void MainWindow::previewChanges()
{
    TableTab *table = m_work->currentTable();
    if (!table)
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("変更のプレビュー"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit(&dialog);
    text->setReadOnly(true);
    text->setFont(Theme::monoFont(12));
    text->setPlainText(table->pendingStatements().join('\n'));
    new SqlHighlighter(text->document());
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *commit = buttons->addButton(tr("コミット"), QDialogButtonBox::AcceptRole);
    commit->setProperty("primary", true);
    auto *discard = buttons->addButton(tr("変更を破棄"), QDialogButtonBox::DestructiveRole);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(commit, &QPushButton::clicked, &dialog, [&] {
        dialog.accept();
        table->commitChanges();
    });
    connect(discard, &QPushButton::clicked, &dialog, [&] {
        dialog.reject();
        table->discardChanges();
    });
    layout->addWidget(buttons);
    dialog.resize(720, 360);
    dialog.exec();
}
