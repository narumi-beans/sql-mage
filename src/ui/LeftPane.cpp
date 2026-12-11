#include "ui/LeftPane.h"

#include "core/AppSettings.h"
#include "core/RowFormat.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "db/DataTransfer.h"
#include "ui/Theme.h"
#include "ui/TransferUi.h"
#include "ui/WorkspaceContext.h"
#include "ui_MainWindow.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QMessageBox>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

namespace {

enum Role {
    KindRole = Qt::UserRole + 1,  // Kind
    CountRole,                    // section: number of children
    SubTextRole,                  // list: second line
    FilterRole,                   // list: text matched by the search box
    SqlRole,                      // list: full SQL
    NameRole,                     // saved query name
    PinnedRole,                   // table: kept at the top of the list
};

enum class Kind { Section, Table, View, Routine, Message };

constexpr int kImportBatchRows = 200;

Kind kindOf(const QModelIndex &index)
{
    return Kind(index.data(KindRole).toInt());
}

bool isTable(const QModelIndex &index)
{
    const Kind k = kindOf(index);
    return index.isValid() && (k == Kind::Table || k == Kind::View);
}

QString firstLine(const QString &sql)
{
    for (const QString &line : sql.split(QLatin1Char('\n'))) {
        if (!line.trimmed().isEmpty())
            return line.trimmed();
    }
    return {};
}

QFont uiFont(int pixelSize)
{
    QFont f = QApplication::font();
    f.setPixelSize(pixelSize);
    return f;
}

// Section rows draw their child count in the sub color after the name (mock: 「テーブル  12」).
class ObjectTreeDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(qMax(s.height(), 24));
        return s;
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        if (index.data(PinnedRole).toBool()) {
            painter->save();
            painter->setPen(Theme::instance().tokens().sub);
            painter->drawText(option.rect.adjusted(0, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("★"));
            painter->restore();
        }
        if (kindOf(index) != Kind::Section)
            return;
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        const QWidget *w = opt.widget;
        const QRect textRect = w->style()->subElementRect(QStyle::SE_ItemViewItemText, &opt, w);
        const QFontMetrics fm(opt.font);
        const int x = textRect.left() + fm.horizontalAdvance(opt.text) + 10;
        painter->save();
        painter->setFont(opt.font);
        painter->setPen(Theme::instance().tokens().sub);
        painter->drawText(QRect(x, textRect.top(), textRect.right() - x, textRect.height()), Qt::AlignVCenter,
                          QString::number(index.data(CountRole).toInt()));
        painter->restore();
    }
};

// Two-line list rows for saved queries (name / SQL) and history (time / SQL).
class TwoLineDelegate : public QStyledItemDelegate {
public:
    TwoLineDelegate(bool history, QObject *parent) : QStyledItemDelegate(parent), m_history(history) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {100, 42}; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        opt.icon = QIcon();
        const QWidget *w = opt.widget;
        w->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);

        const ThemeTokens &t = Theme::instance().tokens();
        const bool selected = opt.state & QStyle::State_Selected;
        const QRect r = opt.rect.adjusted(8, 5, -8, -5);
        const QRect top(r.left(), r.top(), r.width(), r.height() / 2);
        const QRect bottom(r.left(), r.top() + r.height() / 2 + 1, r.width(), r.height() / 2);

        painter->save();
        QFont first = m_history ? uiFont(11) : uiFont(12);
        painter->setFont(first);
        painter->setPen(selected ? QColor(Qt::white) : (m_history ? t.sub : t.text));
        painter->drawText(top, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(first).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, top.width()));
        QFont mono = Theme::monoFont(11);
        painter->setFont(mono);
        painter->setPen(selected ? QColor(Qt::white) : (m_history ? t.text : t.sub));
        painter->drawText(bottom, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(mono).elidedText(index.data(SubTextRole).toString(), Qt::ElideRight, bottom.width()));
        if (m_history && !selected) {
            painter->setPen(t.border);
            painter->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
        }
        painter->restore();
    }

private:
    bool m_history;
};

struct CsvField {
    QString text;
    bool quoted = false;
};

// RFC 4180 reader. Quoted fields may contain separators, quotes ("") and newlines.
QList<QList<CsvField>> parseCsv(const QString &data)
{
    QList<QList<CsvField>> records;
    QList<CsvField> record;
    CsvField field;
    bool inQuotes = false;
    bool any = false;
    for (int i = 0; i < data.size(); ++i) {
        const QChar c = data[i];
        if (inQuotes) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < data.size() && data[i + 1] == QLatin1Char('"')) {
                    field.text += c;
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field.text += c;
            }
            continue;
        }
        if (c == QLatin1Char('"')) {
            inQuotes = true;
            field.quoted = true;
            any = true;
        } else if (c == QLatin1Char(',')) {
            record << field;
            field = {};
            any = true;
        } else if (c == QLatin1Char('\r') || c == QLatin1Char('\n')) {
            if (c == QLatin1Char('\r') && i + 1 < data.size() && data[i + 1] == QLatin1Char('\n'))
                ++i;
            if (any || !field.text.isEmpty()) {
                record << field;
                records << record;
            }
            record.clear();
            field = {};
            any = false;
        } else {
            field.text += c;
            any = true;
        }
    }
    if (any || !field.text.isEmpty()) {
        record << field;
        records << record;
    }
    return records;
}

