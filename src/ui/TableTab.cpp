#include "ui/TableTab.h"

#include "ui/EditCommands.h"

#include "core/AppSettings.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "core/TableEditModel.h"
#include "db/DataTransfer.h"
#include "ui/CellDelegate.h"
#include "ui/FilterRowWidget.h"
#include "ui/SqlHighlighter.h"
#include "ui/StructureEditor.h"
#include "ui/Theme.h"
#include "ui/TransferUi.h"
#include "ui/WorkspaceContext.h"
#include "ui_TableTab.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QShortcut>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {

constexpr int kMaxColumnWidth = 360;
// Room beyond what resizeColumnToContents() measures, so that the last glyph of a Japanese value (drawn
// from a fallback font next to the Latin monospace one) is not clipped.
constexpr int kColumnPadding = 16;

void fitColumn(QTableView *view, int column)
{
    view->resizeColumnToContents(column);
    view->setColumnWidth(column, qMin(view->columnWidth(column) + kColumnPadding, kMaxColumnWidth));
}

QString literal(const QString &s)
{
    return SqlText::literal(QVariant(s));
}

// Read-only grid model from a result set; NULL cells carry CellKindRole so the delegate grays them.
void fillModel(QStandardItemModel *model, const QStringList &headers, const QueryResult &result)
{
    model->clear();
    model->setHorizontalHeaderLabels(headers.isEmpty() ? result.columnNames() : headers);
    for (const Row &row : result.rows) {
        QList<QStandardItem *> items;
        for (int c = 0; c < row.size(); ++c) {
            const QVariant &v = row.at(c);
            auto *item = new QStandardItem(RowFormatter::displayText(v));
            item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            if (!v.isValid() || v.isNull())
                item->setData(int(TableEditModel::Cell::Kind::Null), TableEditModel::CellKindRole);
            if (c < result.columns.size() && result.columns.at(c).numeric)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            items << item;
        }
        model->appendRow(items);
    }
}

QString formatCount(qint64 n)
{
    return QLocale(QLocale::English).toString(n);
}

QDialog *makeDialog(QWidget *parent, const QString &title)
{
    auto *dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(title);
    return dialog;
}

// A read-only monospace text dialog with a copy button; the caller fills the returned editor.
QPlainTextEdit *openTextDialog(QWidget *parent, const QString &title, const QString &objectName, const QSize &size)
{
    QDialog *dialog = makeDialog(parent, title);
    auto *layout = new QVBoxLayout(dialog);
    auto *text = new QPlainTextEdit(dialog);
    text->setObjectName(objectName);
    text->setReadOnly(true);
    text->setFont(Theme::monoFont(12));
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QPushButton *copy = buttons->addButton(TableTab::tr("コピー"), QDialogButtonBox::ActionRole);
    QObject::connect(copy, &QPushButton::clicked, dialog, [text] { QApplication::clipboard()->setText(text->toPlainText()); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->resize(size);
    dialog->open();
    return text;
}

} // namespace

TableTab::TableTab(WorkspaceContext *ctx, const QString &database, const QString &table, QWidget *parent)
    : QWidget(parent), ui(new Ui::TableTab), m_ctx(ctx), m_database(database), m_table(table)
{
    ui->setupUi(this);
    // The shortcut hint is long; let it clip instead of forcing the whole center pane
    // (and so the window) wider than 1280px.
    ui->filterShortcutsLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui->filterShortcutsLabel->setToolTip(ui->filterShortcutsLabel->text());
    ui->filterActionsLayout->setStretchFactor(ui->filterShortcutsLabel, 1);
    m_data = new TableEditModel(this);
    m_structureEditor = new StructureEditor(m_ctx, m_database, m_table, ui->dataTable, this);

    const auto pendingChanged = [this] { emit pendingChangesChanged(hasPendingChanges()); };
    connect(m_data, &TableEditModel::changesChanged, this, pendingChanged);
    connect(m_structureEditor, &StructureEditor::pendingChangesChanged, this, pendingChanged);
    connect(m_data, &TableEditModel::dataChanged, this, &TableTab::onSelectionChanged);
    connect(m_data, &TableEditModel::undoStateChanged, this, &TableTab::undoStateChanged);
    connect(m_structureEditor, &StructureEditor::changed, this, [this] {
        updateRowCount();
        updateStructureActions();
        emit undoStateChanged();
    });

    connect(m_ctx, &WorkspaceContext::tableDataChanged, this, [this](const QString &table) {
        if (table == m_table && m_ctx->database() == m_database && !m_data->hasChanges())
            reloadCurrentTab();
    });
    setupHeader();
    setupDataTable();
    setupFooter();
    setupFilterBar();
    setupShortcuts();

    ui->tableTitleLabel->setText(m_table);
    ui->structureNameEdit->setText(m_table);
    ui->indexNameEdit->setText(m_table);
    ui->primaryKeyEdit->clear();
    setTab(Tab::Data);  // loads the data
}

TableTab::~TableTab()
{
    // Children are deleted after `ui` is gone, and models and selection models still
    // emit while they go; none of that may reach this object's slots.
    for (QObject *child : findChildren<QObject *>())
        child->disconnect(this);
    delete ui;
}

void TableTab::setActive(bool active)
{
    m_active = active;
    if (active)
        onSelectionChanged();
}

void TableTab::setupHeader()
{
    ui->splitViewButton->hide();  // SPEC §9-4 leaves its behaviour undecided
    ui->tableTitleLabel->setFont(Theme::monoFont(12));

    for (QLineEdit *edit : {ui->primaryKeyEdit, ui->indexNameEdit})
        edit->setReadOnly(true);
    connect(ui->structureNameEdit, &QLineEdit::returnPressed, this, &TableTab::renameFromHeader);
    auto *restoreName = new QShortcut(QKeySequence(Qt::Key_Escape), ui->structureNameEdit, nullptr, nullptr, Qt::WidgetShortcut);
    connect(restoreName, &QShortcut::activated, this, [this] { ui->structureNameEdit->setText(m_table); });
    ui->columnSearchEdit->addAction(Theme::icon("search"), QLineEdit::LeadingPosition);
    ui->indexSearchEdit->addAction(Theme::icon("search"), QLineEdit::LeadingPosition);
    ui->columnSearchEdit->setClearButtonEnabled(true);
    ui->indexSearchEdit->setClearButtonEnabled(true);
    connect(ui->columnSearchEdit, &QLineEdit::textChanged, m_structureEditor, &StructureEditor::setColumnFilter);
    connect(ui->indexSearchEdit, &QLineEdit::textChanged, m_structureEditor, &StructureEditor::setIndexFilter);
}

void TableTab::setupDataTable()
{
    QTableView *view = ui->dataTable;
    view->setFont(Theme::monoFont(12));
    view->setItemDelegate(new CellDelegate(view));
    view->setAlternatingRowColors(true);
    view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    view->setWordWrap(false);
    view->verticalHeader()->setVisible(true);
    view->verticalHeader()->setDefaultSectionSize(24);
    view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    view->horizontalHeader()->setStretchLastSection(true);
    view->horizontalHeader()->setMinimumSectionSize(64);
    view->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    view->horizontalHeader()->setSectionsClickable(true);
    view->horizontalHeader()->setSectionsMovable(true);
    connect(view->horizontalHeader(), &QHeaderView::sectionClicked, this, &TableTab::sortByColumn);
    connect(view, &QWidget::customContextMenuRequested, this, &TableTab::showContextMenu);
    view->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view->horizontalHeader(), &QWidget::customContextMenuRequested, this, &TableTab::showHeaderMenu);
    connect(view, &QTableView::doubleClicked, this, [this](const QModelIndex &index) {
        if (m_tab == Tab::Indexes)
            m_structureEditor->editIndex(index.row());
    });

    m_copyAction = new QAction(tr("コピー"), view);
    // The 編集 menu owns the Copy key and sends it here while the grid has the focus.
    EditCommands::provide(view, EditCommands::Op::Copy, m_copyAction);
    connect(m_copyAction, &QAction::triggered, this, [this] { copyRows(RowFormat::Tsv); });

    m_duplicateAction = new QAction(tr("行を複製"), view);
    m_duplicateAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    m_duplicateAction->setShortcutContext(Qt::WidgetShortcut);
    connect(m_duplicateAction, &QAction::triggered, this, &TableTab::duplicateSelected);

    m_deleteAction = new QAction(tr("行を削除…"), view);
    m_deleteAction->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    m_deleteAction->setShortcutContext(Qt::WidgetShortcut);
    connect(m_deleteAction, &QAction::triggered, this, &TableTab::deleteSelected);

    view->addActions({m_copyAction, m_duplicateAction, m_deleteAction});
}

