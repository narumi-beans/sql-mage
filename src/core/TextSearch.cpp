#include "core/TextSearch.h"

namespace TextSearch {

Query::Query(const QString &pattern, Options options) : m_empty(pattern.isEmpty()), m_regex(options.regex)
{
    if (m_empty)
        return;
    QString source = options.regex ? pattern : QRegularExpression::escape(pattern);
    if (options.wholeWord)
        source = QStringLiteral("(?<![\\p{L}\\p{N}_])(?:%1)(?![\\p{L}\\p{N}_])").arg(source);
    QRegularExpression::PatternOptions flags =
        QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::MultilineOption;
    if (!options.matchCase)
        flags |= QRegularExpression::CaseInsensitiveOption;
    m_re = QRegularExpression(source, flags);
    if (!m_re.isValid())
        m_error = m_re.errorString();
}

QList<Range> Query::findAll(const QString &text) const
{
    QList<Range> out;
    if (m_empty || !isValid())
        return out;
    QRegularExpressionMatchIterator it = m_re.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out << Range{int(m.capturedStart()), int(m.capturedLength())};
    }
    return out;
}

QString Query::replacement(const QString &text, Range match, const QString &with) const
{
    if (!m_regex || m_empty || !isValid())
        return with;
    const QRegularExpressionMatch m =
        m_re.match(text, match.start, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
    return m.hasMatch() ? expand(with, m) : with;
}

QString Query::replaceAll(const QString &text, const QString &with, int *count) const
{
    int n = 0;
    QString out;
    int last = 0;
    if (!m_empty && isValid()) {
        QRegularExpressionMatchIterator it = m_re.globalMatch(text);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += QStringView(text).mid(last, m.capturedStart() - last);
            out += m_regex ? expand(with, m) : with;
            last = int(m.capturedEnd());
            ++n;
        }
    }
    out += QStringView(text).mid(last);
    if (count)
        *count = n;
    return out;
}

QString Query::expand(const QString &with, const QRegularExpressionMatch &match) const
{
    QString out;
    const int n = int(with.size());
    for (int i = 0; i < n; ++i) {
        const QChar c = with[i];
        const QChar next = i + 1 < n ? with[i + 1] : QChar();
        if ((c == '$' || c == '\\') && next.isDigit()) {
            // Two digits only when that group exists, so "$10" with one group is group 1 then "0".
            int group = next.digitValue();
            int used = 1;
            if (i + 2 < n && with[i + 2].isDigit() && group * 10 + with[i + 2].digitValue() <= match.lastCapturedIndex()) {
                group = group * 10 + with[i + 2].digitValue();
                used = 2;
            }
            out += match.captured(group);
            i += used;
        } else if (c == '$' && next == '{') {
            const int close = int(with.indexOf('}', i + 2));
            bool ok = false;
            const int group = close < 0 ? -1 : with.mid(i + 2, close - i - 2).toInt(&ok);
            if (!ok) {
                out += c;
                continue;
            }
            out += match.captured(group);
            i = close;
        } else if (c == '$' && next == '$') {
            out += '$';
            ++i;
        } else if (c == '\\' && (next == 'n' || next == 't' || next == '\\')) {
            out += next == 'n' ? QChar('\n') : next == 't' ? QChar('\t') : QChar('\\');
            ++i;
        } else {
            out += c;
        }
    }
    return out;
}

} // namespace TextSearch
