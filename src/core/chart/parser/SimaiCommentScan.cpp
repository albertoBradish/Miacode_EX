#include "core/chart/parser/SimaiCommentScan.h"

namespace miacode::simai {

int commentMarkerLengthAt(QStringView text, int index)
{
    if (index < 0 || index >= text.size() || text.at(index) != u'|') return 0;
    if (index + 1 < text.size() && text.at(index + 1) == u'|') return 2;

    // Match the parser's recovery boundaries even for an unfinished hand track.
    for (int i = index - 1; i >= 0; --i) {
        const QChar ch = text.at(i);
        if (ch == u'[') return i > 0 && text.at(i - 1) == u'~' ? 0 : 1;
        if (ch == u']' || ch == u',' || ch == u'/' || ch == u'`' || ch == u'\n' || ch == u'\r')
            break;
    }
    return 1;
}

int lineCommentStart(QStringView line)
{
    for (int i = line.indexOf(u'|'); i >= 0; i = line.indexOf(u'|', i + 1)) {
        if (commentMarkerLengthAt(line, i)) return i;
    }
    return -1;
}

namespace {

int lineStartForPosition(const QString& text, int position)
{
    const int previousNewline = position > 0
        ? text.lastIndexOf(QLatin1Char('\n'), position - 1)
        : -1;
    return previousNewline + 1;
}

}  // namespace

int commentStartForPosition(const QString& text, int position)
{
    const int bounded = qBound(0, position, text.size());
    const int start = lineStartForPosition(text, bounded);
    const int marker = lineCommentStart(QStringView(text).mid(start, bounded - start));
    return marker < 0 ? -1 : start + marker;
}

int previousChartComma(const QString& text, int position)
{
    int index = qBound(0, position, text.size()) - 1;
    while (index >= 0) {
        index = text.lastIndexOf(QLatin1Char(','), index);
        if (index < 0) {
            return -1;
        }
        const int commentStart = commentStartForPosition(text, index);
        if (commentStart < 0) {
            return index;
        }
        // Everything from the marker on is prose; resume before it.
        index = commentStart - 1;
    }
    return -1;
}

int nextChartComma(const QString& text, int position)
{
    int index = qBound(0, position, text.size());
    while (index < text.size()) {
        index = text.indexOf(QLatin1Char(','), index);
        if (index < 0) {
            return -1;
        }
        if (commentStartForPosition(text, index) < 0) {
            return index;
        }
        const int newline = text.indexOf(QLatin1Char('\n'), index);
        if (newline < 0) {
            return -1;
        }
        index = newline + 1;
    }
    return -1;
}

QVector<ChartContentSpan> chartContentSpans(const QString& text, int start, int end)
{
    QVector<ChartContentSpan> spans;
    const int limit = qBound(0, end, text.size());
    int spanStart = qBound(0, start, limit);
    const int precedingComment = commentStartForPosition(text, spanStart);
    int index = precedingComment >= 0 ? precedingComment : spanStart;
    while (index < limit) {
        if (text.at(index) != u'|' || !commentMarkerLengthAt(text, index)) {
            ++index;
            continue;
        }
        if (index > spanStart) {
            spans.append(ChartContentSpan{spanStart, index});
        }
        const int newline = text.indexOf(QLatin1Char('\n'), index + 1);
        index = (newline < 0 || newline >= limit) ? limit : newline;
        spanStart = index;
    }
    if (spanStart < limit) {
        spans.append(ChartContentSpan{spanStart, limit});
    }
    return spans;
}

}  // namespace miacode::simai