void TableTab::setupFooter()
{
    // The structure buttons make the footer wider than the data ones, longer still in some languages;
    // let it clip instead of widening the whole window when the tab is switched.
    ui->tableFooter->setSizePolicy(QSizePolicy::Ignored, ui->tableFooter->sizePolicy().verticalPolicy());
    ui->dataTabButton->setChecked(true);
    // toggled, not clicked: VoiceOver and other accessibility clients press a checkable
    // button by toggling it, which emits no clicked signal.
    const std::pair<QToolButton *, Tab> tabs[] = {
        {ui->dataTabButton, Tab::Data}, {ui->structureTabButton, Tab::Structure}, {ui->indexTabButton, Tab::Indexes}};
    for (const auto &entry : tabs)
        connect(entry.first, &QToolButton::toggled, this, [this, tab = entry.second](bool checked) {
            if (checked && m_tab != tab)
                setTab(tab);
        });

    connect(ui->addRowButton, &QPushButton::clicked, this, [this] {
        switch (m_tab) {
        case Tab::Data: addRow(); break;
        case Tab::Structure: m_structureEditor->addColumn(); break;
        case Tab::Indexes: m_structureEditor->addIndex(); break;
        }
    });
    connect(ui->moveUpButton, &QToolButton::clicked, this, [this] { m_structureEditor->moveSelected(-1); });
    connect(ui->moveDownButton, &QToolButton::clicked, this, [this] { m_structureEditor->moveSelected(1); });

    Theme::setIconButton(ui->toggleFilterButton, "search", tr("フィルター（Ctrl+F）"));
    Theme::setIconButton(ui->rowFilterSettingsButton, "settings", tr("絞り込み"));
    Theme::setIconButton(ui->prevPageButton, "chevron-left", tr("前のページ"));
    Theme::setIconButton(ui->nextPageButton, "chevron-right", tr("次のページ"));
    ui->toggleFilterButton->setCheckable(true);
    connect(ui->toggleFilterButton, &QToolButton::toggled, this, &TableTab::setFilterBarVisible);
    connect(ui->rowFilterSettingsButton, &QToolButton::clicked, this,
            [this] { setFilterBarVisible(!ui->filterBar->isVisible()); });

    connect(ui->prevPageButton, &QToolButton::clicked, this, [this] {
        if (m_offset == 0 || !confirmDiscard())
            return;
        m_offset = qMax(0, m_offset - AppSettings::pageSize());
        loadData();
    });
    connect(ui->nextPageButton, &QToolButton::clicked, this, [this] {
        if (!confirmDiscard())
            return;
        m_offset += AppSettings::pageSize();
        loadData();
    });

    auto *columnsMenu = new QMenu(ui->columnsButton);
    ui->columnsButton->setMenu(columnsMenu);
    connect(columnsMenu, &QMenu::aboutToShow, this, &TableTab::showColumnsMenu);

    connect(ui->triggersButton, &QPushButton::clicked, this, &TableTab::showTriggers);
    connect(ui->ddlButton, &QPushButton::clicked, this, &TableTab::showDdl);
}

void TableTab::setupFilterBar()
{
    ui->filterBar->setVisible(false);
    ui->filterSettingsButton->hide();  // SPEC leaves its behaviour undecided

    auto *applyMenu = new QMenu(ui->filterApplyAllButton);
    applyMenu->addAction(tr("すべて適用"), this, &TableTab::applyFilters);
    applyMenu->addAction(tr("クリア"), this, &TableTab::clearFilters);
    ui->filterApplyAllButton->setMenu(applyMenu);
    connect(ui->filterApplyAllButton, &QToolButton::clicked, this, &TableTab::applyFilters);
    connect(ui->filterClearButton, &QPushButton::clicked, this, &TableTab::clearFilters);
    connect(ui->filterSqlButton, &QPushButton::clicked, this, &TableTab::showFilterSql);
    connect(ui->filterExportButton, &QPushButton::clicked, this, &TableTab::exportFiltered);
}

void TableTab::setupShortcuts()
{
    auto shortcut = [](const QKeySequence &key, QWidget *scope) {
        auto *s = new QShortcut(key, scope);
        s->setContext(Qt::WidgetWithChildrenShortcut);
        return s;
    };
    connect(shortcut(QKeySequence(Qt::CTRL | Qt::Key_F), this), &QShortcut::activated, this,
            [this] { setFilterBarVisible(!ui->filterBar->isVisible()); });
    connect(shortcut(QKeySequence(Qt::CTRL | Qt::Key_I), this), &QShortcut::activated, this, [this] {
        if (!ui->filterBar->isVisible()) {
            setFilterBarVisible(true);
            return;
        }
        const int at = focusedFilterRow();
        insertFilterRow(at < 0 ? int(m_filterRows.size()) : at + 1)->focusFirstField();
    });
    connect(shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), ui->filterBar), &QShortcut::activated, this,
            [this] {
                const int at = focusedFilterRow();
                if (!m_filterRows.isEmpty())
                    removeFilterRow(m_filterRows.at(at < 0 ? int(m_filterRows.size()) - 1 : at));
            });
    for (int key : {int(Qt::Key_Return), int(Qt::Key_Enter)})
        connect(shortcut(QKeySequence(Qt::CTRL | Qt::Key(key)), ui->filterBar), &QShortcut::activated, this,
                &TableTab::applyFilters);
    for (int step : {-1, 1})
        connect(shortcut(QKeySequence(Qt::CTRL | (step < 0 ? Qt::Key_Up : Qt::Key_Down)), ui->filterBar),
                &QShortcut::activated, this, [this, step] {
                    const int next = focusedFilterRow() + step;
                    if (next >= 0 && next < m_filterRows.size())
                        m_filterRows.at(next)->focusFirstField();
                });
}

