#include "ui/SqlCompleter.h"

#include "core/AppSettings.h"

#include "ui/CodeEditor.h"
#include "ui/CompletionPopup.h"
#include "ui/SchemaCache.h"
#include "ui/WorkspaceContext.h"

#include <QKeyEvent>
#include <QScrollBar>

namespace {

// How a key acts on an open popup.
enum class PopupKey { None, Up, Down, PageUp, PageDown, Accept, Close };

PopupKey popupKey(const QKeyEvent *event)
{
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return PopupKey::None;
    switch (event->key()) {
    case Qt::Key_Up: return PopupKey::Up;
    case Qt::Key_Down: return PopupKey::Down;
    case Qt::Key_PageUp: return PopupKey::PageUp;
    case Qt::Key_PageDown: return PopupKey::PageDown;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab: return PopupKey::Accept;
    case Qt::Key_Escape: return PopupKey::Close;
    default: return PopupKey::None;
    }
}

bool isManualTrigger(const QKeyEvent *event)
{
    // Qt reports the Control key as Meta on macOS, where Cmd+Space belongs to the system.
    return event->key() == Qt::Key_Space && (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))
           && !(event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier));
}

bool continuesAName(const QString &typed)
{
    if (typed.size() != 1)
        return false;
    const QChar c = typed[0];
    return c.isLetterOrNumber() || c == '_' || c == '$' || c == '.' || c == '`';
}

bool isModifierKey(int key)
{
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Meta || key == Qt::Key_Alt
           || key == Qt::Key_AltGr || key == Qt::Key_CapsLock;
}

} // namespace

SqlCompleter::SqlCompleter(CodeEditor *editor, WorkspaceContext *ctx)
    : QObject(editor), m_editor(editor), m_ctx(ctx), m_cache(SchemaCache::of(ctx)), m_popup(new CompletionPopup(editor))
{
    connect(m_popup, &CompletionPopup::clicked, this, &SqlCompleter::accept);
    // The popup is a child of the window, not of the editor, so it would outlive a closed tab.
    connect(this, &QObject::destroyed, m_popup, &QObject::deleteLater);
    connect(m_cache, &SchemaCache::changed, this, [this] {
        if (m_waiting && m_editor->hasFocus())
            refresh(m_trigger);
    });
    // Anything that moves the cursor or the text other than typing makes the list stale.
    connect(m_editor, &QPlainTextEdit::cursorPositionChanged, this, &SqlCompleter::closeUnlessTyping);
    connect(m_editor, &QPlainTextEdit::textChanged, this, &SqlCompleter::closeUnlessTyping);
    connect(m_editor->verticalScrollBar(), &QScrollBar::valueChanged, this, &SqlCompleter::closeUnlessTyping);
    connect(m_editor->horizontalScrollBar(), &QScrollBar::valueChanged, this, &SqlCompleter::closeUnlessTyping);
}

bool SqlCompleter::isOpen() const
{
    return m_popup && m_popup->isVisible();
}

bool SqlCompleter::keyPressed(QKeyEvent *event)
{
    if (!AppSettings::completionEnabled()) {
        close();
        return false;
    }
    if (isManualTrigger(event)) {
        refresh(SqlCompletion::Trigger::Manual);
        return true;
    }
    if (isOpen()) {
        switch (popupKey(event)) {
        case PopupKey::Up: m_popup->moveSelection(-1); return true;
        case PopupKey::Down: m_popup->moveSelection(1); return true;
        case PopupKey::PageUp: m_popup->moveSelection(-CompletionPopup::kMaxVisibleRows); return true;
        case PopupKey::PageDown: m_popup->moveSelection(CompletionPopup::kMaxVisibleRows); return true;
        case PopupKey::Accept: {
            const SqlCompletion::Candidate *candidate = m_popup->current();
            if (!candidate)
                return true;
            // The word was already whole ("from" with FROM selected): Enter still breaks the line.
            const bool whole = event->key() != Qt::Key_Tab && candidate->insertText.compare(m_typed, Qt::CaseInsensitive) == 0;
            accept(*candidate);
            if (!whole)
                return true;
            break;
        }
        case PopupKey::Close: close(); return true;
        case PopupKey::None: break;
        }
    }
    m_inKey = true;
    return false;
}

void SqlCompleter::keyHandled(QKeyEvent *event)
{
    m_inKey = false;
    if (isModifierKey(event->key()) || !AppSettings::completionEnabled())
        return;
    const bool erased = event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete;
    const bool shortcut = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if (!shortcut && continuesAName(event->text()))
        refresh(isOpen() ? m_trigger : SqlCompletion::Trigger::Typing);
    else if (erased && isOpen())
        refresh(m_trigger);
    else
        close();
}

void SqlCompleter::close()
{
    m_waiting = false;
    if (m_popup)
        m_popup->hide();
}

void SqlCompleter::closeUnlessTyping()
{
    if (!m_inKey)
        close();
}

void SqlCompleter::refresh(SqlCompletion::Trigger trigger)
{
    const QTextCursor cursor = m_editor->textCursor();
    if (cursor.hasSelection()) {
        close();
        return;
    }
    const QString database = m_ctx->database();
    m_cache->ensure(database);
    m_completion = SqlCompletion::complete(m_editor->toPlainText(), cursor.position(), m_cache->snapshot(), database, trigger);
    for (const QString &missing : m_completion.missingDatabases)
        m_cache->ensure(missing);
    m_trigger = trigger;
    m_waiting = true;

    const QList<SqlCompletion::Candidate> &candidates = m_completion.candidates;
    m_typed = m_editor->toPlainText().mid(m_completion.replaceStart, m_completion.replaceEnd - m_completion.replaceStart);
    // Offering only what is already typed would just get in the way of Enter.
    if (candidates.isEmpty()
        || (candidates.size() == 1 && candidates.first().insertText.compare(m_typed, Qt::CaseInsensitive) == 0)) {
        m_popup->hide();
        return;
    }
    QTextCursor start = cursor;
    start.setPosition(m_completion.replaceStart);
    const QRect local = m_editor->cursorRect(start);
    m_popup->showCandidates(candidates, QRect(m_editor->viewport()->mapToGlobal(local.topLeft()), local.size()));
}

void SqlCompleter::accept(const SqlCompletion::Candidate &candidate)
{
    // Copied first: closing and editing below can replace the list the reference points into.
    const QString insert = candidate.insertText;
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(m_completion.replaceStart);
    cursor.setPosition(m_completion.replaceEnd, QTextCursor::KeepAnchor);
    close();
    cursor.insertText(insert);
    m_editor->setTextCursor(cursor);
}