// One statement about a table: "drop", "truncate" or "select".
QString scriptLine(DbType type, const QString &kind, const QString &table, bool view, const QString &schema)
{
    const QString name = type == DbType::SqlServer ? SqlDialect::qualified(type, schema, table) : SqlDialect::quoteIdent(type, table);
    if (kind == QLatin1String("drop"))
        return QStringLiteral("%1 %2;").arg(view ? QStringLiteral("DROP VIEW") : QStringLiteral("DROP TABLE"), name);
    if (kind == QLatin1String("truncate"))
        return SqlDialect::truncate(type, table, schema);
    return SqlDialect::selectFirst(type, name, 100);
}

QString tableList(const QStringList &tables)
{
    QStringList lines;
    for (const QString &t : tables)
        lines << QStringLiteral("・") + t;
    return lines.join(QLatin1Char('\n'));
}

} // namespace

LeftPane::LeftPane(Ui::MainWindow *ui, WorkspaceContext *ctx, QObject *parent) : QObject(parent), ui(ui), m_ctx(ctx)
{
    setupTabs();
    setupObjectTree();
    setupQueryLists();
    connect(m_ctx, &WorkspaceContext::renameTableRequested, this, &LeftPane::renameTableTo);
    reload();
}

void LeftPane::setupTabs()
{
    ui->leftTabGroup->setExclusive(true);
    // Never narrower than the three tab labels need, in whatever language they are.
    const QMargins margins = ui->leftPane->layout()->contentsMargins();
    ui->leftPane->setMinimumWidth(qMax(ui->leftPane->minimumWidth(), ui->leftTabs->sizeHint().width() + margins.left() + margins.right()));
    ui->leftTabGroup->setId(ui->leftItemsTab, 0);
    ui->leftTabGroup->setId(ui->leftQueriesTab, 1);
    ui->leftTabGroup->setId(ui->leftHistoryTab, 2);
    connect(ui->leftTabGroup, &QButtonGroup::idClicked, this, &LeftPane::switchTab);

    ui->leftSearchEdit->addAction(Theme::icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
    connect(ui->leftSearchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_searchText[m_activeTab] = text;
        QSortFilterProxyModel *proxies[] = {m_objectsProxy, m_savedProxy, m_historyProxy};
        proxies[m_activeTab]->setFilterFixedString(text);
        if (m_activeTab == 0 && !text.isEmpty())
            ui->objectTree->expandAll();
    });

    Theme::setIconButton(ui->newObjectButton, QStringLiteral("plus"), tr("新規作成"));
    Theme::setIconButton(ui->newObjectMenuButton, QStringLiteral("chevron-down"), tr("作成する種類を選ぶ"));
    ui->newObjectMenuButton->setIconSize(QSize(10, 10));
    connect(ui->newObjectButton, &QToolButton::clicked, this, [this] { runTableAction(QStringLiteral("newTable"), {}); });
    connect(ui->newObjectMenuButton, &QToolButton::clicked, this, &LeftPane::showNewObjectMenu);

    switchTab(0);
}

void LeftPane::switchTab(int index)
{
    static const char *const placeholders[] = {
        QT_TR_NOOP("テーブルを検索"),
        QT_TR_NOOP("クエリを検索"),
        QT_TR_NOOP("履歴を検索"),
    };
    m_activeTab = index;
    if (QAbstractButton *button = ui->leftTabGroup->button(index))
        button->setChecked(true);
    QWidget *pages[] = {ui->itemsPage, ui->queriesPage, ui->historyPage};
    ui->leftStack->setCurrentWidget(pages[index]);
    ui->leftSearchEdit->setPlaceholderText(tr(placeholders[index]));
    const QSignalBlocker block(ui->leftSearchEdit);
    ui->leftSearchEdit->setText(m_searchText[index]);
}

void LeftPane::showNewObjectMenu()
{
    QMenu menu(ui->newObjectMenuButton);
    menu.addAction(tr("新規テーブル…"), this, [this] { runTableAction(QStringLiteral("newTable"), {}); });
    menu.addAction(tr("新規ビュー…"), this, [this] { runTableAction(QStringLiteral("newView"), {}); });
    if (SqlDialect::supports(m_ctx->dbType(), SqlDialect::Feature::Routines))
        menu.addAction(tr("新規関数…"), this, [this] { runTableAction(QStringLiteral("newFunction"), {}); });
    menu.addSeparator();
    addDatabaseActions(&menu);
    menu.exec(ui->newObjectMenuButton->mapToGlobal(QPoint(0, ui->newObjectMenuButton->height())));
}

void LeftPane::setupObjectTree()
{
    m_objects = new QStandardItemModel(this);
    m_objectsProxy = new QSortFilterProxyModel(this);
    m_objectsProxy->setSourceModel(m_objects);
    m_objectsProxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_objectsProxy->setRecursiveFilteringEnabled(true);

    QTreeView *tree = ui->objectTree;
    tree->setModel(m_objectsProxy);
    tree->setItemDelegate(new ObjectTreeDelegate(tree));
    tree->header()->hide();
    tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setExpandsOnDoubleClick(false);
    tree->setIndentation(14);
    tree->setIconSize(QSize(14, 14));
    tree->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(tree, &QTreeView::clicked, this, [this](const QModelIndex &index) {
        if (kindOf(index) == Kind::Section) {
            ui->objectTree->setExpanded(index, !ui->objectTree->isExpanded(index));
            return;
        }
        // Ctrl/Shift+click only extends the selection (SPEC §6.3).
        if (isTable(index) && QApplication::keyboardModifiers() == Qt::NoModifier)
            emit m_ctx->openTableRequested(index.data().toString());
    });
    connect(tree, &QTreeView::customContextMenuRequested, this, &LeftPane::showTableMenu);

    auto *rename = new QShortcut(QKeySequence(Qt::Key_F2), tree, nullptr, nullptr, Qt::WidgetShortcut);
    connect(rename, &QShortcut::activated, this, [this] {
        const QStringList tables = selectedTables();
        if (tables.size() == 1)
            runTableAction(QStringLiteral("rename"), tables);
    });
    for (const QKeySequence &key : {QKeySequence(Qt::Key_Delete), QKeySequence(Qt::CTRL | Qt::Key_Backspace)}) {
        auto *drop = new QShortcut(key, tree, nullptr, nullptr, Qt::WidgetShortcut);
        connect(drop, &QShortcut::activated, this, [this] {
            const QStringList tables = selectedTables();
            if (!tables.isEmpty())
                runTableAction(QStringLiteral("drop"), tables);
        });
    }
}

