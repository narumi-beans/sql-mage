#include "ui/FindBar.h"

#include "ui/CodeEditor.h"
#include "ui/Theme.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QToolButton>

namespace {

QToolButton *optionButton(const QString &name, const QString &text, const QString &tooltip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(name);
    b->setText(text);
    b->setCheckable(true);
    b->setToolTip(tooltip);
    b->setAccessibleName(tooltip);
    return b;
}

QToolButton *stepButton(const QString &name, const QString &text, const QString &tooltip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(name);
    b->setText(text);
    b->setToolTip(tooltip);
    b->setAccessibleName(tooltip);
    return b;
}

} // namespace

FindBar::FindBar(CodeEditor *editor, QWidget *parent) : QFrame(parent), m_editor(editor)
{
    setObjectName(QStringLiteral("findBar"));
    setFrameShape(QFrame::NoFrame);

    m_expandButton = new QToolButton(this);
    m_expandButton->setObjectName(QStringLiteral("findExpandButton"));
    m_expandButton->setCheckable(true);
    m_expandButton->setIconSize(QSize(12, 12));
    Theme::setIconButton(m_expandButton, QStringLiteral("chevron-right"), tr("置換を表示"));

    m_findEdit = new QLineEdit(this);
    m_findEdit->setObjectName(QStringLiteral("findEdit"));
    m_findEdit->setPlaceholderText(tr("検索"));
    m_findEdit->setProperty("mono", true);
    m_findEdit->setMinimumWidth(180);
    m_findEdit->setMaximumWidth(360);
    m_findEdit->installEventFilter(this);

    m_replaceEdit = new QLineEdit(this);
    m_replaceEdit->setObjectName(QStringLiteral("replaceEdit"));
    m_replaceEdit->setPlaceholderText(tr("置換"));
    m_replaceEdit->setProperty("mono", true);
    m_replaceEdit->setMaximumWidth(360);
    m_replaceEdit->installEventFilter(this);

    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName(QStringLiteral("findCountLabel"));
    m_countLabel->setMinimumWidth(72);

    m_caseButton = optionButton(QStringLiteral("findCaseButton"), QStringLiteral("Aa"), tr("大文字と小文字を区別"), this);
    m_wordButton = optionButton(QStringLiteral("findWordButton"), QStringLiteral("ab"), tr("単語単位で検索"), this);
    QFont underlined = m_wordButton->font();
    underlined.setUnderline(true);
    m_wordButton->setFont(underlined);
    m_regexButton = optionButton(QStringLiteral("findRegexButton"), QStringLiteral(".*"), tr("正規表現"), this);
    auto *previous = stepButton(QStringLiteral("findPreviousButton"), QStringLiteral("↑"), tr("前を検索（Shift+Enter）"), this);
    auto *next = stepButton(QStringLiteral("findNextButton"), QStringLiteral("↓"), tr("次を検索（Enter）"), this);
    auto *closeButton = new QToolButton(this);
    closeButton->setObjectName(QStringLiteral("findCloseButton"));
    closeButton->setIconSize(QSize(12, 12));
    Theme::setIconButton(closeButton, QStringLiteral("close"), tr("閉じる（Esc）"));

    m_replaceButton = new QPushButton(tr("置換"), this);
    m_replaceButton->setObjectName(QStringLiteral("replaceButton"));
    m_replaceButton->setAutoDefault(false);
    m_replaceAllButton = new QPushButton(tr("すべて置換"), this);
    m_replaceAllButton->setObjectName(QStringLiteral("replaceAllButton"));
    m_replaceAllButton->setAutoDefault(false);

    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(8, 5, 8, 5);
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(5);
    grid->addWidget(m_expandButton, 0, 0);
    grid->addWidget(m_findEdit, 0, 1);
    auto *findTools = new QHBoxLayout;
    findTools->setSpacing(2);
    findTools->addWidget(m_caseButton);
    findTools->addWidget(m_wordButton);
    findTools->addWidget(m_regexButton);
    findTools->addSpacing(6);
    findTools->addWidget(previous);
    findTools->addWidget(next);
    findTools->addSpacing(6);
    findTools->addWidget(m_countLabel);
    findTools->addStretch(1);
    findTools->addWidget(closeButton);
    grid->addLayout(findTools, 0, 2);
    grid->addWidget(m_replaceEdit, 1, 1);
    auto *replaceTools = new QHBoxLayout;
    replaceTools->setSpacing(6);
    replaceTools->addWidget(m_replaceButton);
    replaceTools->addWidget(m_replaceAllButton);
    replaceTools->addStretch(1);
    grid->addLayout(replaceTools, 1, 2);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 2);
    setTabOrder(m_findEdit, m_replaceEdit);

    connect(m_findEdit, &QLineEdit::textEdited, this, &FindBar::searchFromOrigin);
    for (QToolButton *option : {m_caseButton, m_wordButton, m_regexButton})
        connect(option, &QToolButton::toggled, this, &FindBar::searchFromOrigin);
    connect(previous, &QToolButton::clicked, this, &FindBar::findPrevious);
    connect(next, &QToolButton::clicked, this, &FindBar::findNext);
    connect(closeButton, &QToolButton::clicked, this, &FindBar::close);
    connect(m_expandButton, &QToolButton::toggled, this, &FindBar::setReplaceVisible);
    connect(m_replaceButton, &QPushButton::clicked, this, &FindBar::replaceCurrent);
    connect(m_replaceAllButton, &QPushButton::clicked, this, &FindBar::replaceAll);

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &FindBar::close);
    m_editorEscape = new QShortcut(QKeySequence(Qt::Key_Escape), m_editor, nullptr, nullptr, Qt::WidgetShortcut);
    m_editorEscape->setEnabled(false);
    connect(m_editorEscape, &QShortcut::activated, this, &FindBar::close);

    connect(m_editor, &QPlainTextEdit::textChanged, this, [this] {
        if (!isVisible())
            return;
        if (!m_replacingAll)
            m_notice.clear();
        search();
    });
    connect(m_editor, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (isVisible())
            showState();
    });
    connect(m_editor, &QPlainTextEdit::selectionChanged, this, [this] {
        if (isVisible())
            showState();
    });
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        if (isVisible())
            showState();
    });

    setReplaceVisible(false);
    hide();
}

