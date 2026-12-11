#pragma once

#include <QStyledItemDelegate>

// Cells of the table tab's grids. Paints pending edits and NULL / DEFAULT from
// TableEditModel's roles, reading theme tokens on every paint so it follows theme switches.
// A cell whose model offers StructureEditModel::ChoicesRole is edited with a combo box.
class CellDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;
};
