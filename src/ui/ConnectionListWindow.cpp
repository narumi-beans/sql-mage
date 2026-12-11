#include "core/ConnectionStore.h"
#include "ui/AppMenu.h"
#include "ui/ConnectionDialogs.h"
#include "ui/ConnectionItemDelegate.h"
#include "ui/Theme.h"
#include "ui/MageWalker.h"
#include "ui_ConnectionListWindow.h"

#include <QKeyEvent>

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QMimeData>
#include <QShortcut>
#include <QTimer>
#include <algorithm>
#include <functional>
#include <optional>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>

namespace {

class ConnectionFilterProxy : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        const QString needle = filterRegularExpression().pattern();
        if (needle.isEmpty())
            return true;
        const QModelIndex idx = sourceModel()->index(row, 0, parent);
        const auto contains = [&](const QString &s) { return s.contains(needle, Qt::CaseInsensitive); };
        if (contains(idx.data(Qt::DisplayRole).toString()) || contains(idx.data(ConnectionRoles::GroupName).toString()))
            return true;
        const QVariant label = idx.data(ConnectionRoles::Label);
        return label.isValid() && contains(QString::fromUtf8(envLabelInfo(static_cast<EnvLabel>(label.toInt())).display));
    }
};

const QString kItemMime = QStringLiteral("application/x-mage-connection-item");

// Turns drops into ConnectionStore moves. The store is the source of truth: a drop never edits
// the model directly, it requests a move and the list is rebuilt from the store afterwards.
class ConnectionTreeModel : public QStandardItemModel {
public:
    std::function<void(const QString &id, const QString &group, const QString &beforeId)> moveConnection;
    std::function<void(const QString &group, const QString &beforeGroup)> moveGroup;

    using QStandardItemModel::QStandardItemModel;

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        if (!index.isValid())
            return Qt::ItemIsDropEnabled;
        Qt::ItemFlags f = (QStandardItemModel::flags(index) & ~Qt::ItemIsDropEnabled) | Qt::ItemIsDragEnabled;
        if (index.data(ConnectionRoles::IsGroup).toBool())
            f |= Qt::ItemIsDropEnabled;
        return f;
    }

    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    QStringList mimeTypes() const override { return {kItemMime}; }

    QMimeData *mimeData(const QModelIndexList &indexes) const override
    {
        if (indexes.isEmpty())
            return nullptr;
        const QModelIndex i = indexes.first();
        const bool group = i.data(ConnectionRoles::IsGroup).toBool();
        auto *data = new QMimeData;
        data->setData(kItemMime, (group ? "group:" + i.data(ConnectionRoles::GroupKey).toString()
                                        : "connection:" + i.data(ConnectionRoles::Id).toString())
                                     .toUtf8());
        return data;
    }

    bool canDropMimeData(const QMimeData *data, Qt::DropAction, int row, int, const QModelIndex &parent) const override
    {
        return resolve(data, row, parent).has_value();
    }

    bool dropMimeData(const QMimeData *data, Qt::DropAction, int row, int, const QModelIndex &parent) override
    {
        const auto move = resolve(data, row, parent);
        if (!move)
            return false;
        // Deferred: the store rebuilds this model, which must not happen inside the view's drop handling.
        QTimer::singleShot(0, this, [this, move = *move] {
            if (move.group)
                moveGroup(move.key, move.before);
            else
                moveConnection(move.key, move.target, move.before);
        });
        return false;
    }

private:
    struct Move {
        bool group;
        QString key;     // connection id or group name
        QString target;  // destination group (connections)
        QString before;  // id / group name to insert before; empty = end
    };

    std::optional<Move> resolve(const QMimeData *data, int row, const QModelIndex &parent) const
    {
        if (!data || !data->hasFormat(kItemMime))
            return std::nullopt;
        const QString payload = QString::fromUtf8(data->data(kItemMime));
        const bool group = payload.startsWith(QLatin1String("group:"));
        const QString key = payload.section(':', 1);
        const bool onGroup = parent.isValid() && parent.data(ConnectionRoles::IsGroup).toBool();

        // The item the drop lands before (row >= 0), or none when dropping onto an item or at the end.
        const QModelIndex next = row >= 0 ? index(row, 0, parent) : QModelIndex();
        const bool nextIsGroup = next.data(ConnectionRoles::IsGroup).toBool();

        if (!group) {
            if (onGroup)
                return Move{false, key, parent.data(ConnectionRoles::GroupKey).toString(),
                            next.isValid() ? next.data(ConnectionRoles::Id).toString() : QString()};
            if (parent.isValid())
                return std::nullopt;
            // Top level: the connection leaves its group. Dropped between groups, it goes first
            // among the ungrouped connections, which are listed after the groups.
            const QModelIndex firstLoose = [&] {
                for (int r = 0; r < rowCount(); ++r)
                    if (!index(r, 0).data(ConnectionRoles::IsGroup).toBool())
                        return index(r, 0);
                return QModelIndex();
            }();
            const QModelIndex before = nextIsGroup ? firstLoose : next;
            return Move{false, key, QString(), before.isValid() ? before.data(ConnectionRoles::Id).toString() : QString()};
        }
        if (onGroup && row < 0)
            return Move{true, key, {}, parent.data(ConnectionRoles::GroupKey).toString()};
        if (parent.isValid())
            return std::nullopt;
        return Move{true, key, {}, nextIsGroup ? next.data(ConnectionRoles::GroupKey).toString() : QString()};
    }
};

}