// Clicking a column header sorts on the server: ascending, then descending, then back to
// the key order. Only the data tab sorts; the structure grids keep their own order.
// The header flips its indicator on every click, so it is always set back from m_sort*.
void TableTab::sortByColumn(int section)
{
    const QString column = m_data->columnNames().value(section);
    if (m_sortColumn != column)
        setSort(column, Qt::AscendingOrder);
    else if (m_sortOrder == Qt::AscendingOrder)
        setSort(column, Qt::DescendingOrder);
    else
        setSort({}, m_sortOrder);
}

void TableTab::setSort(const QString &column, Qt::SortOrder order)
{
    if (m_tab == Tab::Data && confirmDiscard()) {
        m_sortColumn = column;
        m_sortOrder = order;
        m_offset = 0;
        loadData();
    }
    updateSortIndicator();
}

void TableTab::showHeaderMenu(const QPoint &pos)
{
    QHeaderView *header = ui->dataTable->horizontalHeader();
    const int section = header->logicalIndexAt(pos);
    if (m_tab != Tab::Data || section < 0)
        return;
    const QString column = m_data->columnNames().value(section);
    QMenu menu(header);
    menu.addAction(tr("列名をコピー"), this, [column] { QApplication::clipboard()->setText(column); });
    menu.addAction(tr("この列を非表示"), this, [this, column] {
        m_hiddenColumns.insert(column);
        applyHiddenColumns();
    });
    menu.addAction(tr("この列でフィルタリング"), this, [this, column] {
        setFilterBarVisible(true);
        m_filterRows.first()->setColumn(column);
        m_filterRows.first()->focusFirstField();
    });
    menu.addAction(tr("列幅を自動調整"), this, [this, section] {
        fitColumn(ui->dataTable, section);
    });
    menu.addAction(tr("列の表示と位置をリセット"), this, [this, header] {
        m_hiddenColumns.clear();
        applyHiddenColumns();
        for (int logical = 0; logical < header->count(); ++logical)
            header->moveSection(header->visualIndex(logical), logical);
    });
    menu.addSeparator();
    menu.addAction(tr("昇順で並べ替え"), this, [this, column] { setSort(column, Qt::AscendingOrder); });
    menu.addAction(tr("降順で並べ替え"), this, [this, column] { setSort(column, Qt::DescendingOrder); });
    menu.addAction(tr("並べ替えを解除"), this, [this] { setSort({}, m_sortOrder); })
        ->setEnabled(!m_sortColumn.isEmpty());
    menu.exec(header->viewport()->mapToGlobal(pos));
}

void TableTab::updateSortIndicator()
{
    QHeaderView *header = ui->dataTable->horizontalHeader();
    const int section = m_tab == Tab::Data && !m_sortColumn.isEmpty()
                            ? int(m_data->columnNames().indexOf(m_sortColumn))
                            : -1;
    header->setSortIndicatorShown(section >= 0);
    header->setSortIndicator(section, m_sortOrder);
}

// For actions that reload the rows (paging, filtering): only row edits are at stake.
bool TableTab::confirmDiscard()
{
    if (!m_data->hasChanges())
        return true;
    const auto answer = QMessageBox::question(this, tr("未確定の変更"),
                                              tr("コミットしていない変更があります。破棄して続けますか？"),
                                              QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Discard)
        return false;
    m_data->discardChanges();
    return true;
}

