#pragma once

#include <QSyntaxHighlighter>

// SPEC §1.1 SQL colors (sqlKeyword / sqlString / sqlNumber). Follows theme switches.
class SqlHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit SqlHighlighter(QTextDocument *document);
    void setEnabled(bool enabled);

protected:
    void highlightBlock(const QString &text) override;

private:
    bool m_enabled = true;
};
