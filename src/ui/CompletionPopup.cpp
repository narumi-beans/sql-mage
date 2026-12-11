#include "ui/CompletionPopup.h"

#include "ui/Theme.h"

#include <QAbstractListModel>
#include <QApplication>
#include <QListView>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace {

constexpr int kRowHeight = 24;
constexpr int kInset = 8;   // text inset inside a row
constexpr int kGap = 14;    // between name, type and kind
constexpr int kMargin = 4;  // around the list, inside the frame

QString kindLabel(SqlCompletion::Kind kind)
{
    switch (kind) {
    case SqlCompletion::Kind::Column: return CompletionPopup::tr("カラム");
    case SqlCompletion::Kind::Table: return CompletionPopup::tr("テーブル");
    case SqlCompletion::Kind::View: return CompletionPopup::tr("ビュー");
    case SqlCompletion::Kind::Database: return CompletionPopup::tr("データベース");
    case SqlCompletion::Kind::Keyword: return CompletionPopup::tr("キーワード");
    case SqlCompletion::Kind::Function: return CompletionPopup::tr("関数");
    }
    return {};
}

QFont kindFont()
{
    QFont f = QApplication::font();
    f.setPixelSize(11);
    return f;
}

// Each row: name on the left; on the right the column type, then what the candidate is.
class Delegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {0, kRowHeight}; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        const QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

        const ThemeTokens &t = Theme::instance().tokens();
        const bool selected = opt.state & QStyle::State_Selected;
        QColor faint = selected ? QColor(Qt::white) : t.sub;
        if (selected)
            faint.setAlpha(210);
        QRect rect = opt.rect.adjusted(kInset, 0, -kInset, 0);

        painter->save();
        painter->setFont(kindFont());
        painter->setPen(faint);
        const QString kind = index.data(Qt::UserRole).toString();
        painter->drawText(rect, Qt::AlignRight | Qt::AlignVCenter, kind);
        rect.setRight(rect.right() - painter->fontMetrics().horizontalAdvance(kind) - kGap);

        painter->setFont(Theme::monoFont(12));
        const QString detail = index.data(Qt::UserRole + 1).toString();
        if (!detail.isEmpty()) {
            const QString shown = painter->fontMetrics().elidedText(detail, Qt::ElideRight, rect.width() / 2);
            painter->drawText(rect, Qt::AlignRight | Qt::AlignVCenter, shown);
            rect.setRight(rect.right() - painter->fontMetrics().horizontalAdvance(shown) - kGap);
        }
        painter->setPen(selected ? QColor(Qt::white) : t.text);
        painter->drawText(rect, Qt::AlignLeft | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight, rect.width()));
        painter->restore();
    }
};

} // namespace

class CompletionPopup::Model : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    void set(const QList<SqlCompletion::Candidate> &candidates)
    {
        beginResetModel();
        m_candidates = candidates;
        endResetModel();
    }
    const QList<SqlCompletion::Candidate> &candidates() const { return m_candidates; }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_candidates.size()); }
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        const SqlCompletion::Candidate &c = m_candidates.at(index.row());
        switch (role) {
        case Qt::DisplayRole: return c.text;
        case Qt::UserRole: return kindLabel(c.kind);
        case Qt::UserRole + 1: return c.detail;
        default: return {};
        }
    }

private:
    QList<SqlCompletion::Candidate> m_candidates;
};

CompletionPopup::CompletionPopup(QWidget *editor)
    : QFrame(editor->window()), m_editor(editor), m_view(new QListView(this)), m_model(new Model(this))
{
    setObjectName(QStringLiteral("completionPopup"));
    setFocusPolicy(Qt::NoFocus);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(kMargin, kMargin, kMargin, kMargin);
    layout->addWidget(m_view);

    m_view->setObjectName(QStringLiteral("completionList"));
    m_view->setModel(m_model);
    m_view->setItemDelegate(new Delegate(m_view));
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setUniformItemSizes(true);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setFocusPolicy(Qt::NoFocus);
    m_view->verticalScrollBar()->setFocusPolicy(Qt::NoFocus);
    connect(m_view, &QListView::clicked, this, [this](const QModelIndex &index) {
        emit clicked(m_model->candidates().at(index.row()));
    });
    hide();
}

void CompletionPopup::showCandidates(const QList<SqlCompletion::Candidate> &candidates, const QRect &anchor)
{
    QWidget *host = m_editor->window();
    if (parentWidget() != host)
        setParent(host);
    m_model->set(candidates);
    m_view->setCurrentIndex(m_model->index(0));
    m_view->scrollToTop();

    const QFontMetrics mono(Theme::monoFont(12));
    const QFontMetrics kind(kindFont());
    int width = 0;
    // The widest of the first screens of rows is enough; measuring thousands would delay the popup.
    for (int i = 0; i < qMin<int>(candidates.size(), 200); ++i) {
        const SqlCompletion::Candidate &c = candidates[i];
        int w = mono.horizontalAdvance(c.text) + kGap + kind.horizontalAdvance(kindLabel(c.kind));
        if (!c.detail.isEmpty())
            w += mono.horizontalAdvance(c.detail) + kGap;
        width = qMax(width, w);
    }
    const int chrome = 2 * (kMargin + frameWidth() + kInset);
    const bool scrolls = candidates.size() > kMaxVisibleRows;
    width = qBound(260, width + chrome + (scrolls ? m_view->verticalScrollBar()->sizeHint().width() : 0), 560);
    const int height = qMin<int>(candidates.size(), kMaxVisibleRows) * kRowHeight + 2 * (kMargin + frameWidth());

    // The candidate names line up with the text they complete.
    QPoint pos = host->mapFromGlobal(anchor.bottomLeft()) + QPoint(-(kMargin + frameWidth() + kInset), 3);
    if (pos.y() + height > host->height())
        pos.setY(host->mapFromGlobal(anchor.topLeft()).y() - height - 2);
    pos.setX(qBound(0, pos.x(), qMax(0, host->width() - width)));
    setGeometry(QRect(pos, QSize(width, height)));
    show();
    raise();
}

int CompletionPopup::count() const
{
    return m_model->rowCount();
}

int CompletionPopup::currentRow() const
{
    return m_view->currentIndex().row();
}

const SqlCompletion::Candidate *CompletionPopup::current() const
{
    const int row = currentRow();
    return row >= 0 && row < count() ? &m_model->candidates().at(row) : nullptr;
}

void CompletionPopup::moveSelection(int rows)
{
    if (count() == 0)
        return;
    m_view->setCurrentIndex(m_model->index(qBound(0, currentRow() + rows, count() - 1)));
}
