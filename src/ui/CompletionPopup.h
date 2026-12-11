#pragma once

#include "core/SqlCompletion.h"

#include <QFrame>

class QListView;

// The candidate list under the text cursor. A plain child of the editor's window, never a
// window of its own: keyboard focus, input methods and shortcuts all stay with the editor,
// which forwards the keys that drive the list.
class CompletionPopup : public QFrame {
    Q_OBJECT
public:
    static constexpr int kMaxVisibleRows = 8;

    explicit CompletionPopup(QWidget *editor);

    // anchor: the text being completed, in global coordinates. The list opens below it,
    // or above when there is no room.
    void showCandidates(const QList<SqlCompletion::Candidate> &candidates, const QRect &anchor);
    int count() const;
    int currentRow() const;
    const SqlCompletion::Candidate *current() const;
    void moveSelection(int rows);  // clamps at both ends

signals:
    void clicked(const SqlCompletion::Candidate &candidate);

private:
    class Model;
    QWidget *m_editor;
    QListView *m_view;
    Model *m_model;
};