void LeftPane::reload()
{
    const quint64 generation = ++m_generation;
    const QString db = m_ctx->database();
    if (db.isEmpty()) {
        m_objects->clear();
        ui->itemsStack->setCurrentWidget(ui->itemsEmptyPage);
        return;
    }
    ui->itemsStack->setCurrentWidget(ui->itemsTreePage);
    const DbType type = m_ctx->dbType();
    m_pendingRoutines = QueryResult();
    if (SqlDialect::supports(type, SqlDialect::Feature::Routines))
        m_ctx->session()->exec(
            SqlDialect::routines(type, db),
            this,
            [this, generation](const QueryResult &r) {
                if (generation == m_generation)
                    m_pendingRoutines = r;
            },
            false);
    m_ctx->session()->exec(
        SqlDialect::tables(type, db),
        this,
        [this, generation](const QueryResult &r) {
            // Both queries run in submission order, so the routines have arrived by now.
            if (generation == m_generation)
                rebuildObjects(m_pendingRoutines, r);
        },
        false);
}

void LeftPane::rebuildObjects(const QueryResult &routines, const QueryResult &tables)
{
    const QStringList keep = m_reselect.isEmpty() ? selectedTables() : m_reselect;
    m_reselect.clear();

    bool functionsOpen = false;
    bool tablesOpen = true;
    if (m_objects->rowCount() == 2) {
        functionsOpen = ui->objectTree->isExpanded(m_objectsProxy->mapFromSource(m_objects->index(0, 0)));
        tablesOpen = ui->objectTree->isExpanded(m_objectsProxy->mapFromSource(m_objects->index(1, 0)));
    }

    m_objects->clear();
    auto section = [](const QString &name) {
        auto *item = new QStandardItem(name);
        item->setData(int(Kind::Section), KindRole);
        item->setFlags(Qt::ItemIsEnabled);
        item->setFont(uiFont(12));
        return item;
    };
    auto addMessage = [](QStandardItem *parent, const QString &text) {
        auto *item = new QStandardItem(text);
        item->setData(int(Kind::Message), KindRole);
        item->setFlags(Qt::ItemIsEnabled);
        item->setForeground(Theme::instance().tokens().danger);
        item->setToolTip(text);
        parent->appendRow(item);
    };

    QStandardItem *functions = section(tr("関数"));
    if (!routines.ok())
        addMessage(functions, routines.error);
    for (const Row &row : routines.rows) {
        auto *item = new QStandardItem(Theme::icon(QStringLiteral("function")), row.value(0).toString());
        item->setData(int(Kind::Routine), KindRole);
        item->setToolTip(row.value(1).toString());
        item->setFlags(Qt::ItemIsEnabled);
        functions->appendRow(item);
    }
    functions->setData(int(routines.rows.size()), CountRole);

    QStandardItem *tablesSection = section(tr("テーブル"));
    if (!tables.ok())
        addMessage(tablesSection, tables.error);
    QStringList pinned = AppSettings::pinnedTables(m_ctx->session()->config().id, m_ctx->database());
    QList<Row> rows = tables.rows;
    if (tables.ok()) {
        // A table dropped by any means leaves no pin behind.
        const QStringList stale = [&] {
            QStringList gone;
            for (const QString &name : std::as_const(pinned))
                if (std::none_of(rows.begin(), rows.end(), [&](const Row &row) { return row.value(0).toString() == name; }))
                    gone << name;
            return gone;
        }();
        if (!stale.isEmpty()) {
            for (const QString &name : stale)
                pinned.removeAll(name);
            AppSettings::setPinnedTables(m_ctx->session()->config().id, m_ctx->database(), pinned);
        }
    }
    std::stable_partition(rows.begin(), rows.end(), [&](const Row &row) { return pinned.contains(row.value(0).toString()); });
    for (const Row &row : rows) {
        const bool view = row.value(1).toString().contains(QLatin1String("VIEW"));
        auto *item = new QStandardItem(Theme::icon(QStringLiteral("table")), row.value(0).toString());
        item->setData(int(view ? Kind::View : Kind::Table), KindRole);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        QStringList notes;
        if (view)
            notes << tr("ビュー");
        if (pinned.contains(item->text())) {
            item->setData(true, PinnedRole);
            notes << tr("固定済み");
        }
        item->setToolTip(notes.join(QStringLiteral("・")));
        tablesSection->appendRow(item);
    }
    tablesSection->setData(int(tables.rows.size()), CountRole);

    m_objects->appendRow(functions);
    m_objects->appendRow(tablesSection);
    ui->objectTree->setExpanded(m_objectsProxy->mapFromSource(functions->index()), functionsOpen);
    ui->objectTree->setExpanded(m_objectsProxy->mapFromSource(tablesSection->index()), tablesOpen);
    if (!m_searchText[0].isEmpty())
        ui->objectTree->expandAll();
    selectTables(keep);
}