void FindBar::open(bool withReplace)
{
    QTextCursor seed = m_editor->textCursor();
    if (!seed.hasSelection())
        seed.select(QTextCursor::WordUnderCursor);
    // selectedText() separates lines with U+2029; a multi-line selection is not a useful pattern.
    const QString text = seed.selectedText();
    if (!text.isEmpty() && !text.contains(QChar::ParagraphSeparator)) {
        m_findEdit->setText(m_regexButton->isChecked() ? QRegularExpression::escape(text) : text);
        m_origin = seed.selectionStart();
    } else {
        m_origin = m_editor->textCursor().selectionStart();
    }

    if (withReplace)
        m_expandButton->setChecked(true);
    show();
    m_editorEscape->setEnabled(true);
    searchFromOrigin();
    m_findEdit->setFocus();
    m_findEdit->selectAll();
}

void FindBar::close()
{
    hide();
    m_editorEscape->setEnabled(false);
    m_editor->setSearchMatches({}, -1);
    m_editor->setFocus();
}

TextSearch::Options FindBar::options() const
{
    TextSearch::Options o;
    o.matchCase = m_caseButton->isChecked();
    o.wholeWord = m_wordButton->isChecked();
    o.regex = m_regexButton->isChecked();
    return o;
}

void FindBar::search()
{
    m_query = TextSearch::Query(m_findEdit->text(), options());
    m_matches = m_query.findAll(m_editor->toPlainText());
    showState();
}

void FindBar::searchFromOrigin()
{
    m_notice.clear();
    search();
    for (int i = 0; i < m_matches.size(); ++i) {
        if (m_matches[i].start >= m_origin) {
            select(i);
            return;
        }
    }
    if (!m_matches.isEmpty())
        select(0);
}

int FindBar::currentMatch() const
{
    const QTextCursor cursor = m_editor->textCursor();
    const TextSearch::Range selection{cursor.selectionStart(), cursor.selectionEnd() - cursor.selectionStart()};
    return int(m_matches.indexOf(selection));
}

