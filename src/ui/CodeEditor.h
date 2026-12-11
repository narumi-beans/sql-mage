#pragma once

#include "core/TextSearch.h"

#include <QPlainTextEdit>

class SqlCompleter;
class SqlHighlighter;

// SPEC §6.7 sqlEditor: line-number gutter, mono 12.5px, 21px lines, tab = 4 spaces.
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    static constexpr int kLineHeight = 21;
    static constexpr int kIndent = 4;

    explicit CodeEditor(QWidget *parent = nullptr);

    // Replaces the text as a fresh document (clears undo history).
    void setSql(const QString &sql);
    // Replaces the selection (or the whole text without one) as a single undo step.
    void replaceSelectionOrAll(const QString &text);

    // Completion stays off until a completer is attached. The editor does not own it.
    void setCompleter(SqlCompleter *completer);
    // Marks every find match, and the current one (-1: none) more strongly.
    void setSearchMatches(const QList<TextSearch::Range> &matches, int current);

    int gutterWidth() const;
    void paintGutter(QPaintEvent *event);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool event(QEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void applySettings();
    void updateGutterWidth();
    void updateGutter(const QRect &rect, int dy);
    void updateExtraSelections();

    QWidget *m_gutter;
    SqlHighlighter *m_highlighter;
    SqlCompleter *m_completer = nullptr;
    bool m_highlightLine = true;
    QList<QTextEdit::ExtraSelection> m_matchSelections;
};
