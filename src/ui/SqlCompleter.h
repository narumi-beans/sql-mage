#pragma once

#include "core/SqlCompletion.h"

#include <QObject>
#include <QPointer>

class CodeEditor;
class CompletionPopup;
class QKeyEvent;
class SchemaCache;
class WorkspaceContext;

// Drives completion for one editor: asks SqlCompletion for candidates as the user types,
// shows them in a CompletionPopup and inserts the chosen one.
class SqlCompleter : public QObject {
    Q_OBJECT
public:
    SqlCompleter(CodeEditor *editor, WorkspaceContext *ctx);

    bool isOpen() const;
    // The editor calls these around its own key handling. keyPressed returns true when
    // the key belonged to the popup and the editor must not act on it.
    bool keyPressed(QKeyEvent *event);
    void keyHandled(QKeyEvent *event);
    // Closes the popup and stops waiting for a schema that is still loading.
    void close();

private:
    void refresh(SqlCompletion::Trigger trigger);
    void accept(const SqlCompletion::Candidate &candidate);
    void closeUnlessTyping();

    CodeEditor *m_editor;
    WorkspaceContext *m_ctx;
    SchemaCache *m_cache;
    QPointer<CompletionPopup> m_popup;  // owned by the window it floats in
    SqlCompletion::Completion m_completion;
    QString m_typed;  // the text m_completion would replace
    SqlCompletion::Trigger m_trigger = SqlCompletion::Trigger::Typing;
    bool m_inKey = false;    // between keyPressed and keyHandled: edits are the user's typing
    bool m_waiting = false;  // a request was made; repeat it when more of the schema arrives
};
