#include "ui/CodeEditor.h"

#include "core/AppSettings.h"
#include "ui/SqlCompleter.h"
#include "ui/SqlHighlighter.h"
#include "ui/Theme.h"

#include <QPainter>
#include <QTextBlock>

namespace {

class Gutter : public QWidget {
public:
    explicit Gutter(CodeEditor *editor) : QWidget(editor), m_editor(editor) {}
    QSize sizeHint() const override { return {m_editor->gutterWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent *event) override { m_editor->paintGutter(event); }

private:
    CodeEditor *m_editor;
};

// QPlainTextDocumentLayout ignores QTextBlockFormat::lineHeight. QPlainTextEdit stacks
// blocks by blockBoundingRect(), so padding each block's rect yields the 21px rhythm.
class SpacedLayout : public QPlainTextDocumentLayout {
public:
    using QPlainTextDocumentLayout::QPlainTextDocumentLayout;

    QRectF blockBoundingRect(const QTextBlock &block) const override
    {
        QRectF r = QPlainTextDocumentLayout::blockBoundingRect(block);
        const QTextLayout *layout = block.layout();
        if (block.isVisible() && layout && layout->lineCount() > 0) {
            const qreal natural = layout->lineAt(0).height();
            r.setHeight(r.height() + qMax<qreal>(0, CodeEditor::kLineHeight - natural) * layout->lineCount());
        }
        return r;
    }
};

} // namespace

CodeEditor::CodeEditor(QWidget *parent) : QPlainTextEdit(parent), m_gutter(new Gutter(this))
{
    auto *doc = new QTextDocument(this);
    doc->setDocumentLayout(new SpacedLayout(doc));
    setDocument(doc);

    setObjectName(QStringLiteral("sqlEditor"));
    setProperty("mono", true);
    setMinimumHeight(170);
    setFont(Theme::monoFont(13));  // QSS refines the size to 12.5px
    m_highlighter = new SqlHighlighter(document());

    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateGutterWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateExtraSelections);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        // Match colours come from the theme, so they are rebuilt by whoever set them.
        m_matchSelections.clear();
        updateExtraSelections();
        m_gutter->update();
    });
    document()->setDocumentMargin(8);
    connect(&AppSettings::notifier(), &AppSettings::Notifier::changed, this, &CodeEditor::applySettings);
    applySettings();
}

void CodeEditor::applySettings()
{
    // The gutter replaces the global QPlainTextEdit padding; the document margin
    // keeps the text off the gutter edge. The font size is in the widget's own sheet
    // because it has to win over the application's.
    setStyleSheet(QStringLiteral("QPlainTextEdit#sqlEditor { padding: 0; font-size: %1px; }")
                      .arg(AppSettings::editorFontSize()));
    setLineWrapMode(AppSettings::editorWrap() ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    QTextOption option = document()->defaultTextOption();
    option.setFlags(AppSettings::editorShowWhitespace() ? option.flags() | QTextOption::ShowTabsAndSpaces
                                                        : option.flags() & ~QTextOption::ShowTabsAndSpaces);
    document()->setDefaultTextOption(option);
    m_highlightLine = AppSettings::editorHighlightLine();
    updateGutterWidth();
    updateExtraSelections();
}

void CodeEditor::setSql(const QString &sql)
{
    setPlainText(sql);
    moveCursor(QTextCursor::End);
}

void CodeEditor::replaceSelectionOrAll(const QString &text)
{
    QTextCursor cursor = textCursor();
    cursor.beginEditBlock();
    if (!cursor.hasSelection())
        cursor.select(QTextCursor::Document);
    cursor.insertText(text);
    cursor.endEditBlock();
    setTextCursor(cursor);
}

int CodeEditor::gutterWidth() const
{
    int digits = QString::number(qMax(1, blockCount())).size();
    digits = qMax(digits, 2);
    return qMax(40, 16 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits);
}

void CodeEditor::updateGutterWidth()
{
    setViewportMargins(gutterWidth(), 0, 0, 0);
}

void CodeEditor::updateGutter(const QRect &rect, int dy)
{
    if (dy)
        m_gutter->scroll(0, dy);
    else
        m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
}

void CodeEditor::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    const QRect vp = viewport()->geometry();
    m_gutter->setGeometry(QRect(vp.left() - gutterWidth(), vp.top(), gutterWidth(), vp.height()));
}