void LeftPane::selectTables(const QStringList &names)
{
    QItemSelection selection;
    QModelIndex first;
    QStandardItem *tablesSection = m_objects->item(1);
    if (!tablesSection)
        return;
    for (int i = 0; i < tablesSection->rowCount(); ++i) {
        QStandardItem *item = tablesSection->child(i);
        if (!names.contains(item->text()))
            continue;
        const QModelIndex index = m_objectsProxy->mapFromSource(item->index());
        if (!index.isValid())
            continue;
        selection.select(index, index);
        if (!first.isValid() || item->text() == names.first())
            first = index;
    }
    QItemSelectionModel *model = ui->objectTree->selectionModel();
    model->select(selection, QItemSelectionModel::ClearAndSelect);
    if (first.isValid())
        model->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
}

QStringList LeftPane::selectedTables() const
{
    QStringList names;
    if (!ui->objectTree->selectionModel())
        return names;
    QModelIndexList rows = ui->objectTree->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
    for (const QModelIndex &index : rows) {
        if (isTable(index))
            names << index.data().toString();
    }
    return names;
}

QStringList LeftPane::viewNames() const
{
    QStringList names;
    if (const QStandardItem *section = m_objects->item(1)) {
        for (int i = 0; i < section->rowCount(); ++i)
            if (Kind(section->child(i)->data(KindRole).toInt()) == Kind::View)
                names << section->child(i)->text();
    }
    return names;
}

QStringList LeftPane::allTables() const
{
    QStringList names;
    if (QStandardItem *tables = m_objects->item(1)) {
        for (int i = 0; i < tables->rowCount(); ++i)
            names << tables->child(i)->text();
    }
    return names;
}

void LeftPane::showTableMenu(const QPoint &pos)
{
    QTreeView *tree = ui->objectTree;
    const QModelIndex index = tree->indexAt(pos);
    if (!isTable(index)) {
        if (m_ctx->database().isEmpty())
            return;
        QMenu menu(tree);
        Theme::addMenuHeading(&menu, m_ctx->database());
        addDatabaseActions(&menu);
        menu.exec(tree->viewport()->mapToGlobal(pos));
        return;
    }
    // A right-click outside the selection acts on that one table but leaves the selection
    // alone, so the sidebar keeps showing the table that is open in the editor.
    const QStringList tables =
        tree->selectionModel()->isSelected(index) ? selectedTables() : QStringList{index.data().toString()};
    const int n = int(tables.size());
    if (n == 0)
        return;
    const bool multi = n > 1;
    // The table count is part of one pattern so that each language places it in its own way.
    auto label = [&](const QString &base, bool ellipsis) {
        return (multi ? tr("%1（%2 個）").arg(base).arg(n) : base) + (ellipsis ? QStringLiteral("…") : QString());
    };

    QMenu menu(tree);
    Theme::addMenuHeading(&menu, multi ? tr("%1 個のテーブルを選択中").arg(n) : tables.first());
    auto add = [&](const QString &text, const QString &action) {
        return menu.addAction(text, this, [this, action, tables] { runTableAction(action, tables); });
    };
    add(label(tr("テーブルを開く"), false), QStringLiteral("open"));
    add(label(tr("構造を開く"), false), QStringLiteral("openStructure"));
    menu.addSeparator();
    add(tr("インポート…"), QStringLiteral("import"));
    add(label(tr("エクスポート"), true), QStringLiteral("export"));
    menu.addSeparator();
    add(label(tr("SELECT 文を SQL エディタで開く"), false), QStringLiteral("select"));
    add(label(tr("テーブル名をコピー"), false), QStringLiteral("copyName"));
    add(label(tr("CREATE TABLE 文をコピー"), false), QStringLiteral("copyCreate"));
    QMenu *scripts = menu.addMenu(label(tr("スクリプトをコピー"), false));
    const std::pair<QString, QString> scriptKinds[] = {{QStringLiteral("CREATE TABLE"), QStringLiteral("copyCreate")},
                                                       {QStringLiteral("DROP TABLE"), QStringLiteral("scriptDrop")},
                                                       {QStringLiteral("TRUNCATE"), QStringLiteral("scriptTruncate")},
                                                       {tr("SELECT 先頭 100 行"), QStringLiteral("scriptSelect")}};
    for (const auto &item : scriptKinds)
        scripts->addAction(item.first, this, [this, kind = item.second, tables] { runTableAction(kind, tables); });
    add(label(tr("複製"), false), QStringLiteral("duplicate"));
    if (!multi)
        add(tr("名前を変更…"), QStringLiteral("rename"))->setShortcut(QKeySequence(Qt::Key_F2));
    menu.addSeparator();
    const QStringList pinned = AppSettings::pinnedTables(m_ctx->session()->config().id, m_ctx->database());
    const bool allPinned = std::all_of(tables.begin(), tables.end(), [&](const QString &t) { return pinned.contains(t); });
    add(label(allPinned ? tr("固定を解除") : tr("先頭に固定"), false), allPinned ? QStringLiteral("unpin") : QStringLiteral("pin"));
    if (!multi)
        add(tr("項目の概要"), QStringLiteral("overview"));
    menu.addSeparator();
    connect(Theme::addDangerAction(&menu, label(tr("データを空にする（TRUNCATE）"), true)), &QAction::triggered, this,
            [this, tables] { runTableAction(QStringLiteral("truncate"), tables); });
    connect(Theme::addDangerAction(&menu, label(tr("削除"), true)), &QAction::triggered, this,
            [this, tables] { runTableAction(QStringLiteral("drop"), tables); });
    menu.addSeparator();
    add(tr("新規テーブル…"), QStringLiteral("newTable"));
    menu.addSeparator();
    addDatabaseActions(&menu);
    menu.exec(tree->viewport()->mapToGlobal(pos));
}

