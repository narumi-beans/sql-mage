#pragma once

#include "core/TextSearch.h"

#include <QFrame>

class CodeEditor;
class QLabel;
class QLineEdit;
class QPushButton;
class QShortcut;
class QToolButton;

// Find and replace for one CodeEditor: a slim bar above the editor, not a dialog.
// The current match is the editor's selection, so the bar keeps no cursor of its own.
class FindBar : public QFrame {
    Q_OBJECT
public:
    explicit FindBar(CodeEditor *editor, QWidget *parent = nullptr);

    // Shows the bar with the selection (or the word under the cursor) as the pattern.
    void open(bool withReplace);
    void close();  // hides, clears the highlights and returns focus to the editor
    void findNext();
    void findPrevious();
    void replaceCurrent();
    void replaceAll();  // one undo step

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void search();
    void searchFromOrigin();
    void showState();
    int currentMatch() const;
    void select(int index);
    void setReplaceVisible(bool visible);
    TextSearch::Options options() const;

    CodeEditor *m_editor;
    QToolButton *m_expandButton;
    QLineEdit *m_findEdit;
    QLineEdit *m_replaceEdit;
    QLabel *m_countLabel;
    QToolButton *m_caseButton;
    QToolButton *m_wordButton;
    QToolButton *m_regexButton;
    QPushButton *m_replaceButton;
    QPushButton *m_replaceAllButton;
    QShortcut *m_editorEscape;

    TextSearch::Query m_query;
    QList<TextSearch::Range> m_matches;
    int m_origin = 0;     // where an edited pattern starts looking from
    QString m_notice;     // result of the last replace-all, shown until the next search action
    bool m_replacingAll = false;
};
