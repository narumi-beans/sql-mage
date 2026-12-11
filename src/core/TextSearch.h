#pragma once

#include <QList>
#include <QRegularExpression>
#include <QString>

// Find and replace over plain text. Offsets are UTF-16 code units, like QTextCursor positions.
namespace TextSearch {

struct Options {
    bool matchCase = false;
    bool wholeWord = false;  // neighbours may not be letters, digits or '_' (Unicode-aware)
    bool regex = false;      // ^ and $ match at line breaks
};

struct Range {
    int start = 0;
    int length = 0;  // 0 for an empty regex match such as ^

    bool operator==(const Range &other) const { return start == other.start && length == other.length; }
};

class Query {
public:
    Query() = default;
    Query(const QString &pattern, Options options);

    bool isEmpty() const { return m_empty; }  // no pattern: matches nothing
    bool isValid() const { return m_error.isEmpty(); }
    QString error() const { return m_error; }  // the regex error, in English as PCRE reports it

    QList<Range> findAll(const QString &text) const;
    // What one match is replaced by. With regex on, $1 / ${1} / \1 insert capture groups,
    // $$ a dollar sign, and \n \t \\ a newline, a tab and a backslash.
    QString replacement(const QString &text, Range match, const QString &with) const;
    QString replaceAll(const QString &text, const QString &with, int *count = nullptr) const;

private:
    QString expand(const QString &with, const QRegularExpressionMatch &match) const;

    QRegularExpression m_re;
    QString m_error;
    bool m_empty = true;
    bool m_regex = false;
};

} // namespace TextSearch