void FindBar::showState()
{
    const bool invalid = !m_query.isValid();
    const int current = currentMatch();
    QString text;
    if (invalid)
        text = tr("正規表現エラー");
    else if (!m_notice.isEmpty())
        text = m_notice;
    else if (m_query.isEmpty())
        text = QString();
    else if (m_matches.isEmpty())
        text = tr("一致なし");
    else if (current >= 0)
        text = tr("%1 / %2").arg(current + 1).arg(m_matches.size());
    else
        text = tr("%1 件").arg(m_matches.size());
    m_countLabel->setText(text);
    m_countLabel->setToolTip(m_query.error());
    m_findEdit->setToolTip(m_query.error());
    if (m_findEdit->property("invalid").toBool() != invalid) {
        m_findEdit->setProperty("invalid", invalid);
        m_countLabel->setProperty("invalid", invalid);
        Theme::repolish(m_findEdit);
        Theme::repolish(m_countLabel);
    }
    const bool canReplace = !m_matches.isEmpty();
    m_replaceButton->setEnabled(canReplace);
    m_replaceAllButton->setEnabled(canReplace);
    m_editor->setSearchMatches(m_matches, current);
}

void FindBar::select(int index)
{
    const TextSearch::Range match = m_matches.at(index);
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(match.start);
    cursor.setPosition(match.start + match.length, QTextCursor::KeepAnchor);
    m_editor->setTextCursor(cursor);
}

void FindBar::findNext()
{
    m_notice.clear();
    if (m_matches.isEmpty()) {
        showState();
        return;
    }
    const QTextCursor cursor = m_editor->textCursor();
    const int current = currentMatch();
    int next = 0;
    while (next < m_matches.size() && m_matches[next].start < cursor.selectionEnd())
        ++next;
    // An empty match at the cursor is the one we are on, not the next one.
    if (next == current)
        ++next;
    select(next < m_matches.size() ? next : 0);
    m_origin = m_editor->textCursor().selectionStart();
}

void FindBar::findPrevious()
{
    m_notice.clear();
    if (m_matches.isEmpty()) {
        showState();
        return;
    }
    const int start = m_editor->textCursor().selectionStart();
    int previous = int(m_matches.size()) - 1;
    while (previous >= 0 && m_matches[previous].start >= start)
        --previous;
    select(previous >= 0 ? previous : int(m_matches.size()) - 1);
    m_origin = m_editor->textCursor().selectionStart();
}

void FindBar::replaceCurrent()
{
    const int current = currentMatch();
    if (current < 0) {
        findNext();
        return;
    }
    const QString with = m_query.replacement(m_editor->toPlainText(), m_matches[current], m_replaceEdit->text());
    QTextCursor cursor = m_editor->textCursor();
    cursor.insertText(with);
    m_editor->setTextCursor(cursor);
    findNext();
}

void FindBar::replaceAll()
{
    int count = 0;
    const QString replaced = m_query.replaceAll(m_editor->toPlainText(), m_replaceEdit->text(), &count);
    if (count == 0)
        return;
    const int position = m_editor->textCursor().position();
    m_replacingAll = true;
    QTextCursor cursor(m_editor->document());
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(replaced);
    cursor.endEditBlock();
    cursor.setPosition(qMin(position, int(replaced.size())));
    m_editor->setTextCursor(cursor);
    m_replacingAll = false;
    m_notice = tr("%1 件を置換しました").arg(count);
    showState();
}

void FindBar::setReplaceVisible(bool visible)
{
    m_expandButton->setIcon(Theme::icon(visible ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right")));
    const QString tooltip = visible ? tr("置換を隠す") : tr("置換を表示");
    m_expandButton->setToolTip(tooltip);
    m_expandButton->setAccessibleName(tooltip);
    for (QWidget *w : {static_cast<QWidget *>(m_replaceEdit), static_cast<QWidget *>(m_replaceButton),
                       static_cast<QWidget *>(m_replaceAllButton)})
        w->setVisible(visible);
}

bool FindBar::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (enter && !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
            if (watched == m_replaceEdit)
                replaceCurrent();
            else if (key->modifiers() & Qt::ShiftModifier)
                findPrevious();
            else
                findNext();
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}
