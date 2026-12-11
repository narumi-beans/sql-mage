#include "ui/CellDelegate.h"

#include "core/StructureEditModel.h"
#include "core/TableEditModel.h"
#include "ui/Theme.h"

#include <QComboBox>

QWidget *CellDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QVariant choices = index.data(StructureEditModel::ChoicesRole);
    if (choices.toStringList().isEmpty())
        return QStyledItemDelegate::createEditor(parent, option, index);
    // The base class reads and writes the editor through its user property, which is the
    // combo box's current text.
    auto *combo = new QComboBox(parent);
    combo->setFrame(false);
    combo->addItems(choices.toStringList());
    if (index.data(StructureEditModel::ChoicesStrictRole).toBool()) {
        auto *self = const_cast<CellDelegate *>(this);
        connect(combo, &QComboBox::activated, self, [self, combo] {
            emit self->commitData(combo);
            emit self->closeEditor(combo);
        });
    } else {
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
    }
    return combo;
}

void CellDelegate::initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    const ThemeTokens &t = Theme::instance().tokens();
    const QVariant kind = index.data(TableEditModel::CellKindRole);
    // NULL, DEFAULT and an empty string are placeholders, greyed so they read apart from text.
    if (kind.isValid()
        && (kind.toInt() != int(TableEditModel::Cell::Kind::Value) || index.data(Qt::EditRole).toString().isEmpty())) {
        option->font.setItalic(true);
        option->palette.setColor(QPalette::Text, t.gutter);
    }
    const QVariant state = index.data(TableEditModel::RowStateRole);
    if (!state.isValid())
        return;
    const auto rowState = TableEditModel::RowState(state.toInt());
    const bool dirty = index.data(TableEditModel::CellDirtyRole).toBool();
    if (rowState == TableEditModel::RowState::Deleted) {
        option->font.setStrikeOut(true);
        option->palette.setColor(QPalette::Text, t.gutter);
    } else if (rowState == TableEditModel::RowState::Inserted) {
        QColor soft = t.highlightSoft;
        soft.setAlpha(150);
        option->backgroundBrush = soft;
    } else if (dirty) {
        option->backgroundBrush = t.modified;
        option->palette.setColor(QPalette::Text, t.modifiedText);
        option->font.setBold(true);
    }
}
