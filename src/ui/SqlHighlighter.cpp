#include "ui/SqlHighlighter.h"

#include "core/SqlText.h"
#include "ui/Theme.h"

namespace {
enum BlockState { Normal = 0, InBlockComment = 1 };
}

SqlHighlighter::SqlHighlighter(QTextDocument *document) : QSyntaxHighlighter(document)
{
    connect(&Theme::instance(), &Theme::changed, this, &QSyntaxHighlighter::rehighlight);
}

void SqlHighlighter::setEnabled(bool enabled)
{
    m_enabled = enabled;
    rehighlight();
}

void SqlHighlighter::highlightBlock(const QString &text)
{
    setCurrentBlockState(Normal);
    if (!m_enabled)
        return;
    const ThemeTokens &t = Theme::instance().tokens();
    QTextCharFormat keyword, string, number, comment;
    keyword.setForeground(t.sqlKeyword);
    keyword.setFontWeight(QFont::DemiBold);
    string.setForeground(t.sqlString);
    number.setForeground(t.sqlNumber);
    comment.setForeground(t.sqlNumber);
    comment.setFontItalic(true);

    const int n = text.size();
    int i = 0;
    if (previousBlockState() == InBlockComment) {
        const int close = text.indexOf(QLatin1String("*/"));
        if (close < 0) {
            setFormat(0, n, comment);
            setCurrentBlockState(InBlockComment);
            return;
        }
        setFormat(0, close + 2, comment);
        i = close + 2;
    }
    while (i < n) {
        const QChar c = text[i];
        if (c == '\'' || c == '"') {
            int j = i + 1;
            while (j < n && text[j] != c)
                j += text[j] == '\\' ? 2 : 1;
            setFormat(i, qMin(j + 1, n) - i, string);
            i = j + 1;
        } else if (c == '`') {
            const int j = text.indexOf('`', i + 1);
            i = j < 0 ? n : j + 1;
        } else if (c == '#' || (c == '-' && i + 1 < n && text[i + 1] == '-')) {
            setFormat(i, n - i, comment);
            return;
        } else if (c == '/' && i + 1 < n && text[i + 1] == '*') {
            const int close = text.indexOf(QLatin1String("*/"), i + 2);
            if (close < 0) {
                setFormat(i, n - i, comment);
                setCurrentBlockState(InBlockComment);
                return;
            }
            setFormat(i, close + 2 - i, comment);
            i = close + 2;
        } else if (c.isDigit() && (i == 0 || !text[i - 1].isLetter())) {
            int j = i;
            while (j < n && (text[j].isDigit() || text[j] == '.'))
                ++j;
            setFormat(i, j - i, number);
            i = j;
        } else if (c.isLetter() || c == '_') {
            int j = i;
            while (j < n && (text[j].isLetterOrNumber() || text[j] == '_'))
                ++j;
            const QString word = text.mid(i, j - i);
            int after = j;
            while (after < n && text[after].isSpace())
                ++after;
            if (SqlText::isKeyword(word) || (SqlText::isFunction(word) && after < n && text[after] == '('))
                setFormat(i, j - i, keyword);
            i = j;
        } else {
            ++i;
        }
    }
}