void LeftPane::addDatabaseActions(QMenu *menu)
{
    const bool hasDatabase = !m_ctx->database().isEmpty();
    menu->addAction(tr("SQL ファイルをインポート…"), this, [this] { importSql(); })->setEnabled(hasDatabase);
    if (SqlDialect::supports(m_ctx->dbType(), SqlDialect::Feature::SqlDump))
        menu->addAction(tr("データベース全体をエクスポート（SQL）…"), this, &LeftPane::exportDatabase)->setEnabled(hasDatabase);
}

void LeftPane::runTableAction(const QString &action, const QStringList &tables)
{
    if (action == QLatin1String("import")) {
        for (const QString &t : tables)
            importTable(t);
    } else if (action == QLatin1String("export")) {
        exportTables(tables);
    } else if (action == QLatin1String("select")) {
        QStringList lines;
        for (const QString &t : tables)
            lines << scriptLine(m_ctx->dbType(), action, t, false, m_ctx->database());
        emit m_ctx->openSqlRequested(lines.join(QLatin1Char('\n')));
    } else if (action == QLatin1String("copyName")) {
        QApplication::clipboard()->setText(tables.join(QLatin1Char('\n')));
    } else if (action == QLatin1String("copyCreate")) {
        copyCreateStatements(tables);
    } else if (action.startsWith(QLatin1String("script"))) {
        copyScript(action.mid(6).toLower(), tables);
    } else if (action == QLatin1String("open")) {
        for (const QString &t : tables)
            emit m_ctx->openTableRequested(t);
    } else if (action == QLatin1String("openStructure")) {
        for (const QString &t : tables)
            emit m_ctx->openStructureRequested(t);
    } else if (action == QLatin1String("pin") || action == QLatin1String("unpin")) {
        setPinned(tables, action == QLatin1String("pin"));
    } else if (action == QLatin1String("overview")) {
        if (tables.size() == 1)
            showOverview(tables.first());
    } else if (action == QLatin1String("duplicate")) {
        duplicateTables(tables);
    } else if (action == QLatin1String("rename")) {
        if (tables.size() == 1)
            renameTable(tables.first());
    } else if (action == QLatin1String("truncate") || action == QLatin1String("drop")) {
        runDestructive(action, tables);
    } else if (action == QLatin1String("newTable")) {
        emit m_ctx->openSqlRequested(SqlDialect::newTableTemplate(m_ctx->dbType()));
    } else if (action == QLatin1String("newView")) {
        emit m_ctx->openSqlRequested(SqlDialect::newViewTemplate(m_ctx->dbType()));
    } else if (action == QLatin1String("newFunction")) {
        const QString sql = SqlDialect::newFunctionTemplate(m_ctx->dbType());
        if (!sql.isEmpty())
            emit m_ctx->openSqlRequested(sql);
    }
}

void LeftPane::importTable(const QString &table)
{
    QWidget *window = ui->objectTree->window();
    const QString path = QFileDialog::getOpenFileName(window, tr("%1 にインポート").arg(table), {},
                                                      tr("CSV (*.csv);;SQL (*.sql);;すべてのファイル (*)"));
    if (path.isEmpty())
        return;
    // A SQL script is not about this one table: it runs against the database.
    if (path.endsWith(QLatin1String(".sql"), Qt::CaseInsensitive)) {
        importSql(path);
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(window, tr("インポートできません"), file.errorString());
        return;
    }
    QString text = QString::fromUtf8(file.readAll());
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    const QList<QList<CsvField>> records = parseCsv(text);
    if (records.size() < 2) {
        QMessageBox::warning(window, tr("インポートできません"), tr("ヘッダー行とデータ行が必要です。"));
        return;
    }
    const DbType type = m_ctx->dbType();
    QStringList columns;
    for (const CsvField &f : records.first())
        columns << SqlDialect::quoteIdent(type, f.text.trimmed());
    const QString head = QStringLiteral("INSERT INTO %1 (%2) VALUES ").arg(SqlDialect::quoteIdent(type, table), columns.join(", "));

    QStringList statements;
    QStringList values;
    for (int r = 1; r < records.size(); ++r) {
        QStringList cells;
        for (int c = 0; c < columns.size(); ++c) {
            const CsvField f = records[r].value(c);
            // An unquoted empty field is NULL, matching what the CSV export writes for NULL.
            cells << ((f.text.isEmpty() && !f.quoted) ? QStringLiteral("NULL") : SqlDialect::literal(type, f.text));
        }
        values << QLatin1Char('(') + cells.join(", ") + QLatin1Char(')');
        if (values.size() == kImportBatchRows || r == records.size() - 1) {
            statements << head + values.join(", ") + QLatin1Char(';');
            values.clear();
        }
    }
    const int rowCount = int(records.size() - 1);
    m_ctx->session()->execBatch(statements, true, this, [window, table, rowCount](const QList<QueryResult> &results) {
        for (const QueryResult &r : results) {
            if (!r.ok()) {
                QMessageBox::warning(window, tr("インポートに失敗しました"),
                                     tr("%1 へのインポートを取り消しました。\n\n%2").arg(table, r.error));
                return;
            }
        }
        QMessageBox::information(window, tr("インポート"), tr("%1 に %2 行をインポートしました。").arg(table).arg(rowCount));
    });
}

