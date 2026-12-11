#include "ui/ConnectionItemDelegate.h"
#include "core/EnvLabel.h"
#include "ui/Theme.h"

#include <QPainter>

namespace {
constexpr int RowHeight = 30;
constexpr int ChipHeight = 18;
constexpr int ChipPadding = 8;
constexpr int IconSize = 16;
}

QSize ConnectionItemDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    size.setHeight(RowHeight);
    return size;
}

void ConnectionItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const auto &tokens = Theme::instance().tokens();
    const bool isGroup = index.data(ConnectionRoles::IsGroup).toBool();
    const bool selected = option.state & QStyle::State_Selected;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    if (selected)
        painter->fillRect(option.rect, tokens.highlight);
    else if (option.state & QStyle::State_MouseOver)
        painter->fillRect(option.rect, tokens.alt);

    const QColor textColor = selected ? QColor(Qt::white) : tokens.text;
    const QColor subColor = selected ? QColor(255, 255, 255, 190) : tokens.sub;

    const QRect r = option.rect.adjusted(8, 0, -8, 0);
    const QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
    const QRect iconRect(r.left(), r.center().y() - IconSize / 2 + 1, IconSize, IconSize);
    icon.paint(painter, iconRect, Qt::AlignCenter, QIcon::Normal);
    int x = iconRect.right() + 8;

    QFont font = option.font;
    font.setBold(isGroup);
    painter->setFont(font);
    const QFontMetrics fm(font);
    const QString name = index.data(Qt::DisplayRole).toString();
    const int avail = r.right() - x;
    const QString elided = fm.elidedText(name, Qt::ElideRight, avail);
    painter->setPen(textColor);
    painter->drawText(QRect(x, r.top(), avail, r.height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
    x += fm.horizontalAdvance(elided) + 6;

    if (isGroup) {
        painter->setFont(option.font);
        painter->setPen(subColor);
        painter->drawText(QRect(x, r.top(), r.right() - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                          QStringLiteral("(%1)").arg(index.data(ConnectionRoles::Count).toInt()));
    } else if (index.data(ConnectionRoles::Label).isValid()) {
        const auto label = static_cast<EnvLabel>(index.data(ConnectionRoles::Label).toInt());
        const ChipColors colors = Theme::instance().chipColors(label);
        QFont chipFont = option.font;
        chipFont.setPixelSize(11);
        chipFont.setWeight(QFont::Medium);
        const QFontMetrics cfm(chipFont);
        const QString text = QString::fromUtf8(envLabelInfo(label).display);
        const int w = cfm.horizontalAdvance(text) + ChipPadding * 2;
        const QRectF chip(x + 0.5, r.center().y() - ChipHeight / 2.0 + 0.5, w - 1, ChipHeight - 1);
        if (chip.right() <= option.rect.right()) {
            painter->setPen(QPen(QColor(colors.border), 1));
            painter->setBrush(QColor(colors.background));
            painter->drawRoundedRect(chip, 3, 3);
            painter->setFont(chipFont);
            painter->setPen(QColor(colors.text));
            painter->drawText(chip, Qt::AlignCenter, text);
        }
    }
    painter->restore();
}
