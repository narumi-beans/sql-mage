#pragma once

#include <QStyledItemDelegate>

namespace ConnectionRoles {
constexpr int Id = Qt::UserRole + 1;
constexpr int IsGroup = Qt::UserRole + 2;
constexpr int Label = Qt::UserRole + 3;
constexpr int Count = Qt::UserRole + 4;
constexpr int GroupName = Qt::UserRole + 5;  // display name
constexpr int GroupKey = Qt::UserRole + 6;   // group items: the stored group name
}

class ConnectionItemDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};