void LeftPane::exportTables(const QStringList &tables)
{
    using TransferUi::FileFormat;
    QWidget *window = ui->objectTree->window();
    const DbType type = m_ctx->dbType();
    // Without a dump, several tables go out as CSV or JSON; one table can still be INSERT statements.
    const bool dump = SqlDialect::supports(type, SqlDialect::Feature::SqlDump);
    const QList<FileFormat> formats = dump ? QList<FileFormat>{FileFormat::Csv, FileFormat::Json, FileFormat::Sql}
                                           : QList<FileFormat>{FileFormat::Csv, FileFormat::Json};
    FileFormat format = formats.first();
    QStringList paths;
    if (tables.size() == 1) {
        // The dialog lists the columns, which only the server knows.
        const QString table = tables.first();
        m_ctx->session()->exec(SqlDialect::selectFirst(type, SqlDialect::qualified(type, m_ctx->database(), table), 0),
                               this, [this, window, table, type, dump](const QueryResult &r) {
            const auto request = TransferUi::askExport(window, tr("%1 をエクスポート").arg(table), table, r.columnNames(),
                                                       {m_ctx->database(), table, type}, dump);
            if (!request)
                return;
            if (request->format == RowFormat::Insert && dump)
                exportSql({table}, request->path);
            else
                exportTablesAsRows({table}, request->format, {request->path}, request->options);
        });
        return;
    } else {
        QStringList names;
        for (FileFormat f : formats)
            names << TransferUi::formatName(f);
        bool ok = false;
        const QString chosen = QInputDialog::getItem(window, tr("%1（%2 個）").arg(tr("エクスポート")).arg(tables.size()), tr("形式"), names,
                                                     0, false, &ok);
        if (!ok)
            return;
        format = formats.value(names.indexOf(chosen), formats.first());
        if (format == FileFormat::Sql) {
            // Several tables make one script, in an order that loads back.
            const auto target = TransferUi::askSaveFile(window, tr("%1（%2 個）").arg(tr("エクスポート")).arg(tables.size()),
                                                        m_ctx->database(), {FileFormat::Sql});
            if (!target)
                return;
            paths << target->path;
        } else {
            const QString dir = QFileDialog::getExistingDirectory(window, tr("書き出し先のフォルダ"));
            if (dir.isEmpty())
                return;
            for (const QString &t : tables)
                paths << QDir(dir).filePath(t + TransferUi::formatSuffix(format));
        }
    }
    if (format == FileFormat::Sql)
        exportSql(tables, paths.first());
    else
        exportTablesAsRows(tables, format == FileFormat::Json ? RowFormat::Json : RowFormat::Csv, paths);
}

void LeftPane::exportDatabase()
{
    const auto target = TransferUi::askSaveFile(ui->objectTree->window(), tr("%1 をエクスポート").arg(m_ctx->database()),
                                                m_ctx->database(), {TransferUi::FileFormat::Sql});
    if (target)
        exportSql({}, target->path);
}

void LeftPane::exportSql(const QStringList &objects, const QString &path)
{
    DataTransfer::DumpRequest request;
    request.database = m_ctx->database();
    request.objects = objects;
    request.server = m_ctx->session()->serverInfo().version;
    request.path = path;
    DbTask *task = m_ctx->session()->runTask([request](DbClient &client, DbTask &t) mutable {
        request.target = client.target();
        return DataTransfer::exportSqlDump(t, request);
    });
    TransferUi::track(ui->objectTree->window(), tr("エクスポート"), tr("エクスポートに失敗しました"), task);
}

