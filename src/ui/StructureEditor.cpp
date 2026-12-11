#include "ui/StructureEditor.h"

#include "core/RowFormat.h"
#include "core/SqlDialect.h"
#include "core/SqlText.h"
#include "core/StructureEditModel.h"
#include "core/TableEditModel.h"
#include "ui/IndexDialog.h"
#include "ui/Theme.h"
#include "ui/WorkspaceContext.h"

#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <algorithm>

StructureEditor::StructureEditor(WorkspaceContext *ctx, const QString &database, const QString &table, QTableView *view,
                                 QObject *parent)
    : QObject(parent), m_ctx(ctx), m_database(database), m_table(table), m_view(view)
{
    m_model = new StructureEditModel(this);
    m_columns = new QSortFilterProxyModel(this);
    m_columns->setSourceModel(m_model->columnsModel());
    m_columns->setFilterKeyColumn(StructureEditModel::Name);
    m_columns->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_indexes = new QSortFilterProxyModel(this);
    m_indexes->setSourceModel(m_model->indexesModel());
    m_indexes->setFilterKeyColumn(-1);
    m_indexes->setFilterCaseSensitivity(Qt::CaseInsensitive);

    connect(m_model, &StructureEditModel::changesChanged, this, &StructureEditor::pendingChangesChanged);
    connect(m_model, &StructureEditModel::changed, this, &StructureEditor::changed);
}

QAbstractItemModel *StructureEditor::columnsGrid() const
{
    return m_columns;
}

QAbstractItemModel *StructureEditor::indexesGrid() const
{
    return m_indexes;
}

void StructureEditor::setColumnFilter(const QString &text)
{
    m_columns->setFilterFixedString(text);
    emit changed();
}

void StructureEditor::setIndexFilter(const QString &text)
{
    m_indexes->setFilterFixedString(text);
    emit changed();
}

int StructureEditor::columnCount() const
{
    return m_model->columnsModel()->rowCount();
}

int StructureEditor::indexCount() const
{
    return m_model->indexesModel()->rowCount();
}

bool StructureEditor::showsColumns() const
{
    return m_view->model() == m_columns;
}

void StructureEditor::load()
{
    const quint64 id = ++m_request;
    if (!SqlDialect::supports(m_ctx->dbType(), SqlDialect::Feature::StructureEditing)) {
        loadReadOnlyColumns(id);
        return;
    }
    loadCharsetLists();
    const QString sql = QStringLiteral("SHOW CREATE TABLE %1;").arg(SqlText::qualified(m_database, m_table));
    m_ctx->session()->exec(
        sql, this,
        [this, id](const QueryResult &r) {
            if (id != m_request)
                return;
            TableStructure structure;
            if (!r.ok() || r.rows.isEmpty()
                || !TableStructureSql::parseCreateTable(r.rows.first().value(1).toString(), &structure)) {
                loadReadOnlyColumns(id);
                return;
            }
            m_ctx->session()->exec(
                TableStructureSql::columnCharsetsQuery(m_database, m_table), this,
                [this, id, structure](const QueryResult &charsets) mutable {
                    // An edit made while the answer was on its way wins over the reload.
                    if (id != m_request || m_model->hasChanges())
                        return;
                    TableStructureSql::applyColumnCharsets(&structure, charsets.rows);
                    m_model->setStructure({m_database, m_table, m_ctx->dbType()}, structure);
                    if (m_view->model() == m_columns || m_view->model() == m_indexes)
                        m_view->resizeColumnsToContents();
                },
                false);
        },
        false);
}