ConnectionListWindow::ConnectionListWindow(ConnectionStore *store, QWidget *parent)
    : QWidget(parent), ui(new Ui::ConnectionListWindow), m_store(store)
{
    ui->setupUi(this);
    ui->rootLayout->addWidget(new MageWalker(this));
    setWindowTitle(QStringLiteral("MAGE"));
    resize(420, 600);

    auto *model = new ConnectionTreeModel(this);
    model->moveConnection = [this](const QString &id, const QString &group, const QString &beforeId) {
        QString error;
        if (m_store->moveConnection(id, group, beforeId, &error))
            selectConnection(id);
        else if (!error.isEmpty())
            QMessageBox::warning(this, tr("接続の移動"), error);
    };
    model->moveGroup = [this](const QString &group, const QString &beforeGroup) {
        QString error;
        if (!m_store->moveGroup(group, beforeGroup, &error) && !error.isEmpty())
            QMessageBox::warning(this, tr("グループの移動"), error);
    };
    m_model = model;
    m_proxy = new ConnectionFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setRecursiveFilteringEnabled(true);
    ui->connectionTree->setModel(m_proxy);
    ui->connectionTree->setItemDelegate(new ConnectionItemDelegate(ui->connectionTree));
    ui->connectionTree->setHeaderHidden(true);
    ui->connectionTree->setIndentation(16);
    ui->connectionTree->setExpandsOnDoubleClick(false);
    ui->connectionTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->connectionTree->setContextMenuPolicy(Qt::CustomContextMenu);
    ui->connectionTree->setMouseTracking(true);
    ui->connectionTree->setDragDropMode(QAbstractItemView::DragDrop);
    ui->connectionTree->setDefaultDropAction(Qt::MoveAction);
    ui->connectionTree->setDragEnabled(true);
    ui->connectionTree->setAcceptDrops(true);
    ui->connectionTree->setDropIndicatorShown(true);

    auto *empty = new QLabel(tr("一致する接続はありません"), ui->connectionTree->viewport());
    empty->setProperty("role", "empty");
    empty->setAlignment(Qt::AlignCenter);
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    empty->hide();
    ui->connectionTree->viewport()->installEventFilter(this);
    ui->connectionTree->installEventFilter(this);

    ui->filterEdit->setClearButtonEnabled(true);
    ui->filterEdit->addAction(Theme::icon("search"), QLineEdit::LeadingPosition);

    Theme::setIconButton(ui->addButton, QStringLiteral("plus"), tr("新しい接続を追加"));

    const auto updateTheme = [this] {
        const bool dark = Theme::instance().mode() == Theme::Mode::Dark;
        Theme::setIconButton(ui->themeButton, dark ? QStringLiteral("sun") : QStringLiteral("moon"),
                             dark ? tr("ライトモードに切り替え") : tr("ダークモードに切り替え"));
    };
    updateTheme();
    connect(&Theme::instance(), &Theme::changed, this, updateTheme);
    connect(ui->themeButton, &QToolButton::clicked, this, [] { Theme::instance().toggle(); });

    const auto refreshEmpty = [this, empty] {
        empty->setGeometry(ui->connectionTree->viewport()->rect());
        empty->setVisible(m_proxy->rowCount() == 0 && !ui->filterEdit->text().isEmpty());
    };
    connect(ui->filterEdit, &QLineEdit::textChanged, this, [this, refreshEmpty](const QString &text) {
        m_proxy->setFilterFixedString(text);
        // Drop positions in a filtered list do not map to the full order, so reordering waits.
        ui->connectionTree->setDragEnabled(text.isEmpty());
        if (!text.isEmpty())
            ui->connectionTree->expandAll();
        refreshEmpty();
    });
    connect(m_proxy, &QAbstractItemModel::rowsInserted, this, refreshEmpty);
    connect(m_proxy, &QAbstractItemModel::rowsRemoved, this, refreshEmpty);
    connect(m_proxy, &QAbstractItemModel::modelReset, this, refreshEmpty);

    connect(m_store, &ConnectionStore::changed, this, &ConnectionListWindow::rebuild);
    rebuild();

    connect(ui->connectionTree, &QTreeView::clicked, this, [this](const QModelIndex &index) {
        if (index.data(ConnectionRoles::IsGroup).toBool())
            ui->connectionTree->setExpanded(index, !ui->connectionTree->isExpanded(index));
    });
    // Not QAbstractItemView::activated: on macOS Return does not emit it, and some
    // platform styles emit it on a single click. Double-click and Return/Enter are wired explicitly.
    connect(ui->connectionTree, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
        if (!index.data(ConnectionRoles::IsGroup).toBool())
            connectById(index.data(ConnectionRoles::Id).toString());
    });
    connect(ui->connectionTree, &QWidget::customContextMenuRequested, this, &ConnectionListWindow::showContextMenu);
    connect(ui->addButton, &QToolButton::clicked, this, &ConnectionListWindow::addConnection);

    auto *settings = new QToolButton(ui->topBar);
    settings->setObjectName(QStringLiteral("settingsButton"));
    settings->setMinimumSize(ui->themeButton->minimumSize());
    Theme::setIconButton(settings, QStringLiteral("settings"), tr("設定"));
    ui->topBarLayout->addWidget(settings);
    connect(settings, &QToolButton::clicked, this, &ConnectionListWindow::settingsRequested);

    // Esc clears the search first, then closes the list. Elsewhere than macOS the
    // application ends with its last window, so there the list closes only beside a workspace.
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr, Qt::WindowShortcut);
    connect(escape, &QShortcut::activated, this, [this] {
        if (!ui->filterEdit->text().isEmpty()) {
            ui->filterEdit->clear();
            return;
        }
#ifndef Q_OS_MACOS
        const auto windows = QApplication::topLevelWidgets();
        if (std::none_of(windows.cbegin(), windows.cend(),
                         [this](const QWidget *w) { return w != this && w->isVisible(); }))
            return;
#endif
        close();
    });

    AppMenu::instance().attach(this);
}