void LeftPane::importSql(const QString &chosen)
{
    QWidget *window = ui->objectTree->window();
    const QString path = !chosen.isEmpty() ? chosen
                                           : QFileDialog::getOpenFileName(window, tr("SQL ファイルをインポート"), {},
                                                                          tr("SQL (*.sql);;すべてのファイル (*)"));
    if (path.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("SQL ファイルをインポート"),
                    tr("データベース「%1」に対して「%2」の文を順に実行します。").arg(m_ctx->database(), QFileInfo(path).fileName()),
                    QMessageBox::Cancel, window);
    box.setInformativeText(tr("同じ名前のテーブルは置き換えられることがあります。途中でエラーになった場合、そこまでの変更は元に戻りません。"));
    QPushButton *run = box.addButton(tr("実行"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() == run)
        importSqlFile(path);
}

void LeftPane::importSqlFile(const QString &path)
{
    QWidget *window = ui->objectTree->window();
    DataTransfer::ImportRequest request;
    request.database = m_ctx->database();
    request.path = path;
    auto summary = std::make_shared<DataTransfer::ImportSummary>();
    DbTask *task = m_ctx->session()->runTask([request, summary](DbClient &client, DbTask &t) mutable {
        request.target = client.target();
        return DataTransfer::importSql(t, request, summary.get());
    });
    // Whatever the outcome, part of the script may have changed the database.
    connect(task, &DbTask::finished, this, [this] { emit m_ctx->tablesChanged(); });
    TransferUi::track(window, tr("SQL ファイルをインポート"), tr("インポートに失敗しました"), task, [window, summary] {
        TransferUi::notify(window, false, tr("インポート"), tr("%L1 文を実行しました。").arg(summary->statements));
    });
}

void LeftPane::exportTablesAsRows(const QStringList &tables, RowFormat format, const QStringList &paths,
                                  const ExportOptions &options)
{
    QList<DataTransfer::RowExport> items;
    for (int i = 0; i < tables.size(); ++i)
        items << DataTransfer::RowExport{tables[i],
                                         QStringLiteral("SELECT * FROM %1;").arg(SqlDialect::qualified(m_ctx->dbType(), m_ctx->database(), tables[i])),
                                         paths.value(i)};
    DbTask *task = m_ctx->session()->runTask(
        [format, items, options](DbClient &client, DbTask &t) { return DataTransfer::exportRows(client, t, format, items, options); });
    TransferUi::track(ui->objectTree->window(), tr("エクスポート"), tr("エクスポートに失敗しました"), task);
}

void LeftPane::copyCreateStatements(const QStringList &tables)
{
    struct Collected {
        QStringList statements;
        int remaining;
    };
    auto collected = std::make_shared<Collected>(Collected{QStringList(tables.size(), QString()), int(tables.size())});
    for (int i = 0; i < tables.size(); ++i) {
        m_ctx->session()->exec(
            SqlDialect::createTable(m_ctx->dbType(), m_ctx->database(), tables[i]), this,
            [collected, i](const QueryResult &r) {
                collected->statements[i] = r.ok() && !r.rows.isEmpty()
                                               ? r.rows.first().value(1).toString()
                                               : QStringLiteral("-- ") + r.error;
                if (--collected->remaining == 0)
                    QApplication::clipboard()->setText(collected->statements.join(QStringLiteral(";\n\n")) + QLatin1Char(';'));
            },
            false);
    }
}

void LeftPane::copyScript(const QString &kind, const QStringList &tables)
{
    const QStringList views = viewNames();
    QStringList lines;
    for (const QString &t : tables)
        lines << scriptLine(m_ctx->dbType(), kind, t, views.contains(t), m_ctx->database());
    QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

void LeftPane::setPinned(const QStringList &tables, bool pinned)
{
    const QString connection = m_ctx->session()->config().id;
    QStringList list = AppSettings::pinnedTables(connection, m_ctx->database());
    for (const QString &t : tables) {
        list.removeAll(t);
        if (pinned)
            list << t;
    }
    AppSettings::setPinnedTables(connection, m_ctx->database(), list);
    reload();
}

void LeftPane::showOverview(const QString &table)
{
    QWidget *window = ui->objectTree->window();
    m_ctx->session()->exec(
        SqlDialect::tableOverview(m_ctx->dbType(), m_ctx->database(), table),
        this,
        [window, table](const QueryResult &r) {
            const Row info = r.rows.value(0);
            const auto field = [&info](int i) { return info.value(i).isNull() ? QStringLiteral("-") : info.value(i).toString(); };
            const auto size = [&info](int i) {
                return info.value(i).isNull() ? QStringLiteral("-") : QLocale().formattedDataSize(info.value(i).toLongLong());
            };
            auto *dialog = new QDialog(window);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(tr("項目の概要 — %1").arg(table));
            auto *layout = new QVBoxLayout(dialog);
            auto *text = new QLabel(r.ok() ? tr("エンジン: %1\n推定行数: %2\nデータサイズ: %3\nインデックスサイズ: %4\n照合順序: %5\n"
                                                "コメント: %6\n作成日時: %7\n更新日時: %8")
                                                 .arg(field(0), field(1), size(2), size(3), field(4), field(5), SqlText::localDateTime(info.value(6)),
                                                      SqlText::localDateTime(info.value(7)))
                                           : r.error,
                                    dialog);
            text->setObjectName(QStringLiteral("overviewInfo"));
            text->setTextInteractionFlags(Qt::TextSelectableByMouse);
            layout->addWidget(text);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
            layout->addWidget(buttons);
            dialog->open();
        },
        false);
}

void LeftPane::duplicateTables(const QStringList &tables)
{
    QSet<QString> taken;
    for (const QString &t : allTables())
        taken.insert(t.toLower());
    QStringList statements, created;
    for (const QString &t : tables) {
        QString name = t + QStringLiteral("_copy");
        for (int n = 2; taken.contains(name.toLower()); ++n)
            name = t + QStringLiteral("_copy%1").arg(n);
        taken.insert(name.toLower());
        created << name;
        statements << SqlDialect::duplicateTable(m_ctx->dbType(), t, name, m_ctx->database());
    }
    runChange(statements, created);
}

void LeftPane::renameTable(const QString &table)
{
    QWidget *window = ui->objectTree->window();
    bool ok = false;
    const QString name = QInputDialog::getText(window, tr("名前を変更"), tr("新しいテーブル名"), QLineEdit::Normal, table, &ok)
                             .trimmed();
    if (ok)
        renameTableTo(table, name);
}

void LeftPane::renameTableTo(const QString &table, const QString &name, QWidget *origin)
{
    if (name.isEmpty() || name == table)
        return;
    const QStringList taken = allTables();
    const auto same = [&](const QString &t) { return t != table && t.compare(name, Qt::CaseInsensitive) == 0; };
    if (std::any_of(taken.begin(), taken.end(), same)) {
        QMessageBox::warning(ui->objectTree->window(), tr("名前を変更できません"), tr("「%1」という名前のテーブルは既にあります。").arg(name));
        return;
    }
    runChange({SqlDialect::renameTable(m_ctx->dbType(), table, name, m_ctx->database())}, {name},
              [this, table, name, origin = QPointer<QWidget>(origin)] { emit m_ctx->tableRenamed(table, name, origin); });
}

void LeftPane::runDestructive(const QString &action, const QStringList &tables)
{
    QWidget *window = ui->objectTree->window();
    const bool drop = action == QLatin1String("drop");
    const QString title = drop ? tr("テーブルを削除") : tr("データを空にする");
    QString question;
    if (tables.size() == 1) {
        question = drop ? tr("テーブル「%1」を削除しますか？").arg(tables.first())
                        : tr("テーブル「%1」のデータをすべて削除（TRUNCATE）しますか？").arg(tables.first());
    } else {
        question = (drop ? tr("次の %1 個のテーブルを削除しますか？") : tr("次の %1 個のテーブルのデータをすべて削除（TRUNCATE）しますか？"))
                       .arg(tables.size())
                   + QStringLiteral("\n\n") + tableList(tables);
    }
    question += QStringLiteral("\n\n") + tr("この操作は元に戻せません。");
    QMessageBox box(QMessageBox::Warning, title, question, QMessageBox::Cancel, window);
    QPushButton *confirm = box.addButton(drop ? tr("削除") : tr("空にする"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != confirm)
        return;

    const QStringList views = viewNames();
    QStringList statements;
    for (const QString &t : tables)
        statements << scriptLine(m_ctx->dbType(), action, t, views.contains(t), m_ctx->database());
    runChange(statements, drop ? QStringList() : tables, [this, drop, tables] {
        for (const QString &t : tables) {
            if (drop)
                emit m_ctx->tableDropped(t);
            else
                emit m_ctx->tableDataChanged(t);
        }
    });
}

void LeftPane::runChange(const QStringList &statements, const QStringList &reselect, const std::function<void()> &onOk)
{
    QWidget *window = ui->objectTree->window();
    m_ctx->session()->execBatch(statements, false, this, [this, window, reselect, onOk](const QList<QueryResult> &results) {
        bool ok = true;
        for (const QueryResult &r : results) {
            if (!r.ok()) {
                QMessageBox::warning(window, tr("実行できませんでした"), r.sql + QStringLiteral("\n\n") + r.error);
                ok = false;
                break;
            }
        }
        m_reselect = reselect;
        emit m_ctx->tablesChanged();
        if (ok && onOk)
            onOk();
    });
}

void LeftPane::setupQueryLists()
{
    m_saved = new QStandardItemModel(this);
    m_savedProxy = new QSortFilterProxyModel(this);
    m_savedProxy->setSourceModel(m_saved);
    m_savedProxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_savedProxy->setFilterRole(FilterRole);
    ui->savedQueryList->setModel(m_savedProxy);
    ui->savedQueryList->setItemDelegate(new TwoLineDelegate(false, ui->savedQueryList));
    ui->savedQueryList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->savedQueryList->setContextMenuPolicy(Qt::CustomContextMenu);

    m_history = new QStandardItemModel(this);
    m_historyProxy = new QSortFilterProxyModel(this);
    m_historyProxy->setSourceModel(m_history);
    m_historyProxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_historyProxy->setFilterRole(FilterRole);
    ui->historyList->setModel(m_historyProxy);
    ui->historyList->setItemDelegate(new TwoLineDelegate(true, ui->historyList));
    ui->historyList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->historyList->setUniformItemSizes(true);

    auto openSql = [this](const QModelIndex &index) {
        if (index.isValid())
            emit m_ctx->openSqlRequested(index.data(SqlRole).toString());
    };
    connect(ui->savedQueryList, &QListView::doubleClicked, this, openSql);
    connect(ui->historyList, &QListView::doubleClicked, this, openSql);
    connect(ui->savedQueryList, &QListView::customContextMenuRequested, this, [this, openSql](const QPoint &pos) {
        const QModelIndex index = ui->savedQueryList->indexAt(pos);
        if (!index.isValid())
            return;
        ui->savedQueryList->setCurrentIndex(index);
        const QString name = index.data(NameRole).toString();
        QMenu menu(ui->savedQueryList);
        menu.addAction(tr("開く"), this, [openSql, index] { openSql(index); });
        connect(Theme::addDangerAction(&menu, tr("削除…")), &QAction::triggered, this, [this, name] {
            QWidget *window = ui->savedQueryList->window();
            if (QMessageBox::question(window, tr("クエリを削除"), tr("保存したクエリ「%1」を削除しますか？").arg(name),
                                      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                == QMessageBox::Yes)
                m_ctx->queries()->removeQuery(name);
        });
        menu.exec(ui->savedQueryList->viewport()->mapToGlobal(pos));
    });

    connect(m_ctx->queries(), &QueryStore::savedQueriesChanged, this, &LeftPane::reloadSavedQueries);
    connect(m_ctx->queries(), &QueryStore::historyChanged, this, &LeftPane::reloadHistory);
    reloadSavedQueries();
    reloadHistory();
}

void LeftPane::reloadSavedQueries()
{
    m_saved->clear();
    for (const SavedQuery &q : m_ctx->queries()->savedQueries()) {
        auto *item = new QStandardItem(q.name);
        item->setData(firstLine(q.sql), SubTextRole);
        item->setData(q.name + QLatin1Char('\n') + q.sql, FilterRole);
        item->setData(q.sql, SqlRole);
        item->setData(q.name, NameRole);
        item->setToolTip(q.sql.left(2000));
        m_saved->appendRow(item);
    }
}

void LeftPane::reloadHistory()
{
    m_history->clear();
    for (const HistoryEntry &h : m_ctx->queries()->history()) {
        const QString at = h.executedAt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        auto *item = new QStandardItem(at);
        item->setData(firstLine(h.sql), SubTextRole);
        item->setData(at + QLatin1Char('\n') + h.sql, FilterRole);
        item->setData(h.sql, SqlRole);
        item->setToolTip(h.sql.left(2000));
        m_history->appendRow(item);
    }
}