void TableTab::setTab(Tab tab)
{
    m_tab = tab;
    const bool data = tab == Tab::Data;
    ui->dataTabButton->setChecked(data);
    ui->structureTabButton->setChecked(tab == Tab::Structure);
    ui->indexTabButton->setChecked(tab == Tab::Indexes);

    ui->structureNameEdit->setReadOnly(m_database != m_ctx->database());
    ui->structureHeader->setVisible(tab == Tab::Structure);
    ui->indexHeader->setVisible(tab == Tab::Indexes);
    ui->filterBar->setVisible(data && ui->toggleFilterButton->isChecked());
    // Hidden, not disabled: the structure buttons take their place in the footer, which would
    // otherwise be too narrow for both in longer languages and clip the buttons.
    QWidget *const dataOnly[] = {ui->toggleFilterButton, ui->rowFilterSettingsButton, ui->columnsButton,
                                 ui->prevPageButton, ui->nextPageButton};
    for (QWidget *w : dataOnly)
        w->setVisible(data);
    ui->triggersButton->setVisible(tab == Tab::Structure && SqlDialect::supports(m_ctx->dbType(), SqlDialect::Feature::Triggers));
    ui->ddlButton->setVisible(tab == Tab::Structure);
    ui->moveUpButton->setVisible(tab == Tab::Structure);
    ui->moveDownButton->setVisible(tab == Tab::Structure);
    ui->addRowButton->setText(data ? tr("＋ 行") : tab == Tab::Structure ? tr("＋ 列") : tr("＋ インデックス"));

    setTableModel(data ? static_cast<QAbstractItemModel *>(m_data)
                       : tab == Tab::Structure ? m_structureEditor->columnsGrid() : m_structureEditor->indexesGrid());
    // Indexes are edited in a dialog (double-click), columns in place like data cells.
    ui->dataTable->setEditTriggers(tab == Tab::Indexes ? QAbstractItemView::NoEditTriggers
                                                       : QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    ui->dataTable->horizontalHeader()->setStretchLastSection(!data);
    ui->dataTable->horizontalHeader()->setSectionsMovable(data);
    updateSortIndicator();
    ui->dataTable->verticalHeader()->setVisible(data);
    if (!data)
        ui->dataTable->resizeColumnsToContents();
    updateRowCount();
    updateStructureActions();
    emit undoStateChanged();

    if (data) {
        applyHiddenColumns();
        onSelectionChanged();
        if (m_data->table().table != m_table)
            reloadCurrentTab();
    } else {
        if (m_active)
            emit m_ctx->selectionCleared();
        reloadCurrentTab();
    }
}

void TableTab::setTableModel(QAbstractItemModel *model)
{
    if (ui->dataTable->model() == model)
        return;
    QItemSelectionModel *old = ui->dataTable->selectionModel();
    ui->dataTable->setModel(model);
    delete old;
    connect(ui->dataTable->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &TableTab::onSelectionChanged);
}

void TableTab::reloadCurrentTab()
{
    withKeys([this] {
        ui->primaryKeyEdit->setText(m_keys.join(QStringLiteral(", ")));
        switch (m_tab) {
        case Tab::Data: loadData(); break;
        case Tab::Structure:
        case Tab::Indexes:
            // A reload would throw staged edits away; they are reloaded on commit or discard.
            if (!m_structureEditor->hasPendingChanges())
                m_structureEditor->load();
            break;
        }
    });
}

void TableTab::withKeys(const std::function<void()> &then)
{
    if (m_keysLoaded) {
        then();
        return;
    }
    const quint64 id = m_keysRequest = ++m_requestId;
    const QString sql = SqlDialect::primaryKey(m_ctx->dbType(), m_database, m_table);
    m_ctx->session()->exec(
        sql, this,
        [this, id, then](const QueryResult &r) {
            if (id != m_keysRequest)
                return;
            m_keys.clear();
            for (const Row &row : r.rows)
                m_keys << row.value(0).toString();
            m_keysLoaded = true;
            then();
        },
        false);
}

FilterSql::SelectSpec TableTab::selectSpec() const
{
    FilterSql::SelectSpec spec;
    spec.database = m_database;
    spec.table = m_table;
    spec.type = m_ctx->dbType();
    spec.where = m_where;
    if (m_sortColumn.isEmpty()) {
        spec.orderBy = m_keys.value(0);
    } else {
        spec.orderBy = m_sortColumn;
        spec.descending = m_sortOrder == Qt::DescendingOrder;
        spec.thenBy = m_keys.value(0);
    }
    spec.limit = AppSettings::pageSize();
    spec.offset = m_offset;
    return spec;
}

void TableTab::loadData()
{
    const quint64 id = m_dataRequest = ++m_requestId;
    const TableRef ref{m_database, m_table, m_ctx->dbType()};
    m_ctx->session()->exec(FilterSql::select(selectSpec()), this, [this, id, ref](const QueryResult &r) {
        if (id != m_dataRequest)
            return;
        m_committing = false;
        // ER_BAD_FIELD_ERROR naming the sort column: it was renamed or dropped. A bad filter must keep the sort.
        if (!r.ok() && !m_sortColumn.isEmpty() && r.errorKind == ErrorKind::UnknownColumn && r.error.contains(m_sortColumn)) {
            m_sortColumn.clear();
            updateSortIndicator();
            loadData();
            return;
        }
        if (!r.ok()) {
            m_data->clear();
            m_pageRows = 0;
            m_totalRows = 0;
            updateRowCount();
            QMessageBox::warning(this, tr("データを読み込めません"), r.error);
            return;
        }
        QList<ColumnInfo> columns = r.columns;
        if (!m_keys.isEmpty())
            for (ColumnInfo &c : columns)
                c.primaryKey = m_keys.contains(c.name);
        m_data->setTable(ref, columns, r.rows, m_keys, m_offset);
        m_pageRows = int(r.rows.size());
        updateSortIndicator();

        const QStringList names = m_data->columnNames();
        for (FilterRowWidget *row : std::as_const(m_filterRows))
            if (row->columns() != names)
                row->setColumns(names);
        if (m_tab == Tab::Data) {
            for (int c = 0; c < names.size(); ++c)
                fitColumn(ui->dataTable, c);
            applyHiddenColumns();
            if (m_active)
                emit m_ctx->selectionCleared();
        }
        updateRowCount();
        loadCount();
        if (m_pendingFilter)
            applyPendingFilter();
    });
}

void TableTab::loadCount()
{
    const quint64 id = m_countRequest = ++m_requestId;
    m_ctx->session()->exec(
        FilterSql::count(selectSpec()), this,
        [this, id](const QueryResult &r) {
            if (id != m_countRequest)
                return;
            m_totalRows = (r.ok() && !r.rows.isEmpty()) ? r.rows.first().value(0).toLongLong() : -1;
            updateRowCount();
        },
        false);
}

void TableTab::updateRowCount()
{
    ui->prevPageButton->setEnabled(m_tab == Tab::Data && m_offset > 0);
    ui->nextPageButton->setEnabled(m_tab == Tab::Data && m_totalRows >= 0 && m_offset + m_pageRows < m_totalRows);
    auto filtered = [](int shown, int total, const QString &totalText) {
        return shown == total ? totalText : QStringLiteral("%1 / %2").arg(formatCount(shown), totalText);
    };
    switch (m_tab) {
    case Tab::Data: {
        const QString total = m_totalRows < 0 ? QStringLiteral("…") : formatCount(m_totalRows);
        QString shown;
        if (m_pageRows == 0)
            shown = QStringLiteral("0");
        else if (!m_where.isEmpty() && m_offset == 0)
            shown = formatCount(m_pageRows);
        else
            shown = QStringLiteral("%1–%2").arg(formatCount(m_offset + 1), formatCount(m_offset + m_pageRows));
        ui->rowCountLabel->setText(m_where.isEmpty() ? tr("%1 / %2 行").arg(shown, total)
                                                     : tr("%1 / %2 行（絞り込み中）").arg(shown, total));
        break;
    }
    case Tab::Structure:
    case Tab::Indexes: {
        const bool columns = m_tab == Tab::Structure;
        const int total = columns ? m_structureEditor->columnCount() : m_structureEditor->indexCount();
        const QString count = filtered(ui->dataTable->model()->rowCount(), total,
                                       columns ? tr("%Ln 列", nullptr, total) : tr("%Ln 件", nullptr, total));
        const int pending = m_structureEditor->pendingCount();
        ui->rowCountLabel->setText(pending == 0 ? count : tr("%1（変更 %2 件）").arg(count).arg(pending));
        break;
    }
    }
}

void TableTab::updateStructureActions()
{
    ui->moveUpButton->setEnabled(m_structureEditor->canMoveSelected(-1));
    ui->moveDownButton->setEnabled(m_structureEditor->canMoveSelected(1));
}

void TableTab::applyHiddenColumns()
{
    if (ui->dataTable->model() != m_data)
        return;
    const QStringList names = m_data->columnNames();
    for (int c = 0; c < names.size(); ++c)
        ui->dataTable->setColumnHidden(c, m_hiddenColumns.contains(names.at(c)));
}

void TableTab::showColumnsMenu()
{
    QMenu *menu = ui->columnsButton->menu();
    menu->clear();
    for (const QString &name : m_data->columnNames()) {
        QAction *action = menu->addAction(name);
        action->setCheckable(true);
        action->setChecked(!m_hiddenColumns.contains(name));
        connect(action, &QAction::toggled, this, [this, name](bool shown) {
            if (shown)
                m_hiddenColumns.remove(name);
            else
                m_hiddenColumns.insert(name);
            applyHiddenColumns();
        });
    }
    menu->addSeparator();
    menu->addAction(tr("すべて表示"), this, [this] {
        m_hiddenColumns.clear();
        applyHiddenColumns();
    });
}

bool TableTab::hasPendingChanges() const
{
    return m_data->hasChanges() || m_structureEditor->hasPendingChanges();
}

QStringList TableTab::pendingStatements() const
{
    QStringList statements = m_data->pendingStatements();
    if (m_structureEditor->hasPendingChanges())
        statements << m_structureEditor->pendingSql();
    return statements;
}

void TableTab::commitChanges()
{
    if (m_committing || !hasPendingChanges() || !m_structureEditor->confirmCommit())
        return;
    // Stays set until the reload lands so a second click cannot replay the same statements.
    m_committing = true;
    if (!m_data->hasChanges()) {
        commitStructure(false);
        return;
    }
    // Row edits first: they were written against the structure as it is now.
    m_ctx->session()->execBatch(m_data->pendingStatements(), true, this, [this](const QList<QueryResult> &results) {
        for (const QueryResult &r : results) {
            if (!r.ok()) {
                m_committing = false;
                QMessageBox::warning(this, tr("コミットに失敗しました"),
                                     tr("次の文でエラーが発生しました。変更は保留されたままです。\n\n%1\n\n%2")
                                         .arg(r.sql, r.error));
                return;
            }
        }
        commitStructure(true);
    });
}

void TableTab::commitStructure(bool dataCommitted)
{
    if (!m_structureEditor->hasPendingChanges()) {
        loadData();
        return;
    }
    m_structureEditor->commit([this, dataCommitted](bool ok) {
        if (ok) {
            // Key columns and the left pane's table information follow the new structure.
            m_keysLoaded = false;
            withKeys([this] {
                ui->primaryKeyEdit->setText(m_keys.join(QStringLiteral(", ")));
                loadData();
            });
            emit m_ctx->tablesChanged();
        } else if (dataCommitted) {
            loadData();
        } else {
            m_committing = false;
        }
    });
}

void TableTab::discardChanges()
{
    m_data->discardChanges();
    m_structureEditor->discardChanges();
}

bool TableTab::canUndo() const
{
    return m_tab == Tab::Data ? m_data->canUndo() : m_structureEditor->canUndo();
}

bool TableTab::canRedo() const
{
    return m_tab == Tab::Data ? m_data->canRedo() : m_structureEditor->canRedo();
}

void TableTab::undo()
{
    if (m_tab == Tab::Data)
        m_data->undo();
    else
        m_structureEditor->undo();
}

void TableTab::redo()
{
    if (m_tab == Tab::Data)
        m_data->redo();
    else
        m_structureEditor->redo();
}

QList<int> TableTab::selectedRows() const
{
    QList<int> rows;
    const QItemSelectionModel *sm = ui->dataTable->selectionModel();
    if (!sm)
        return rows;
    for (const QItemSelectionRange &range : sm->selection())
        for (int r = range.top(); r <= range.bottom(); ++r)
            if (!rows.contains(r))
                rows << r;
    std::sort(rows.begin(), rows.end());
    return rows;
}

void TableTab::onSelectionChanged()
{
    updateStructureActions();
    if (!m_active || m_tab != Tab::Data || ui->dataTable->model() != m_data)
        return;
    const QList<int> rows = selectedRows();
    if (rows.isEmpty()) {
        emit m_ctx->selectionCleared();
        return;
    }
    const int current = ui->dataTable->currentIndex().row();
    const int row = rows.contains(current) ? current : rows.first();
    if (row < m_data->rowCount())
        emit m_ctx->rowSelected(m_data->columnNames(), m_data->rowValues(row));
}

void TableTab::copyRows(RowFormat format)
{
    const QList<int> rows = selectedRows();
    if (rows.isEmpty())
        return;
    QStringList names;
    QList<bool> numeric;
    QList<Row> values;
    QAbstractItemModel *model = ui->dataTable->model();
    if (model == m_data) {
        names = m_data->columnNames();
        numeric = numericFlags(m_data->columns());
        for (int r : rows)
            values << m_data->rowValues(r);
    } else {
        for (int c = 0; c < model->columnCount(); ++c)
            names << model->headerData(c, Qt::Horizontal).toString();
        for (int r : rows) {
            Row row;
            for (int c = 0; c < model->columnCount(); ++c)
                row << model->index(r, c).data();
            values << row;
        }
    }
    QApplication::clipboard()->setText(RowFormatter::format(format, names, values, m_data->table(), m_keys, numeric));
}

void TableTab::copyCell(const QModelIndex &index)
{
    if (!index.isValid() || index.model() != m_data)
        return;
    QApplication::clipboard()->setText(RowFormatter::displayText(m_data->rowValues(index.row()).value(index.column())));
}

void TableTab::duplicateSelected()
{
    const QList<int> rows = selectedRows();
    if (m_tab != Tab::Data || rows.isEmpty())
        return;
    const int first = m_data->rowCount();
    m_data->duplicateRows(rows);
    const int last = m_data->rowCount() - 1;
    if (last < first)
        return;
    QItemSelection selection(m_data->index(first, 0), m_data->index(last, m_data->columnCount() - 1));
    ui->dataTable->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
    ui->dataTable->scrollTo(m_data->index(last, 0));
}

void TableTab::deleteSelected()
{
    if (m_tab != Tab::Data) {
        m_structureEditor->deleteSelected();
        return;
    }
    const QList<int> rows = selectedRows();
    if (rows.isEmpty())
        return;
    const QString what = rows.size() == 1 ? tr("%1 行目").arg(m_data->rowOffset() + rows.first() + 1)
                                          : tr("%1 行").arg(rows.size());
    if (AppSettings::confirmRowDelete()
        && QMessageBox::question(this, tr("行を削除"),
                                 tr("%1を削除しますか？\nコミットするまでデータベースには反映されません。").arg(what),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
               != QMessageBox::Yes)
        return;
    m_data->deleteRows(rows);
}

void TableTab::addRow()
{
    if (m_tab != Tab::Data || m_data->columnCount() == 0)
        return;
    const int row = m_data->addRow();
    const QModelIndex index = m_data->index(row, 0);
    ui->dataTable->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    ui->dataTable->scrollTo(index);
}

void TableTab::setCellKind(const QModelIndex &index, bool toNull)
{
    if (!index.isValid() || index.model() != m_data)
        return;
    m_data->setCell(index.row(), index.column(),
                    TableEditModel::Cell{toNull ? TableEditModel::Cell::Kind::Null : TableEditModel::Cell::Kind::Default, {}});
}

// Whatever the clipboard holds: one value fills the column of every selected row; tabs and
// newlines lay it out as a grid from the clicked cell on, clipped at the edge of the page.
void TableTab::pasteCells(const QModelIndex &index)
{
    QString text = QApplication::clipboard()->text();
    if (!index.isValid() || index.model() != m_data || text.isEmpty())
        return;
    if (text.endsWith('\n'))
        text.chop(text.endsWith(QLatin1String("\r\n")) ? 2 : 1);
    const auto setText = [this](int row, int column, const QString &value) {
        m_data->setCell(row, column, {TableEditModel::Cell::Kind::Value, value});
    };
    if (!text.contains('\t') && !text.contains('\n')) {
        QList<int> rows = selectedRows();
        if (!rows.contains(index.row()))
            rows = {index.row()};
        for (int row : rows)
            setText(row, index.column(), text);
        return;
    }
    const QStringList lines = text.split('\n');
    for (int r = 0; r < lines.size() && index.row() + r < m_data->rowCount(); ++r) {
        QString line = lines.at(r);
        if (line.endsWith('\r'))
            line.chop(1);
        const QStringList values = line.split('\t');
        for (int c = 0; c < values.size() && index.column() + c < m_data->columnCount(); ++c)
            setText(index.row() + r, index.column() + c, values.at(c));
    }
}

void TableTab::quickFilter(const QModelIndex &index, FilterOp op)
{
    if (!index.isValid() || index.model() != m_data || !confirmDiscard())
        return;
    const QString column = m_data->columnNames().value(index.column());
    const QString value = RowFormatter::displayText(m_data->rowValues(index.row()).value(index.column()));
    setFilterBarVisible(true);
    resetFilterRows();
    m_filterRows.first()->setCondition(column, op, value);
    applyFilters();
}

void TableTab::filterBy(const QString &column, FilterOp op, const QString &value)
{
    m_pendingFilter = FilterCondition{true, FilterTarget::Column, column, op, value};
    if (!m_data->columnNames().isEmpty())
        applyPendingFilter();
}

void TableTab::applyPendingFilter()
{
    const FilterCondition filter = *std::exchange(m_pendingFilter, std::nullopt);
    setFilterBarVisible(true);
    resetFilterRows();
    m_filterRows.first()->setCondition(filter.column, filter.op, filter.value);
    applyFilters();
}

void TableTab::copyColumnValues(int column)
{
    QStringList values;
    for (int r = 0; r < m_data->rowCount(); ++r)
        values << RowFormatter::displayText(m_data->rowValues(r).value(column));
    QApplication::clipboard()->setText(values.join('\n'));
}

void TableTab::showCellValue(const QModelIndex &index)
{
    QString text = RowFormatter::displayText(m_data->rowValues(index.row()).value(index.column()));
    const QJsonDocument json = QJsonDocument::fromJson(text.toUtf8());
    if (!json.isNull())
        text = QString::fromUtf8(json.toJson(QJsonDocument::Indented));
    openTextDialog(this, m_data->columnNames().value(index.column()), QStringLiteral("cellValueText"), QSize(560, 360))
        ->setPlainText(text);
}

// The rows as shown, pending edits included, so nothing is fetched again.
void TableTab::exportPage()
{
    const auto request = TransferUi::askExport(this, tr("エクスポート"), m_table, m_data->columnNames(),
                                               {m_ctx->database(), m_table, m_ctx->dbType()});
    if (!request)
        return;
    QSaveFile file(request->path);
    if (file.open(QIODevice::WriteOnly)) {
        RowWriter writer(request->format, &file, request->options);
        writer.begin(m_data->columnNames(), numericFlags(m_data->columns()));
        for (int r = 0; r < m_data->rowCount(); ++r)
            writer.row(m_data->rowValues(r));
        writer.end();
        if (file.commit())
            return;
    }
    QMessageBox::warning(this, tr("エクスポートに失敗しました"), file.errorString());
}

void TableTab::showContextMenu(const QPoint &pos)
{
    if (m_tab != Tab::Data) {
        m_structureEditor->showContextMenu(pos);
        return;
    }
    const QModelIndex index = ui->dataTable->indexAt(pos);
    QItemSelectionModel *sm = ui->dataTable->selectionModel();
    if (index.isValid() && !sm->isRowSelected(index.row(), {}))
        sm->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    const QList<int> rows = selectedRows();
    const int n = int(rows.size());
    // The row count is part of one pattern so that each language places it in its own way.
    const auto withCount = [n](const QString &text) { return n > 1 ? tr("%1（%2 行）").arg(text).arg(n) : text; };

    QMenu menu(ui->dataTable);
    if (n > 1)
        Theme::addMenuHeading(&menu, tr("%1 行を選択中").arg(n));
    else if (n == 1)
        Theme::addMenuHeading(&menu, tr("%1 行目").arg(m_data->rowOffset() + rows.first() + 1));

    m_copyAction->setText(withCount(tr("コピー")));
    m_copyAction->setEnabled(n > 0);
    menu.addAction(m_copyAction);
    menu.addAction(withCount(tr("列名付きでコピー")), this, [this] { copyRows(RowFormat::TsvWithHeader); })->setEnabled(n > 0);
    QMenu *formats = menu.addMenu(withCount(tr("形式を指定してコピー")));
    formats->setEnabled(n > 0);
    const QList<QPair<QString, RowFormat>> formatItems = {
        {tr("CSV"), RowFormat::Csv},          {tr("JSON"), RowFormat::Json},       {tr("Markdown 表"), RowFormat::Markdown},
        {tr("INSERT 文"), RowFormat::Insert}, {tr("UPDATE 文"), RowFormat::Update},
    };
    for (const auto &item : formatItems) {
        const RowFormat format = item.second;
        formats->addAction(item.first, this, [this, format] { copyRows(format); });
    }
    menu.addAction(tr("セルの値をコピー"), this, [this, index] { copyCell(index); })->setEnabled(index.isValid());
    menu.addAction(tr("列の全値をコピー"), this, [this, index] { copyColumnValues(index.column()); })
        ->setEnabled(index.isValid());
    const bool cellEditable = index.isValid() && m_data->rowState(index.row()) != TableEditModel::RowState::Deleted;
    menu.addAction(tr("ペースト"), this, [this, index] { pasteCells(index); })->setEnabled(cellEditable);
    menu.addAction(tr("値を拡大表示"), this, [this, index] { showCellValue(index); })->setEnabled(index.isValid());
    menu.addSeparator();

    QMenu *quick = menu.addMenu(tr("クイックフィルター"));
    quick->setEnabled(index.isValid());
    if (index.isValid()) {
        const QString column = m_data->columnNames().value(index.column());
        const QVariant value = m_data->rowValues(index.row()).value(index.column());
        const bool isNull = !value.isValid() || value.isNull();
        const QList<QPair<QString, FilterOp>> quickItems = {
            {tr("%1 = 値").arg(column), FilterOp::Eq},
            {tr("%1 ≠ 値").arg(column), FilterOp::Ne},
            {tr("%1 を含む").arg(column), FilterOp::Contains},
        };
        for (const auto &item : quickItems) {
            const FilterOp op = item.second;
            quick->addAction(item.first, this, [this, index, op] { quickFilter(index, op); })->setEnabled(!isNull);
        }
        const FilterOp nullOp = isNull ? FilterOp::IsNull : FilterOp::IsNotNull;
        quick->addAction(isNull ? tr("%1 IS NULL").arg(column) : tr("%1 IS NOT NULL").arg(column), this,
                         [this, index, nullOp] { quickFilter(index, nullOp); });
    }
    menu.addSeparator();

    m_duplicateAction->setText(withCount(tr("行を複製")));
    m_duplicateAction->setEnabled(n > 0);
    menu.addAction(m_duplicateAction);
    menu.addAction(tr("NULL にする"), this, [this, index] { setCellKind(index, true); })->setEnabled(cellEditable);
    menu.addAction(tr("空文字にする"), this, [this, index] {
        m_data->setCell(index.row(), index.column(), {TableEditModel::Cell::Kind::Value, QString()});
    })->setEnabled(cellEditable);
    menu.addAction(tr("デフォルト値にする"), this, [this, index] { setCellKind(index, false); })->setEnabled(cellEditable);
    menu.addAction(tr("新しい行を追加"), this, &TableTab::addRow);
    menu.addSeparator();
    menu.addAction(tr("更新"), this, [this] {
        if (confirmDiscard())
            loadData();
    });
    menu.addAction(tr("ページを書き出す"), this, &TableTab::exportPage);
    menu.addAction(tr("詳細を表示"), this, [this] {
        onSelectionChanged();
        emit m_ctx->showDetailsRequested();
    })->setEnabled(n > 0);
    menu.addSeparator();
    if (n > 0) {
        QAction *remove = Theme::addDangerAction(&menu, withCount(tr("行を削除…")));
        connect(remove, &QAction::triggered, this, &TableTab::deleteSelected, Qt::QueuedConnection);
    }

    menu.exec(ui->dataTable->viewport()->mapToGlobal(pos));
    m_copyAction->setText(tr("コピー"));
    m_duplicateAction->setText(tr("行を複製"));
    m_copyAction->setEnabled(true);
    m_duplicateAction->setEnabled(true);
}

// The rename itself is LeftPane's: it refuses a taken name and runs RENAME TABLE.
void TableTab::renameFromHeader()
{
    const QString name = ui->structureNameEdit->text().trimmed();
    if (!name.isEmpty() && name != m_table) {
        QString question = tr("テーブル「%1」の名前を「%2」に変更しますか？").arg(m_table, name);
        if (hasPendingChanges())
            question += QStringLiteral("\n\n") + tr("コミットしていない変更は破棄されます。");
        if (QMessageBox::question(this, tr("テーブル名の変更"), question, QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel)
            != QMessageBox::Yes) {
            ui->structureNameEdit->setText(m_table);
            return;
        }
        emit m_ctx->renameTableRequested(m_table, name, this);
    }
    ui->structureNameEdit->setText(m_table);
}

void TableTab::showTriggers()
{
    QDialog *dialog = makeDialog(this, tr("トリガー — %1").arg(m_table));
    dialog->setObjectName(QStringLiteral("triggersDialog"));
    auto *layout = new QVBoxLayout(dialog);
    auto *empty = new QLabel(tr("トリガーはありません"), dialog);
    empty->setObjectName(QStringLiteral("triggersEmpty"));
    empty->setProperty("role", "empty");
    empty->setAlignment(Qt::AlignCenter);
    layout->addWidget(empty);
    auto *view = new QTableView(dialog);
    view->setObjectName(QStringLiteral("triggerList"));
    view->setModel(new QStandardItemModel(view));
    view->setFont(Theme::monoFont(12));
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(view);
    auto *text = new QPlainTextEdit(dialog);
    text->setObjectName(QStringLiteral("triggerText"));
    text->setReadOnly(true);
    text->setFont(Theme::monoFont(12));
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    new SqlHighlighter(text->document());
    layout->addWidget(text);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QPushButton *add = buttons->addButton(tr("＋ トリガー"), QDialogButtonBox::ActionRole);
    add->setObjectName(QStringLiteral("triggerAddButton"));
    QPushButton *drop = buttons->addButton(tr("削除"), QDialogButtonBox::ActionRole);
    drop->setObjectName(QStringLiteral("triggerDeleteButton"));
    drop->setEnabled(false);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);

    const auto selected = [view] {
        const QModelIndex row = view->currentIndex();
        return row.isValid() ? view->model()->index(row.row(), 0).data().toString() : QString();
    };
    connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, dialog, [this, view, text, drop, selected] {
        const QString name = selected();
        drop->setEnabled(!name.isEmpty());
        text->clear();
        if (name.isEmpty())
            return;
        m_ctx->session()->exec(QStringLiteral("SHOW CREATE TRIGGER %1;").arg(SqlText::qualified(m_database, name)), view,
                               [text, name, selected](const QueryResult &r) {
                                   if (selected() == name)
                                       text->setPlainText(r.ok() ? r.rows.value(0).value(2).toString() + ';' : QStringLiteral("-- ") + r.error);
                               });
    });
    connect(add, &QPushButton::clicked, dialog, [this, dialog] {
        const QString head = QStringLiteral("CREATE TRIGGER `");
        const QString sql = head + QStringLiteral("` BEFORE INSERT ON %1\nFOR EACH ROW\nSET @trigger_ran = 1;\n")
                                       .arg(SqlText::qualified(m_database, m_table));
        dialog->accept();
        emit m_ctx->openSqlRequested(sql, int(head.size()));
    });
    connect(drop, &QPushButton::clicked, dialog, [this, dialog, selected] {
        const QString name = selected();
        QMessageBox box(QMessageBox::Warning, tr("トリガーを削除"),
                        tr("トリガー「%1」を削除しますか？").arg(name) + QStringLiteral("\n\n") + tr("この操作は元に戻せません。"),
                        QMessageBox::Cancel, dialog);
        QPushButton *confirm = box.addButton(tr("削除"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != confirm)
            return;
        m_ctx->session()->exec(QStringLiteral("DROP TRIGGER %1;").arg(SqlText::qualified(m_database, name)), dialog,
                               [this, dialog](const QueryResult &r) {
                                   if (!r.ok())
                                       QMessageBox::warning(dialog, tr("実行できませんでした"), r.sql + QStringLiteral("\n\n") + r.error);
                                   reloadTriggers(dialog);
                               });
    });
    dialog->resize(760, 460);
    dialog->open();
    reloadTriggers(dialog);
}

void TableTab::reloadTriggers(QDialog *dialog)
{
    const QString sql = QStringLiteral("SELECT TRIGGER_NAME, ACTION_TIMING, EVENT_MANIPULATION FROM information_schema.TRIGGERS "
                                       "WHERE EVENT_OBJECT_SCHEMA = %1 AND EVENT_OBJECT_TABLE = %2 ORDER BY TRIGGER_NAME;")
                            .arg(literal(m_database), literal(m_table));
    m_ctx->session()->exec(sql, dialog, [this, dialog](const QueryResult &r) {
        auto *view = dialog->findChild<QTableView *>(QStringLiteral("triggerList"));
        auto *empty = dialog->findChild<QLabel *>(QStringLiteral("triggersEmpty"));
        auto *model = qobject_cast<QStandardItemModel *>(view->model());
        fillModel(model, {tr("名前"), tr("タイミング"), tr("イベント")}, r);
        empty->setText(r.ok() ? tr("トリガーはありません") : r.error);
        empty->setVisible(model->rowCount() == 0);
        view->setVisible(model->rowCount() > 0);
        view->resizeColumnsToContents();
        if (model->rowCount() > 0)
            view->setCurrentIndex(model->index(0, 0));
        else {
            dialog->findChild<QPlainTextEdit *>(QStringLiteral("triggerText"))->clear();
            dialog->findChild<QPushButton *>(QStringLiteral("triggerDeleteButton"))->setEnabled(false);
        }
    });
}

void TableTab::showDdl()
{
    const QString table = m_table;
    const QStringList statements = {
        SqlDialect::createTable(m_ctx->dbType(), m_database, table),
        SqlDialect::tableFacts(m_ctx->dbType(), m_database, table)};
    m_ctx->session()->execBatch(statements, false, this, [this, table](const QList<QueryResult> &results) {
        const QueryResult &r = results.first();
        QPlainTextEdit *text = openTextDialog(this, tr("DDL — %1").arg(table), QStringLiteral("ddlText"), QSize(720, 420));
        text->setPlainText(r.ok() ? (r.rows.isEmpty() ? QString() : r.rows.first().value(1).toString() + ';')
                                  : QStringLiteral("-- ") + r.error);
        new SqlHighlighter(text->document());
        if (results.size() < 2 || results.at(1).rows.isEmpty())
            return;
        const Row info = results.at(1).rows.first();
        const auto field = [&info](int i) { return info.value(i).isNull() ? QStringLiteral("-") : info.value(i).toString(); };
        auto *header = new QLabel(tr("エンジン: %1　AUTO_INCREMENT: %2　推定行数: %3　作成日時: %4")
                                      .arg(field(0), field(1), field(2), SqlText::localDateTime(info.value(3))),
                                  text->window());
        header->setObjectName(QStringLiteral("ddlInfo"));
        header->setTextInteractionFlags(Qt::TextSelectableByMouse);
        static_cast<QVBoxLayout *>(text->window()->layout())->insertWidget(0, header);
    });
}

void TableTab::setFilterBarVisible(bool visible)
{
    if (visible && m_tab != Tab::Data)
        setTab(Tab::Data);
    if (visible && m_filterRows.isEmpty())
        resetFilterRows();
    ui->filterBar->setVisible(visible);
    {
        const QSignalBlocker blocker(ui->toggleFilterButton);
        ui->toggleFilterButton->setChecked(visible);
    }
    if (visible && !m_filterRows.isEmpty())
        m_filterRows.first()->focusFirstField();
}

FilterRowWidget *TableTab::insertFilterRow(int index)
{
    auto *row = new FilterRowWidget(ui->filterBar);
    const QStringList names = m_data->columnNames();
    row->setColumns(names);
    row->setColumn(names.contains(QStringLiteral("id")) ? QStringLiteral("id") : names.value(0));
    index = qBound(0, index, int(m_filterRows.size()));
    ui->filterRowsLayout->insertWidget(index, row);
    m_filterRows.insert(index, row);
    connect(row, &FilterRowWidget::applyRequested, this, &TableTab::applyFilters);
    connect(row, &FilterRowWidget::removeRequested, this, [this, row] { removeFilterRow(row); });
    connect(row, &FilterRowWidget::addRequested, this,
            [this, row] { insertFilterRow(int(m_filterRows.indexOf(row)) + 1)->focusFirstField(); });
    return row;
}

void TableTab::removeFilterRow(FilterRowWidget *row)
{
    const int at = int(m_filterRows.indexOf(row));
    if (at < 0)
        return;
    if (m_filterRows.size() == 1) {
        deleteFilterRows();
        setFilterBarVisible(false);
        if (!m_where.isEmpty() && confirmDiscard()) {
            m_where.clear();
            m_offset = 0;
            loadData();
        }
        ui->dataTable->setFocus();
        return;
    }
    m_filterRows.removeAt(at);
    ui->filterRowsLayout->removeWidget(row);
    row->hide();
    row->deleteLater();
    m_filterRows.at(qMin(at, int(m_filterRows.size()) - 1))->focusFirstField();
}

void TableTab::deleteFilterRows()
{
    for (FilterRowWidget *row : std::as_const(m_filterRows)) {
        ui->filterRowsLayout->removeWidget(row);
        row->hide();
        row->deleteLater();
    }
    m_filterRows.clear();
}

void TableTab::resetFilterRows()
{
    deleteFilterRows();
    insertFilterRow(0);
}

QList<FilterCondition> TableTab::filterConditions() const
{
    QList<FilterCondition> conditions;
    for (const FilterRowWidget *row : m_filterRows)
        conditions << row->condition();
    return conditions;
}

void TableTab::applyFilters()
{
    if (!confirmDiscard())
        return;
    m_where = FilterSql::whereClause(filterConditions(), m_data->columnNames(), m_ctx->dbType());
    m_offset = 0;
    loadData();
}

void TableTab::clearFilters()
{
    if (!confirmDiscard())
        return;
    resetFilterRows();
    m_filterRows.first()->focusFirstField();
    if (m_where.isEmpty())
        return;
    m_where.clear();
    m_offset = 0;
    loadData();
}

int TableTab::focusedFilterRow() const
{
    const QWidget *focus = QApplication::focusWidget();
    for (int i = 0; i < m_filterRows.size(); ++i)
        if (m_filterRows.at(i)->isAncestorOf(focus))
            return i;
    return -1;
}

void TableTab::showFilterSql()
{
    FilterSql::SelectSpec spec = selectSpec();
    spec.where = FilterSql::whereClause(filterConditions(), m_data->columnNames(), m_ctx->dbType());
    spec.offset = 0;

    auto *popup = new QFrame(ui->filterSqlButton, Qt::Popup);
    popup->setObjectName(QStringLiteral("filterSqlPopup"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setProperty("role", "group");
    auto *layout = new QVBoxLayout(popup);
    layout->setContentsMargins(12, 10, 12, 10);
    auto *label = new QLabel(QStringLiteral("-- %1 --\n%2").arg(tr("現在のフィルター"), FilterSql::select(spec)), popup);
    label->setFont(Theme::monoFont(12));
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setWordWrap(true);
    label->setMaximumWidth(720);
    layout->addWidget(label);
    popup->adjustSize();
    popup->move(ui->filterSqlButton->mapToGlobal(QPoint(0, ui->filterSqlButton->height() + 2)));
    popup->show();
}

void TableTab::exportFiltered()
{
    const auto request = TransferUi::askExport(this, tr("エクスポート"), m_table, m_data->columnNames(),
                                               {m_ctx->database(), m_table, m_ctx->dbType()});
    if (!request)
        return;
    // All pages: the paged SELECT without its LIMIT/OFFSET tail.
    FilterSql::SelectSpec spec = selectSpec();
    spec.limit = 0;
    const QString sql = FilterSql::select(spec);
    const QList<DataTransfer::RowExport> items{{m_table, sql, request->path}};
    DbTask *task = m_ctx->session()->runTask([format = request->format, items, options = request->options](
                                                 DbClient &client, DbTask &t) {
        return DataTransfer::exportRows(client, t, format, items, options);
    });
    TransferUi::track(this, tr("エクスポート"), tr("エクスポートに失敗しました"), task);
}