ConnectionListWindow::~ConnectionListWindow()
{
    AppMenu::instance().detach(this);
    delete ui;
}

bool ConnectionListWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->connectionTree && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        const QModelIndex index = ui->connectionTree->currentIndex();
        if (key == Qt::Key_F2 && index.isValid()) {
            if (index.data(ConnectionRoles::IsGroup).toBool())
                renameGroup(index.data(ConnectionRoles::GroupKey).toString());
            else
                renameConnection(index.data(ConnectionRoles::Id).toString());
            return true;
        }
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && index.isValid()) {
            if (index.data(ConnectionRoles::IsGroup).toBool())
                ui->connectionTree->setExpanded(index, !ui->connectionTree->isExpanded(index));
            else
                connectById(index.data(ConnectionRoles::Id).toString());
            return true;
        }
    }
    if (watched == ui->connectionTree->viewport() && event->type() == QEvent::Resize) {
        if (auto *label = ui->connectionTree->viewport()->findChild<QLabel *>())
            label->setGeometry(ui->connectionTree->viewport()->rect());
    }
    return QWidget::eventFilter(watched, event);
}

void ConnectionListWindow::rebuild()
{
    m_model->clear();
    const QIcon folderIcon = Theme::icon("folder", &ThemeTokens::folder);
    const QIcon dbIcon = Theme::icon("database");

    const auto makeConnection = [&](const ConnectionConfig &c) {
        auto *item = new QStandardItem(dbIcon, c.name);
        item->setData(c.id, ConnectionRoles::Id);
        item->setData(static_cast<int>(c.label), ConnectionRoles::Label);
        item->setData(c.group, ConnectionRoles::GroupName);
        return item;
    };
    // Groups first, then connections without a group directly at the top level.
    for (const auto &g : m_store->groups()) {
        if (g.isEmpty())
            continue;
        auto *groupItem = new QStandardItem(folderIcon, g);
        groupItem->setData(true, ConnectionRoles::IsGroup);
        groupItem->setData(g, ConnectionRoles::GroupName);
        groupItem->setData(g, ConnectionRoles::GroupKey);
        for (const auto &c : m_store->connections())
            if (c.group == g)
                groupItem->appendRow(makeConnection(c));
        groupItem->setData(groupItem->rowCount(), ConnectionRoles::Count);
        m_model->appendRow(groupItem);
    }
    for (const auto &c : m_store->connections())
        if (c.group.isEmpty())
            m_model->appendRow(makeConnection(c));

    ui->connectionTree->expandAll();
}

void ConnectionListWindow::connectById(const QString &id)
{
    if (auto config = m_store->find(id))
        emit connectRequested(*config);
}