void CodeEditor::changeEvent(QEvent *event)
{
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * kIndent);
        updateGutterWidth();
    }
}

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
    if (m_completer && m_completer->keyPressed(event))
        return;
    if (event->key() == Qt::Key_Tab && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        QTextCursor cursor = textCursor();
        const int column = cursor.positionInBlock();
        cursor.insertText(QString(kIndent - column % kIndent, QLatin1Char(' ')));
    } else {
        QPlainTextEdit::keyPressEvent(event);
    }
    if (m_completer)
        m_completer->keyHandled(event);
}

bool CodeEditor::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride && m_completer && m_completer->isOpen()) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            // Esc closes the candidate list first; only the next one reaches Esc shortcuts.
            event->accept();
            return true;
        }
        // A shortcut such as run (Ctrl+Enter) is about to fire and no key press will follow.
        if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier) && key->key() != Qt::Key_Control
            && key->key() != Qt::Key_Alt)
            m_completer->close();
    }
    return QPlainTextEdit::event(event);
}

void CodeEditor::focusOutEvent(QFocusEvent *event)
{
    if (m_completer)
        m_completer->close();
    QPlainTextEdit::focusOutEvent(event);
}

void CodeEditor::setCompleter(SqlCompleter *completer)
{
    m_completer = completer;
}

void CodeEditor::setSearchMatches(const QList<TextSearch::Range> &matches, int current)
{
    // Thousands of extra selections make every repaint slow; the counter still reports them all.
    constexpr int kMaxMarked = 3000;
    const ThemeTokens &t = Theme::instance().tokens();
    QTextCharFormat other;
    QColor soft = t.folder;
    soft.setAlpha(Theme::instance().mode() == Theme::Mode::Dark ? 95 : 80);
    other.setBackground(soft);
    QTextCharFormat active;
    active.setBackground(t.highlight);
    active.setForeground(Qt::white);

    m_matchSelections.clear();
    const int last = document()->characterCount() - 1;
    auto add = [&](const TextSearch::Range &range, const QTextCharFormat &format) {
        if (range.length == 0 || range.start + range.length > last)
            return;
        QTextEdit::ExtraSelection selection;
        selection.format = format;
        selection.cursor = QTextCursor(document());
        selection.cursor.setPosition(range.start);
        selection.cursor.setPosition(range.start + range.length, QTextCursor::KeepAnchor);
        m_matchSelections << selection;
    };
    for (int i = 0; i < matches.size() && i < kMaxMarked; ++i)
        if (i != current)
            add(matches[i], other);
    if (current >= 0 && current < matches.size())
        add(matches[current], active);
    updateExtraSelections();
}

void CodeEditor::updateExtraSelections()
{
    QList<QTextEdit::ExtraSelection> selections;
    if (m_highlightLine) {
        QTextEdit::ExtraSelection line;
        line.format.setBackground(Theme::instance().tokens().panel);
        line.format.setProperty(QTextFormat::FullWidthSelection, true);
        line.cursor = textCursor();
        line.cursor.clearSelection();
        selections << line;
    }
    setExtraSelections(selections + m_matchSelections);
    m_gutter->update();
}

void CodeEditor::paintGutter(QPaintEvent *event)
{
    const ThemeTokens &t = Theme::instance().tokens();
    QPainter painter(m_gutter);
    painter.fillRect(event->rect(), t.panel);
    painter.setPen(t.border);
    painter.drawLine(m_gutter->width() - 1, event->rect().top(), m_gutter->width() - 1, event->rect().bottom());
    painter.setFont(font());

    const int current = textCursor().blockNumber();
    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    qreal top = blockBoundingGeometry(block).translated(contentOffset()).top();
    while (block.isValid() && top <= event->rect().bottom()) {
        const qreal height = blockBoundingRect(block).height();
        if (block.isVisible() && top + height >= event->rect().top()) {
            // Align the number with the first text line of the block.
            const QTextLine textLine = block.layout()->lineCount() > 0 ? block.layout()->lineAt(0) : QTextLine();
            const qreal lineTop = textLine.isValid() ? top + textLine.y() : top;
            const qreal lineHeight = textLine.isValid() ? textLine.height() : height;
            painter.setPen(number == current ? t.text : t.gutter);
            painter.drawText(QRectF(0, lineTop, m_gutter->width() - 9, lineHeight), Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(number + 1));
        }
        top += height;
        block = block.next();
        ++number;
    }
}