// Views have no CREATE TABLE to parse, and only MySQL tables are edited through ALTER TABLE:
// their columns, and the indexes of the other types, are shown without editing.
void StructureEditor::loadReadOnlyColumns(quint64 request)
{
    const DbType type = m_ctx->dbType();
    QStringList statements{SqlDialect::columnDetails(type, m_database, m_table)};
    if (type != DbType::MySql)
        statements << SqlDialect::indexes(type, m_database, m_table);
    m_ctx->session()->execBatch(statements, false, this, [this, request, type](const QList<QueryResult> &results) {
        if (request != m_request || m_model->hasChanges())
            return;
        const QueryResult r = results.value(0);
        TableStructure structure;
        for (const Row &row : r.rows) {
            ColumnDef c;
            c.name = row.value(0).toString();
            c.type = row.value(1).toString();
            c.charset = row.value(2).toString();
            c.collation = row.value(3).toString();
            c.nullable = row.value(4).toString() == QLatin1String("YES");
            // MySQL reports the value of a literal default; the others report an SQL expression.
            if (!row.value(5).isNull())
                c.defaultValue = {type == DbType::MySql ? ColumnDefault::Kind::Literal : ColumnDefault::Kind::Expression,
                                  row.value(5).toString()};
            c.comment = row.value(6).toString();
            structure.columns << (type == DbType::MySql ? TableStructureSql::normalized(c) : c);
        }
        if (results.size() > 1) {
            const auto flag = [](const QVariant &v) {
                const QString s = v.toString().toLower();
                return s == QLatin1String("1") || s == QLatin1String("t") || s == QLatin1String("true");
            };
            for (const Row &row : results.at(1).rows) {
                const QString name = row.value(0).toString();
                if (structure.indexes.isEmpty() || structure.indexes.last().name != name) {
                    IndexDef index;
                    index.name = name;
                    index.kind = flag(row.value(2))   ? IndexDef::Kind::Primary
                                 : flag(row.value(1)) ? IndexDef::Kind::Unique
                                                      : IndexDef::Kind::Index;
                    structure.indexes << index;
                }
                IndexColumn column;
                if (row.value(3).isNull())
                    column.expression = tr("（式）");
                else
                    column.name = row.value(3).toString();
                column.descending = flag(row.value(5));  // the other types report it too, except MySQL
                structure.indexes.last().columns << column;
            }
        }
        m_model->setStructure({m_database, m_table, type}, structure, false);
        if (m_view->model() == m_columns || m_view->model() == m_indexes)
            m_view->resizeColumnsToContents();
    });
}

void StructureEditor::loadCharsetLists()
{
    if (m_charsetsRequested)
        return;
    m_charsetsRequested = true;
    m_ctx->session()->exec(
        QStringLiteral("SHOW CHARACTER SET;"), this,
        [this](const QueryResult &charsets) {
            m_ctx->session()->exec(
                QStringLiteral("SHOW COLLATION;"), this,
                [this, charsets](const QueryResult &collations) {
                    const auto firstColumn = [](const QueryResult &r) {
                        QStringList values;
                        for (const Row &row : r.rows)
                            values << row.value(0).toString();
                        values.sort();
                        return values;
                    };
                    m_model->setCharsets(firstColumn(charsets), firstColumn(collations));
                },
                false);
        },
        false);
}

bool StructureEditor::hasPendingChanges() const
{
    return m_model->hasChanges();
}

int StructureEditor::pendingCount() const
{
    return m_model->pendingCount();
}

QString StructureEditor::pendingSql() const
{
    return m_model->alterSql();
}

void StructureEditor::discardChanges()
{
    m_model->discardChanges();
}

bool StructureEditor::canUndo() const
{
    return m_model->canUndo();
}

bool StructureEditor::canRedo() const
{
    return m_model->canRedo();
}

void StructureEditor::undo()
{
    m_model->undo();
}

void StructureEditor::redo()
{
    m_model->redo();
}