void ConnectionListWindow::addConnection()
{
    NewConnectionDialog chooser(m_store, this);
    const bool accepted = chooser.exec() == QDialog::Accepted;
    if (!chooser.createdGroup().isEmpty()) {
        selectGroup(chooser.createdGroup());
        return;
    }
    if (!accepted)
        return;

    ConnectionConfig fresh;
    fresh.dbType = chooser.selectedType();
    fresh.port = ConnectionConfig::defaultPort(fresh.dbType);
    const QModelIndex current = ui->connectionTree->currentIndex();
    const QModelIndex group = current.data(ConnectionRoles::IsGroup).toBool() ? current : current.parent();
    fresh.group = group.data(ConnectionRoles::GroupKey).toString();
    openEditor(fresh);
}

void ConnectionListWindow::openEditor(const ConnectionConfig &config)
{
    if (config.dbType == DbType::Sqlite) {
        SqliteConnectionDialog dialog(m_store, config, this);
        dialog.exec();
        if (dialog.outcome() == SqliteConnectionDialog::Outcome::SavedAndConnect)
            emit connectRequested(dialog.savedConfig());
        return;
    }
    MySqlConnectionDialog dialog(m_store, config, this);
    dialog.exec();
    if (dialog.outcome() == MySqlConnectionDialog::Outcome::SavedAndConnect)
        emit connectRequested(dialog.savedConfig());
}

void ConnectionListWindow::showContextMenu(const QPoint &pos)
{
    const QModelIndex index = ui->connectionTree->indexAt(pos);
    if (!index.isValid())
        return;
    if (index.data(ConnectionRoles::IsGroup).toBool()) {
        QMenu menu(this);
        const QString key = index.data(ConnectionRoles::GroupKey).toString();
        menu.addAction(tr("名前を変更…"), this, [this, key] { renameGroup(key); })->setShortcut(Qt::Key_F2);
        menu.exec(ui->connectionTree->viewport()->mapToGlobal(pos));
        return;
    }
    const auto config = m_store->find(index.data(ConnectionRoles::Id).toString());
    if (!config)
        return;

    QMenu menu(this);
    menu.addAction(tr("接続"), this, [this, config] { emit connectRequested(*config); });
    menu.addAction(tr("編集…"), this, [this, id = config->id] {
        QString error;
        if (const auto full = m_store->withSecrets(id, &error))
            openEditor(*full);
        else
            QMessageBox::warning(this, tr("接続の編集"), error);
    });
    menu.addAction(tr("名前を変更…"), this, [this, id = config->id] { renameConnection(id); })->setShortcut(Qt::Key_F2);
    menu.addAction(tr("複製"), this, [this, id = config->id] {
        QString error;
        if (const auto copy = m_store->duplicate(id, &error))
            selectConnection(copy->id);
        else
            QMessageBox::warning(this, tr("接続の複製"), error);
    });
    menu.addSeparator();
    QAction *remove = Theme::addDangerAction(&menu, tr("削除…"));
    connect(remove, &QAction::triggered, this, [this, config] {
        const auto answer = QMessageBox::question(this, tr("接続の削除"), tr("「%1」を削除しますか？").arg(config->name),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
        QString error;
        if (!m_store->remove(config->id, &error))
            QMessageBox::warning(this, tr("接続の削除"), error);
    });
    menu.exec(ui->connectionTree->viewport()->mapToGlobal(pos));
}

void ConnectionListWindow::renameGroup(const QString &key)
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("グループ名の変更"), tr("グループ名"), QLineEdit::Normal,
                                               key, &ok);
    if (!ok)
        return;
    QString error;
    if (!m_store->renameGroup(key, name, &error))
        QMessageBox::warning(this, tr("グループ名の変更"), error);
}

void ConnectionListWindow::selectConnection(const QString &id)
{
    const QModelIndexList hits = m_proxy->match(m_proxy->index(0, 0), ConnectionRoles::Id, id, 1,
                                                Qt::MatchExactly | Qt::MatchRecursive);
    if (!hits.isEmpty())
        ui->connectionTree->setCurrentIndex(hits.first());
}

void ConnectionListWindow::renameConnection(const QString &id)
{
    const auto config = m_store->find(id);
    if (!config)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("接続名の変更"), tr("接続名"), QLineEdit::Normal,
                                               config->name, &ok).trimmed();
    if (!ok || name == config->name)
        return;
    if (name.isEmpty()) {
        QMessageBox::warning(this, tr("接続名の変更"), tr("接続名を入力してください。"));
        return;
    }
    QString error;
    if (m_store->rename(id, name, &error))
        selectConnection(id);
    else
        QMessageBox::warning(this, tr("接続名の変更"), error);
}

void ConnectionListWindow::selectGroup(const QString &key)
{
    for (int r = 0; r < m_proxy->rowCount(); ++r) {
        const QModelIndex group = m_proxy->index(r, 0);
        if (group.data(ConnectionRoles::GroupKey).toString() == key) {
            ui->connectionTree->setCurrentIndex(group);
            ui->connectionTree->scrollTo(group);
            return;
        }
    }
}
