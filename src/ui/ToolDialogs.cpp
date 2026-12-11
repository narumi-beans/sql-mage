#include "ui/ToolDialogs.h"

#include "core/Filter.h"
#include "core/SqlDialect.h"
#include "db/DbSession.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {

enum { KindRole = Qt::UserRole, SqlRole };

QTableWidget *makeTable(const QStringList &headers, QWidget *parent)
{
    auto *table = new QTableWidget(0, int(headers.size()), parent);
    table->setHorizontalHeaderLabels(headers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    return table;
}

QTableWidgetItem *cell(const QString &text, bool number = false)
{
    auto *item = new QTableWidgetItem(text);
    if (number)
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return item;
}

}  // namespace

ProcessListDialog::ProcessListDialog(DbSession *session, QWidget *parent) : QDialog(parent), m_session(session)
{
    setWindowTitle(tr("プロセス一覧"));
    setObjectName(QStringLiteral("processListDialog"));
    auto *layout = new QVBoxLayout(this);
    m_table = makeTable({tr("ID"), tr("ユーザー"), tr("ホスト"), tr("DB"), tr("コマンド"), tr("時間"), tr("状態"), tr("SQL")}, this);
    m_table->setObjectName(QStringLiteral("processTable"));
    layout->addWidget(m_table);

    auto *row = new QHBoxLayout;
    auto *refreshButton = new QPushButton(tr("更新"), this);
    refreshButton->setObjectName(QStringLiteral("processRefreshButton"));
    m_auto = new QCheckBox(tr("2 秒ごとに自動更新"), this);
    m_auto->setObjectName(QStringLiteral("processAutoCheck"));
    m_kill = new QPushButton(tr("終了"), this);
    m_kill->setObjectName(QStringLiteral("processKillButton"));
    m_status = new QLabel(this);
    row->addWidget(refreshButton);
    row->addWidget(m_auto);
    row->addWidget(m_kill);
    row->addWidget(m_status, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    row->addWidget(buttons);
    layout->addLayout(row);

    m_timer = new QTimer(this);
    m_timer->setInterval(2000);
    connect(m_timer, &QTimer::timeout, this, &ProcessListDialog::refresh);
    connect(m_auto, &QCheckBox::toggled, this, [this](bool on) { on ? m_timer->start() : m_timer->stop(); });
    connect(refreshButton, &QPushButton::clicked, this, &ProcessListDialog::refresh);
    connect(m_kill, &QPushButton::clicked, this, &ProcessListDialog::killSelected);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ProcessListDialog::updateButtons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    resize(900, 420);
    updateButtons();
    refresh();
}

quint64 ProcessListDialog::selectedId() const
{
    const QList<QTableWidgetItem *> items = m_table->selectedItems();
    return items.isEmpty() ? 0 : m_table->item(items.first()->row(), 0)->text().toULongLong();
}

// Killing the connection this list runs on would only make the session reconnect.
void ProcessListDialog::updateButtons()
{
    const quint64 id = selectedId();
    m_kill->setEnabled(id != 0 && id != m_session->connectionId());
}

void ProcessListDialog::refresh()
{
    if (m_loading)
        return;
    m_loading = true;
    m_session->exec(
        SqlDialect::processList(m_session->config().dbType), this,
        [this](const QueryResult &r) {
            m_loading = false;
            if (!r.ok()) {
                m_status->setText(r.error);
                return;
            }
            const quint64 keep = selectedId();
            m_table->setRowCount(0);
            for (const Row &values : r.rows) {
                const int at = m_table->rowCount();
                m_table->insertRow(at);
                for (int c = 0; c < m_table->columnCount(); ++c)
                    m_table->setItem(at, c, cell(values.value(c).toString(), c == 0 || c == 5));
                if (values.value(0).toULongLong() == m_session->connectionId()) {
                    QFont bold = font();
                    bold.setBold(true);
                    for (int c = 0; c < m_table->columnCount(); ++c)
                        m_table->item(at, c)->setFont(bold);
                }
                if (keep != 0 && values.value(0).toULongLong() == keep)
                    m_table->selectRow(at);
            }
            m_table->resizeColumnsToContents();
            // Sizing to contents leaves the last section at its content width; stretch it to the frame again.
            m_table->horizontalHeader()->setStretchLastSection(false);
            m_table->horizontalHeader()->setStretchLastSection(true);
            m_status->setText(tr("%1 件").arg(r.rows.size()));
            updateButtons();
        },
        false);
}

void ProcessListDialog::killSelected()
{
    const quint64 id = selectedId();
    if (id == 0 || id == m_session->connectionId())
        return;
    if (QMessageBox::question(this, tr("プロセスを終了"), tr("プロセス %1 を終了しますか？").arg(id),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    m_session->exec(SqlDialect::killProcess(m_session->config().dbType, id), this, [this](const QueryResult &r) {
        if (!r.ok())
            QMessageBox::warning(this, tr("プロセスを終了できません"), r.error);
        refresh();
    });
}

DatabaseSearchDialog::DatabaseSearchDialog(DbSession *session, QWidget *parent) : QDialog(parent), m_session(session)
{
    setWindowTitle(tr("データベース内を検索"));
    setObjectName(QStringLiteral("databaseSearchDialog"));
    auto *layout = new QVBoxLayout(this);
    auto *row = new QHBoxLayout;
    m_edit = new QLineEdit(this);
    m_edit->setObjectName(QStringLiteral("searchEdit"));
    m_edit->setPlaceholderText(tr("探す文字列"));
    m_mode = new QComboBox(this);
    m_mode->setObjectName(QStringLiteral("searchModeCombo"));
    m_mode->addItem(tr("部分一致"), false);
    m_mode->addItem(tr("完全一致"), true);
    m_search = new QPushButton(tr("検索"), this);
    m_search->setObjectName(QStringLiteral("searchButton"));
    m_search->setDefault(true);
    m_stop = new QPushButton(tr("停止"), this);
    m_stop->setObjectName(QStringLiteral("searchStopButton"));
    m_stop->setEnabled(false);
    row->addWidget(m_edit, 1);
    row->addWidget(m_mode);
    row->addWidget(m_search);
    row->addWidget(m_stop);
    layout->addLayout(row);
    m_results = makeTable({tr("テーブル"), tr("カラム"), tr("件数")}, this);
    m_results->setObjectName(QStringLiteral("searchResults"));
    layout->addWidget(m_results);
    m_status = new QLabel(tr("ダブルクリックで、そのカラムで絞り込んだテーブルを開きます。"), this);
    m_status->setObjectName(QStringLiteral("searchStatus"));
    layout->addWidget(m_status);

    connect(m_search, &QPushButton::clicked, this, &DatabaseSearchDialog::start);
    connect(m_edit, &QLineEdit::returnPressed, this, &DatabaseSearchDialog::start);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        ++m_run;
        setRunning(false);
        m_status->setText(tr("停止しました（%1 / %2 カラム）").arg(m_next).arg(m_columns.size()));
    });
    connect(m_results, &QTableWidget::cellDoubleClicked, this, [this](int row) {
        emit resultActivated(m_results->item(row, 0)->text(), m_results->item(row, 1)->text(), m_text, m_exact);
    });
    resize(640, 420);
}

void DatabaseSearchDialog::setRunning(bool running)
{
    m_search->setEnabled(!running);
    m_stop->setEnabled(running);
}

void DatabaseSearchDialog::start()
{
    if (m_edit->text().isEmpty() || !m_search->isEnabled() || m_session->database().isEmpty())
        return;
    const quint64 run = ++m_run;
    m_database = m_session->database();
    m_text = m_edit->text();
    m_exact = m_mode->currentData().toBool();
    m_results->setRowCount(0);
    m_columns.clear();
    m_next = 0;
    m_hitColumns = 0;
    setRunning(true);
    m_status->setText(tr("カラムを調べています…"));
    m_session->exec(
        SqlDialect::textColumns(m_session->config().dbType, m_database),
        this,
        [this, run](const QueryResult &r) {
            if (run != m_run)
                return;
            for (const Row &row : r.rows)
                m_columns.append({row.value(0).toString(), row.value(1).toString()});
            step(run);
        },
        false);
}

void DatabaseSearchDialog::step(quint64 run)
{
    if (run != m_run)
        return;
    if (m_next >= m_columns.size()) {
        setRunning(false);
        m_status->setText(tr("完了: %1 カラムを調べ、%2 カラムに見つかりました。").arg(m_columns.size()).arg(m_hitColumns));
        return;
    }
    m_status->setText(tr("検索中… %1 / %2 カラム").arg(m_next).arg(m_columns.size()));
    const QString table = m_columns.at(m_next).first;
    const QString column = m_columns.at(m_next).second;
    const DbType type = m_session->config().dbType;
    // Contains ignores case on every type, as the filter bar's does.
    const QString test = FilterSql::predicate(
        {true, FilterTarget::Column, column, m_exact ? FilterOp::Eq : FilterOp::Contains, m_text}, {}, type);
    m_session->exec(
        SqlDialect::hitCount(type, SqlDialect::qualified(type, m_database, table), test, kHitCap),
        this,
        [this, run, table, column](const QueryResult &r) {
            if (run != m_run)
                return;
            const qint64 hits = r.rows.value(0).value(0).toLongLong();
            if (r.ok() && hits > 0) {
                const int at = m_results->rowCount();
                m_results->insertRow(at);
                m_results->setItem(at, 0, cell(table));
                m_results->setItem(at, 1, cell(column));
                m_results->setItem(at, 2, cell(hits >= kHitCap ? QStringLiteral("%1+").arg(kHitCap) : QString::number(hits), true));
                ++m_hitColumns;
            }
            ++m_next;
            step(run);
        },
        false);
}

QuickOpenDialog::QuickOpenDialog(const QStringList &tables, const QList<SavedQuery> &queries, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("クイックオープン"));
    setObjectName(QStringLiteral("quickOpenDialog"));
    auto *layout = new QVBoxLayout(this);
    m_edit = new QLineEdit(this);
    m_edit->setObjectName(QStringLiteral("quickOpenEdit"));
    m_edit->setPlaceholderText(tr("テーブルや保存したクエリを探す"));
    m_edit->installEventFilter(this);
    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("quickOpenList"));
    layout->addWidget(m_edit);
    layout->addWidget(m_list);

    for (const QString &table : tables) {
        auto *item = new QListWidgetItem(Theme::icon(QStringLiteral("table")), table, m_list);
        item->setData(KindRole, 0);
        item->setData(SqlRole, table);
    }
    for (const SavedQuery &query : queries) {
        auto *item = new QListWidgetItem(tr("%1（クエリ）").arg(query.name), m_list);
        item->setData(KindRole, 1);
        item->setData(SqlRole, query.sql);
        item->setData(Qt::UserRole + 2, query.name);
    }
    connect(m_edit, &QLineEdit::textChanged, this, &QuickOpenDialog::applyFilter);
    connect(m_edit, &QLineEdit::returnPressed, this, &QuickOpenDialog::choose);
    connect(m_list, &QListWidget::itemActivated, this, &QuickOpenDialog::choose);
    resize(420, 360);
    applyFilter({});
}

void QuickOpenDialog::applyFilter(const QString &text)
{
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        const QString name = item->data(KindRole).toInt() == 0 ? item->data(SqlRole).toString()
                                                              : item->data(Qt::UserRole + 2).toString();
        item->setHidden(!name.contains(text, Qt::CaseInsensitive));
    }
    for (int i = 0; i < m_list->count(); ++i) {
        if (!m_list->item(i)->isHidden()) {
            m_list->setCurrentRow(i);
            return;
        }
    }
    m_list->setCurrentRow(-1);
}

bool QuickOpenDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down) {
            const int step = key == Qt::Key_Up ? -1 : 1;
            for (int i = m_list->currentRow() + step; i >= 0 && i < m_list->count(); i += step) {
                if (!m_list->item(i)->isHidden()) {
                    m_list->setCurrentRow(i);
                    break;
                }
            }
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void QuickOpenDialog::choose()
{
    const QListWidgetItem *item = m_list->currentItem();
    if (!item || item->isHidden())
        return;
    const QString payload = item->data(SqlRole).toString();
    const bool table = item->data(KindRole).toInt() == 0;
    close();
    if (table)
        emit tableChosen(payload);
    else
        emit queryChosen(payload);
}
