#include "ui/IndexDialog.h"

#include "ui/Theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

enum { NameColumn, PrefixColumn };
const int kKeyPartRole = Qt::UserRole + 1;  // QVariantList {name, descending, expression}

} // namespace

IndexDialog::IndexDialog(const IndexDef &index, const QStringList &columns, const QStringList &takenNames, QWidget *parent)
    : QDialog(parent), m_initial(index), m_takenNames(takenNames), m_nameEdited(!index.name.isEmpty())
{
    setWindowTitle(index.columns.isEmpty() ? tr("インデックスを追加") : tr("インデックスを編集"));

    m_name = new QLineEdit(index.name, this);
    m_name->setObjectName(QStringLiteral("indexNameField"));
    m_name->setFont(Theme::monoFont(12));
    m_kind = new QComboBox(this);
    m_kind->setObjectName(QStringLiteral("indexKindCombo"));
    for (IndexDef::Kind kind : {IndexDef::Kind::Index, IndexDef::Kind::Unique, IndexDef::Kind::Fulltext,
                                IndexDef::Kind::Spatial, IndexDef::Kind::Primary})
        m_kind->addItem(IndexDef::kindName(kind), int(kind));
    m_kind->setCurrentIndex(m_kind->findData(int(index.kind)));

    m_columns = new QTableWidget(0, 2, this);
    m_columns->setObjectName(QStringLiteral("indexColumnsTable"));
    m_columns->setFont(Theme::monoFont(12));
    m_columns->setHorizontalHeaderLabels({tr("列"), tr("プレフィックス長")});
    m_columns->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
    m_columns->horizontalHeader()->setSectionResizeMode(PrefixColumn, QHeaderView::ResizeToContents);
    m_columns->verticalHeader()->hide();
    m_columns->verticalHeader()->setDefaultSectionSize(24);
    m_columns->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_columns->setSelectionMode(QAbstractItemView::SingleSelection);

    const auto addRow = [this](const IndexColumn &part, bool checked) {
        const int row = m_columns->rowCount();
        m_columns->insertRow(row);
        auto *name = new QTableWidgetItem(part.name.isEmpty() ? part.expression
                                                              : part.descending ? part.name + QStringLiteral(" DESC") : part.name);
        name->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        name->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        name->setData(kKeyPartRole, QVariantList{part.name, part.descending, part.expression});
        m_columns->setItem(row, NameColumn, name);
        auto *prefix = new QTableWidgetItem(part.prefixLength > 0 ? QString::number(part.prefixLength) : QString());
        if (part.name.isEmpty())
            prefix->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        m_columns->setItem(row, PrefixColumn, prefix);
    };
    QStringList used;
    for (const IndexColumn &part : index.columns) {
        addRow(part, true);
        used << part.name;
    }
    for (const QString &column : columns)
        if (!used.contains(column))
            addRow(IndexColumn{column, 0, false, {}}, false);

    auto *up = new QToolButton(this);
    up->setObjectName(QStringLiteral("indexColumnUpButton"));
    up->setText(QStringLiteral("↑"));
    up->setToolTip(tr("上へ移動"));
    up->setAccessibleName(tr("上へ移動"));
    auto *down = new QToolButton(this);
    down->setObjectName(QStringLiteral("indexColumnDownButton"));
    down->setText(QStringLiteral("↓"));
    down->setToolTip(tr("下へ移動"));
    down->setAccessibleName(tr("下へ移動"));
    connect(up, &QToolButton::clicked, this, [this] { moveRow(-1); });
    connect(down, &QToolButton::clicked, this, [this] { moveRow(1); });

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setProperty("primary", true);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *form = new QFormLayout;
    form->addRow(tr("名前"), m_name);
    form->addRow(tr("種類"), m_kind);
    auto *hint = new QLabel(tr("チェックした列が上から順にキーになります。"), this);
    hint->setProperty("role", "hint");
    auto *moveRowLayout = new QHBoxLayout;
    moveRowLayout->addWidget(hint, 1);
    moveRowLayout->addWidget(up);
    moveRowLayout->addWidget(down);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_columns, 1);
    layout->addLayout(moveRowLayout);
    layout->addWidget(m_buttons);
    resize(420, 420);

    connect(m_name, &QLineEdit::textEdited, this, [this] { m_nameEdited = true; });
    connect(m_name, &QLineEdit::textChanged, this, &IndexDialog::updateState);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &IndexDialog::updateState);
    connect(m_columns, &QTableWidget::itemChanged, this, &IndexDialog::updateState);
    updateState();
}

IndexDef IndexDialog::index() const
{
    IndexDef out = m_initial;
    out.kind = IndexDef::Kind(m_kind->currentData().toInt());
    out.name = out.kind == IndexDef::Kind::Primary ? QStringLiteral("PRIMARY") : m_name->text().trimmed();
    out.columns.clear();
    for (int row = 0; row < m_columns->rowCount(); ++row) {
        // Rows are briefly incomplete while moveRow swaps their items.
        const QTableWidgetItem *name = m_columns->item(row, NameColumn);
        const QTableWidgetItem *prefix = m_columns->item(row, PrefixColumn);
        if (!name || !prefix || name->checkState() != Qt::Checked)
            continue;
        const QVariantList part = name->data(kKeyPartRole).toList();
        out.columns << IndexColumn{part.value(0).toString(), qMax(0, prefix->text().toInt()), part.value(1).toBool(),
                                   part.value(2).toString()};
    }
    return out;
}

void IndexDialog::moveRow(int delta)
{
    const int from = m_columns->currentRow();
    const int to = from + delta;
    if (from < 0 || to < 0 || to >= m_columns->rowCount())
        return;
    for (int column = 0; column < m_columns->columnCount(); ++column) {
        QTableWidgetItem *a = m_columns->takeItem(from, column);
        QTableWidgetItem *b = m_columns->takeItem(to, column);
        m_columns->setItem(from, column, b);
        m_columns->setItem(to, column, a);
    }
    m_columns->setCurrentCell(to, NameColumn);
}

void IndexDialog::updateState()
{
    const IndexDef current = index();
    const bool primary = current.kind == IndexDef::Kind::Primary;
    m_name->setEnabled(!primary);
    // Until the user names the index, the name follows its first column.
    if (!m_nameEdited && !primary) {
        const QSignalBlocker blocker(m_name);
        m_name->setText(current.columns.isEmpty() || current.columns.first().name.isEmpty()
                            ? QString()
                            : QStringLiteral("idx_") + current.columns.first().name);
    }
    const QString name = primary ? QStringLiteral("PRIMARY") : m_name->text().trimmed();
    m_buttons->button(QDialogButtonBox::Ok)
        ->setEnabled(!current.columns.isEmpty() && !name.isEmpty() && !m_takenNames.contains(name, Qt::CaseInsensitive));
}