bool StructureEditor::confirmCommit()
{
    const StructureChanges &changes = m_model->changes();
    if (changes.droppedColumns.isEmpty() && changes.droppedIndexes.isEmpty())
        return true;
    QStringList dropped;
    if (!changes.droppedColumns.isEmpty())
        dropped << tr("列: %1").arg(changes.droppedColumns.join(QStringLiteral(", ")));
    if (!changes.droppedIndexes.isEmpty())
        dropped << tr("インデックス: %1").arg(changes.droppedIndexes.join(QStringLiteral(", ")));
    const QString question = tr("テーブル「%1」から次を削除します。列のデータも失われます。").arg(m_table)
                             + QStringLiteral("\n\n") + dropped.join('\n') + QStringLiteral("\n\n")
                             + tr("この操作は元に戻せません。");
    QMessageBox box(QMessageBox::Warning, tr("列・インデックスを削除"), question, QMessageBox::Cancel, m_view->window());
    box.setObjectName(QStringLiteral("structureDropConfirm"));
    QPushButton *confirm = box.addButton(tr("削除して適用"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == confirm;
}

void StructureEditor::commit(const std::function<void(bool ok)> &done)
{
    const QString sql = pendingSql();
    if (m_committing || sql.isEmpty()) {
        done(!m_committing);
        return;
    }
    // Stays set until the server answers so a second Cmd+S cannot run the ALTER twice.
    m_committing = true;
    m_ctx->session()->exec(sql, this, [this, done](const QueryResult &r) {
        m_committing = false;
        if (!r.ok()) {
            QMessageBox::warning(m_view->window(), tr("構造を変更できません"),
                                 tr("サーバーがエラーを返しました。変更は保留されたままです。\n\n%1").arg(r.error));
            done(false);
            return;
        }
        // The staged structure is now the table's; the reload replaces it with what the
        // server actually stored (normalized types, default collations).
        TableStructure applied = m_model->staged().result();
        applied.foreignKeys = m_model->original().foreignKeys;
        m_model->setStructure(m_model->table(), applied);
        load();
        done(true);
    });
}

QList<int> StructureEditor::selectedSourceRows() const
{
    QList<int> rows;
    const auto *proxy = qobject_cast<QSortFilterProxyModel *>(m_view->model());
    if (!proxy || !m_view->selectionModel() || (proxy != m_columns && proxy != m_indexes))
        return rows;
    for (const QModelIndex &index : m_view->selectionModel()->selection().indexes()) {
        const int row = proxy->mapToSource(index).row();
        if (!rows.contains(row))
            rows << row;
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

void StructureEditor::selectSourceRow(int row, int column)
{
    auto *proxy = qobject_cast<QSortFilterProxyModel *>(m_view->model());
    if (!proxy)
        return;
    const QModelIndex index = proxy->mapFromSource(proxy->sourceModel()->index(row, column));
    if (!index.isValid())
        return;
    m_view->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_view->scrollTo(index);
}

void StructureEditor::addColumn()
{
    if (!showsColumns() || !m_model->isEditable())
        return;
    const int row = m_model->addColumn();
    selectSourceRow(row, StructureEditModel::Name);
    const QModelIndex index = m_view->currentIndex();
    if (index.isValid() && m_columns->mapToSource(index).row() == row)
        m_view->edit(index);
}

void StructureEditor::addIndex()
{
    if (m_model->isEditable())
        openIndexDialog(-1);
}

void StructureEditor::editIndex(int gridRow)
{
    const int row = m_indexes->mapToSource(m_indexes->index(gridRow, 0)).row();
    if (m_model->isEditable() && m_model->isIndexRow(row))
        openIndexDialog(row);
}

void StructureEditor::openIndexDialog(int sourceRow)
{
    const StagedStructure &staged = m_model->staged();
    QStringList taken;
    for (int i = 0; i < staged.indexes.size(); ++i)
        if (i != sourceRow && !staged.indexes.at(i).dropped)
            taken << staged.indexes.at(i).def.name;
    IndexDialog dialog(sourceRow < 0 ? IndexDef() : staged.indexes.at(sourceRow).def, m_model->columnNames(), taken,
                       m_view->window());
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (sourceRow < 0)
        selectSourceRow(m_model->addIndex(dialog.index()), 0);
    else
        m_model->setIndex(sourceRow, dialog.index());
}

void StructureEditor::setSelectedDropped(bool dropped)
{
    const QList<int> rows = selectedSourceRows();
    if (showsColumns())
        m_model->setColumnsDropped(rows, dropped);
    else
        m_model->setIndexesDropped(rows, dropped);
}

void StructureEditor::deleteSelected()
{
    setSelectedDropped(true);
}

bool StructureEditor::canMoveSelected(int delta) const
{
    const QList<int> rows = selectedSourceRows();
    if (!showsColumns() || !m_model->isEditable() || rows.size() != 1
        || !m_columns->filterRegularExpression().pattern().isEmpty())
        return false;
    const int to = rows.first() + delta;
    return to >= 0 && to < columnCount();
}

void StructureEditor::moveSelected(int delta)
{
    if (!canMoveSelected(delta))
        return;
    const int column = qMax(0, m_view->currentIndex().column());
    selectSourceRow(m_model->moveColumn(selectedSourceRows().first(), delta), column);
}

// One cell per selected row, or the whole row as TSV.
void StructureEditor::copySelected(int column, bool wholeRow)
{
    const auto *proxy = qobject_cast<QSortFilterProxyModel *>(m_view->model());
    QList<Row> values;
    for (int row : selectedSourceRows()) {
        Row cells;
        for (int c = wholeRow ? 0 : column; c < (wholeRow ? proxy->sourceModel()->columnCount() : column + 1); ++c)
            cells << proxy->sourceModel()->index(row, c).data();
        values << cells;
    }
    QApplication::clipboard()->setText(RowFormatter::format(RowFormat::Tsv, {}, values));
}

void StructureEditor::showContextMenu(const QPoint &pos)
{
    if (!m_model->isEditable())
        return;
    const QModelIndex index = m_view->indexAt(pos);
    QItemSelectionModel *selection = m_view->selectionModel();
    if (index.isValid() && !selection->isRowSelected(index.row(), {}))
        selection->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    const QList<int> rows = selectedSourceRows();
    const bool columns = showsColumns();
    bool anyLive = false, anyDeleted = false, anyEditable = false;
    for (int row : rows) {
        if (!columns && !m_model->isIndexRow(row))
            continue;
        anyEditable = true;
        const EditState state = columns ? m_model->changes().columns.at(row) : m_model->changes().indexes.at(row);
        const bool dropped = columns ? m_model->staged().columns.at(row).dropped : m_model->staged().indexes.at(row).dropped;
        (dropped || state == EditState::Deleted ? anyDeleted : anyLive) = true;
    }

    QMenu menu(m_view);
    if (columns) {
        if (rows.size() == 1)
            Theme::addMenuHeading(&menu, m_model->staged().columns.at(rows.first()).def.name);
        else if (rows.size() > 1)
            Theme::addMenuHeading(&menu, tr("%1 列を選択中").arg(rows.size()));
        menu.addAction(tr("列を追加"), this, &StructureEditor::addColumn);
        const bool single = rows.size() == 1;
        menu.addAction(tr("列を複製"), this, [this, rows] { selectSourceRow(m_model->duplicateColumn(rows.first()), StructureEditModel::Name); })
            ->setEnabled(single && !m_model->staged().columns.at(rows.first()).dropped
                         && !m_model->staged().columns.at(rows.first()).def.isGenerated());
        menu.addAction(tr("列名をコピー"), this, [this] { copySelected(StructureEditModel::Name, false); })->setEnabled(!rows.isEmpty());
        menu.addAction(tr("行をコピー"), this, [this] { copySelected(0, true); })->setEnabled(!rows.isEmpty());
        const bool onDefault = index.isValid() && index.column() == StructureEditModel::Default
                               && (index.flags() & Qt::ItemIsEditable);
        const int row = index.isValid() ? m_columns->mapToSource(index).row() : -1;
        menu.addAction(tr("NULL にする"), this, [this, row] {
            m_model->setColumnDefault(row, {ColumnDefault::Kind::Null, {}});
        })->setEnabled(onDefault && m_model->staged().columns.at(row).def.nullable);
        menu.addAction(tr("空文字にする"), this, [this, row] {
            m_model->setColumnDefault(row, {ColumnDefault::Kind::Literal, {}});
        })->setEnabled(onDefault);
        menu.addAction(tr("デフォルトなしにする"), this, [this, row] {
            m_model->setColumnDefault(row, {ColumnDefault::Kind::None, {}});
        })->setEnabled(onDefault);
        menu.addSeparator();
        menu.addAction(tr("上へ移動"), this, [this] { moveSelected(-1); })->setEnabled(canMoveSelected(-1));
        menu.addAction(tr("下へ移動"), this, [this] { moveSelected(1); })->setEnabled(canMoveSelected(1));
    } else {
        menu.addAction(tr("インデックスを追加…"), this, &StructureEditor::addIndex);
        const int row = rows.size() == 1 ? rows.first() : -1;
        menu.addAction(tr("インデックスを編集…"), this, [this, index] { editIndex(index.row()); })
            ->setEnabled(m_model->isIndexRow(row) && !m_model->staged().indexes.at(row).dropped);
        menu.addAction(tr("インデックス名をコピー"), this, [this] { copySelected(StructureEditModel::IndexName, false); })
            ->setEnabled(!rows.isEmpty());
    }
    menu.addSeparator();
    if (anyDeleted)
        menu.addAction(tr("削除を取り消す"), this, [this] { setSelectedDropped(false); });
    QAction *remove = Theme::addDangerAction(&menu, columns ? tr("列を削除") : tr("インデックスを削除"));
    remove->setEnabled(anyLive && anyEditable);
    connect(remove, &QAction::triggered, this, &StructureEditor::deleteSelected, Qt::QueuedConnection);
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}
