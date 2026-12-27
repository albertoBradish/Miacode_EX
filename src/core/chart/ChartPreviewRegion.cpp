#include "core/chart/ChartPreviewRegion.h"

#include "core/chart/IntroConfig.h"
#include "core/chart/document/SimaiDocument.h"
#include "core/chart/model/TimelineMarkerOffset.h"
#include "core/chart/parser/SimaiParser.h"
#include "core/chart/parser/SimaiCommentScan.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <algorithm>
#include <cmath>

namespace miacode::chart_preview {
namespace {

QString dropKey(const char* property, int difficultyId)
{
    return QStringLiteral("miacode_drop_%1_%2").arg(QString::fromLatin1(property)).arg(difficultyId);
}

QString extraValue(const SimaiDocument& document, const QString& key)
{
    for (auto it = document.extraFields.crbegin(); it != document.extraFields.crend(); ++it) {
        if (it->key.compare(key, Qt::CaseInsensitive) == 0) return it->value.trimmed();
    }
    return {};
}

double number(const SimaiDocument& document, const QString& key, double fallback = -1.0)
{
    bool ok = false;
    const double value = extraValue(document, key).toDouble(&ok);
    return ok && std::isfinite(value) ? value : fallback;
}

bool fitsMedia(MediaRange range, double mediaDuration)
{
    return range.isValid() && (!std::isfinite(mediaDuration) || mediaDuration <= 0.0
        || range.endSeconds <= mediaDuration + 0.001);
}

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

MediaRange previewWindow(MediaRange range, double mediaDuration)
{
    if (std::isfinite(mediaDuration) && mediaDuration > 0.0) {
        range.startSeconds = std::min(range.startSeconds, mediaDuration);
        range.endSeconds = std::min(range.endSeconds, mediaDuration);
    }
    return range;
}

} // namespace

MediaRange demoWindow(const SimaiDocument& document, double mediaDuration)
{
    const double start = number(document, QStringLiteral("demo_seek"));
    const double length = number(document, QStringLiteral("demo_len"));
    if (start < 0.0 || length <= 0.0 || !std::isfinite(start + length)) return {};
    return previewWindow({start, start + length}, mediaDuration);
}

bool writeDemoWindow(SimaiDocument& document, MediaRange range)
{
    if (!range.isValid()) return false;
    document.extraFields.removeIf([](const SimaiRawField& field) {
        const QString key = field.key.toLower();
        return key == QLatin1String("demo_seek") || key == QLatin1String("demo_len")
            || key == QLatin1String("miacode_demo_source");
    });
    document.extraFields.append({QStringLiteral("demo_seek"), QString::number(range.startSeconds, 'g', 15)});
    document.extraFields.append({QStringLiteral("demo_len"), QString::number(range.endSeconds - range.startSeconds, 'g', 15)});
    return true;
}

bool MediaRange::isValid() const
{
    return std::isfinite(startSeconds) && std::isfinite(endSeconds)
        && startSeconds >= 0.0 && endSeconds > startSeconds;
}

double toMediaSeconds(double chartSeconds, double firstSeconds)
{
    return chartSeconds + firstSeconds;
}

double toChartSeconds(double mediaSeconds, double firstSeconds)
{
    return mediaSeconds - firstSeconds;
}

QString dropChartFingerprint(const SimaiDocument& document, int difficultyId)
{
    const auto* difficulty = document.difficulty(difficultyId);
    if (difficulty == nullptr) return {};
    const auto timing = simai::buildTimingMetadata(document);
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    QString logicalChart = difficulty->chart;
    logicalChart.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    stream << logicalChart << timeline::offset::parsedFirstSeconds(document.first)
        << timing.wholeTimeSignatureText << timing.wholeTimeSignatureNumerator
        << timing.wholeTimeSignatureDenominator << timing.wholeTimeSignatureValid
        << SimaiParser::allowNegativeHsEnabled();
    return sha256(bytes);
}

QString combineDropFingerprints(const QString& chartFingerprint, const QString& audioFingerprint)
{
    if (chartFingerprint.isEmpty() || audioFingerprint.isEmpty()) return {};
    return sha256(QStringLiteral("%1|%2|%3").arg(kDropAlgorithmVersion)
        .arg(audioFingerprint, chartFingerprint).toUtf8());
}

QString dropInputFingerprint(const SimaiDocument& document, int difficultyId, const QString& audioFingerprint)
{
    return combineDropFingerprints(dropChartFingerprint(document, difficultyId), audioFingerprint);
}

std::optional<DropSelection> storedDropSelection(const SimaiDocument& document, int difficultyId)
{
    if (document.difficulty(difficultyId) == nullptr) return {};
    const MediaRange range{number(document, dropKey("start", difficultyId)),
        number(document, dropKey("end", difficultyId))};
    if (!range.isValid()) return {};
    const QString source = extraValue(document, dropKey("source", difficultyId));
    const QString fingerprint = extraValue(document, dropKey("fingerprint", difficultyId));
    if (source == QLatin1String("manual") || (source.isEmpty() && fingerprint.isEmpty()
        && extraValue(document, dropKey("version", difficultyId)).isEmpty()))
        return DropSelection{range, DropSource::Manual, fingerprint};
    if (source == QLatin1String("auto") && !fingerprint.isEmpty()
        && number(document, dropKey("version", difficultyId)) == kDropAlgorithmVersion) {
        return DropSelection{range, DropSource::Auto, fingerprint};
    }
    return {};
}

bool hasManualDropMarker(const SimaiDocument& document, int difficultyId)
{
    const QString source = extraValue(document, dropKey("source", difficultyId));
    return document.difficulty(difficultyId) != nullptr
        && (source == QLatin1String("manual") || source == QLatin1String("disabled"));
}

std::optional<DropSelection> readDropSelection(const SimaiDocument& document, int difficultyId,
    const QString& currentFingerprint, double mediaDuration)
{
    const auto selection = storedDropSelection(document, difficultyId);
    if (!selection || !fitsMedia(selection->range, mediaDuration)) return {};
    if (selection->source == DropSource::Auto && selection->inputFingerprint != currentFingerprint) return {};
    return selection;
}

bool writeDropSelection(SimaiDocument& document, int difficultyId, std::optional<DropSelection> selection)
{
    if (document.difficulty(difficultyId) == nullptr || (selection && (!selection->range.isValid()
        || (selection->source == DropSource::Auto && selection->inputFingerprint.isEmpty())))) return false;

    const auto existing = storedDropSelection(document, difficultyId);
    if (selection && existing == selection) return false;
    if (!selection && extraValue(document, dropKey("source", difficultyId)) == QLatin1String("disabled")) return false;
    const QString start = dropKey("start", difficultyId);
    const QString end = dropKey("end", difficultyId);
    const QString source = dropKey("source", difficultyId);
    const QString version = dropKey("version", difficultyId);
    const QString fingerprint = dropKey("fingerprint", difficultyId);
    document.extraFields.removeIf([&](const SimaiRawField& field) {
        const QString key = field.key.toLower();
        return key == start || key == end || key == source || key == version || key == fingerprint;
    });
    if (!selection) {
        // Clearing is a manual decision too; automatic analysis must not
        // silently recreate the region when the document is opened again.
        document.extraFields.append({source, QStringLiteral("disabled")});
        return true;
    }

    document.extraFields.append({start, QString::number(selection->range.startSeconds, 'g', 17)});
    document.extraFields.append({end, QString::number(selection->range.endSeconds, 'g', 17)});
    document.extraFields.append({source, selection->source == DropSource::Manual
        ? QStringLiteral("manual") : QStringLiteral("auto")});
    document.extraFields.append({version, QString::number(kDropAlgorithmVersion)});
    if (!selection->inputFingerprint.isEmpty()) document.extraFields.append({fingerprint, selection->inputFingerprint});
    return true;
}

DropRegions readDropRegions(const SimaiDocument& document, int difficultyId,
    const SimaiChartGrid* parsedGrid)
{
    DropRegions result;
    const auto* difficulty = document.difficulty(difficultyId);
    if (!difficulty) return result;
    bool valid = false;
    const double first = timeline::offset::parsedFirstSeconds(document.first, &valid);
    if (parsedGrid || difficulty->chart.contains(QStringLiteral("Drop"), Qt::CaseInsensitive)) {
        const auto local = parsedGrid ? SimaiChartGrid{}
            : SimaiParser::parseGrid(difficulty->chart, simai::buildTimingMetadata(document));
        const auto& grid = parsedGrid ? *parsedGrid : local;
        result.annotated = !grid.boundaries.isEmpty();
        result.malformed = result.annotated && (!grid.valid || !valid);
        if (!result.malformed) {
            using Marker = SimaiChartGrid::DropMarker;
            std::optional<double> pairStart;
            std::optional<double> legacyStart;
            for (const auto& boundary : grid.boundaries) {
                const double time = toMediaSeconds(boundary.second, first);
                // Explicit legacy markers never consume a pending bare Drop.
                const bool paired = boundary.marker == Marker::Pair;
                auto& start = paired ? pairStart : legacyStart;
                if (paired ? !start : boundary.marker == Marker::Start) {
                    if (start) result.malformed = true;
                    start = time;
                } else if (start) {
                    // A negative &first can put the first chart cell before media zero.
                    const MediaRange range{std::max(0.0, *start), time};
                    if (range.isValid()) result.ranges.append(range);
                    else result.malformed = true;
                    start.reset();
                } else {
                    result.malformed = true;
                }
            }
            if (pairStart || legacyStart) result.malformed = true;
            // The two notations can overlap. Keep their union ordered for the
            // binary-search consumers, leaving adjacent pairs independent.
            if (result.ranges.size() > 1) {
                std::sort(result.ranges.begin(), result.ranges.end(), [](const auto& a, const auto& b) {
                    return a.startSeconds < b.startSeconds;
                });
                qsizetype used = 0;
                for (const auto range : result.ranges) {
                    if (used && range.startSeconds < result.ranges[used - 1].endSeconds)
                        result.ranges[used - 1].endSeconds = std::max(result.ranges[used - 1].endSeconds, range.endSeconds);
                    else result.ranges[used++] = range;
                }
                result.ranges.resize(used);
            }
        }
    }
    return result;
}

namespace {
struct Span { int begin, end; };

std::optional<Span> selectedContent(const QString& chart, int anchor, int position)
{
    int left = std::min(anchor, position), right = std::max(anchor, position);
    if (left < 0 || right > chart.size() || left == right) return {};
    const auto spans = simai::chartContentSpans(chart, left, right);
    left = right;
    for (const auto& span : spans) {
        const auto content = QStringView(chart).mid(span.start, span.end - span.start).trimmed();
        if (content.isEmpty()) continue;
        const int start = int(content.data() - chart.constData());
        left = std::min(left, start);
        right = start + int(content.size());
    }
    if (left == right) return {};
    return Span{left, right};
}

int afterTrailingComment(const QString& chart, int to)
{
    // Keep a trailing comment on its original line.
    int tail = to;
    while (tail < chart.size() && chart[tail] != u'\n' && chart[tail].isSpace()) ++tail;
    if (tail < chart.size() && chart[tail] == u'|') {
        const int lineEnd = chart.indexOf(u'\n', tail);
        to = lineEnd < 0 ? int(chart.size()) : lineEnd;
        if (to > 0 && chart[to - 1] == u'\r') --to;
    }
    return to;
}

DropEdit markSpans(const QString& chart, const QVector<Span>& spans, const QString& marker)
{
    const auto newline = chart.contains(QStringLiteral("\r\n")) ? QStringLiteral("\r\n") : QStringLiteral("\n");
    QString text;
    int from = -1;
    int to = -1;
    for (const auto span : spans) {
        int begin = span.begin;
        while (begin > 0 && chart[begin - 1] != u'\n' && chart[begin - 1].isSpace()) --begin;
        if (from < 0) from = begin;
        else text += chart.mid(to, begin - to);
        to = afterTrailingComment(chart, span.end);
        if (begin && chart[begin - 1] != u'\n') text += newline;
        text += marker + newline + chart.mid(begin, to - begin)
            + newline + marker;
        if (to < chart.size() && chart[to] != u'\n' && chart[to] != u'\r') text += newline;
    }
    return DropEdit{from, to, text};
}
} // namespace

std::optional<DropEdit> planDropEdit(const QString& chart, const SimaiChartGrid& grid,
    const DropRegions& existing, double first, double duration, int anchor, int position,
    std::optional<MediaRange> recommendation)
{
    if (!grid.valid || grid.cells.isEmpty() || (recommendation && (!recommendation->isValid() || existing.malformed)))
        return {};
    int left = 0, right = 0;
    if (!recommendation) {
        const auto content = selectedContent(chart, anchor, position);
        if (!content) return {};
        left = content->begin;
        right = content->end;
    }
    QVector<Span> spans;
    bool extending = false;
    bool insidePair = false;
    qsizetype marker = 0;
    qsizetype occupied = 0;
    for (const auto& cell : grid.cells) {
        if (!recommendation && cell.begin >= right) break;
        int begin = cell.begin;
        while (marker < grid.boundaries.size() && grid.boundaries[marker].position < cell.end) {
            const auto& boundary = grid.boundaries[marker++];
            if (boundary.marker == SimaiChartGrid::DropMarker::Pair) insidePair = !insidePair;
            // A timing directive may precede a marker at the same comma.
            // Keep the original boundary outside the inserted pair.
            if (boundary.position >= begin)
                begin = int(chart.indexOf(u'\n', boundary.position)) + 1;
            extending = false;
        }
        const double start = first + cell.second;
        const double end = first + cell.nextSecond;
        if (recommendation) {
            const double center = (start + end) * 0.5;
            if (center < recommendation->startSeconds || center >= recommendation->endSeconds
                || !fitsMedia({start, end}, duration)) continue;
        } else if (cell.end <= left || cell.begin >= right) {
            continue;
        }
        if (begin < 0 || begin >= cell.end || cell.end > chart.size()
            || !std::isfinite(start) || !std::isfinite(end) || !(end > start)) return {};
        while (occupied < existing.ranges.size() && existing.ranges[occupied].endSeconds <= start) ++occupied;
        const bool covered = occupied < existing.ranges.size() && existing.ranges[occupied].startSeconds < end;
        // Adding two bare markers inside a pair (including an orphan opener)
        // would silently change its partner. Only fill uncovered whole cells.
        if (insidePair || covered) {
            if (recommendation) return {};
            extending = false;
            continue;
        }
        if (extending) spans.last().end = cell.end;
        else spans.append({begin, cell.end});
        extending = true;
    }
    if (spans.isEmpty()) return {};
    return markSpans(chart, spans, QStringLiteral("||Drop"));
}

namespace {
DropEdit timelineMarker(const QString& text, const QString& marker, int begin, int finish)
{
    if (begin != finish) return markSpans(text, {{begin, finish}}, marker);
    const auto newline = text.contains(QStringLiteral("\r\n")) ? QStringLiteral("\r\n") : QStringLiteral("\n");
    QString insertion;
    if (begin > 0 && text[begin - 1] != u'\n') insertion += newline;
    insertion += marker;
    if (begin < text.size() && text[begin] != u'\r' && text[begin] != u'\n') insertion += newline;
    return DropEdit{begin, begin, insertion};
}

std::optional<DropEdit> timelineVig(const QString& text, const QVector<SimaiChartGrid::Boundary>& boundaries,
    double start, double end, int begin, int finish)
{
    using Kind = SimaiChartGrid::DropMarker;
    const bool single = begin == finish;
    bool paired = false;
    bool explicitOpen = false;
    for (const auto& edge : boundaries) {
        if (single) {
            // Inserting one marker before a later bare marker would re-pair it.
            if (edge.second == start || (edge.marker == Kind::Pair && edge.second > start)) return {};
            if (edge.second > start) continue;
            if (paired && edge.marker != Kind::Pair) return {};
        } else if (edge.second > start) {
            if (edge.second < end) return {};
            break;
        }
        if (edge.marker == Kind::Pair) paired = !paired;
        else explicitOpen = edge.marker == Kind::Start;
        if (!single && edge.position >= begin) begin = int(text.indexOf(u'\n', edge.position)) + 1;
    }
    if (explicitOpen || (!single && paired)) return {};
    if (!single && (begin < 0 || begin >= finish)) return {};
    return timelineMarker(text, QStringLiteral("||Vig"), begin, finish);
}
} // namespace

TimelineActions planTimelineActions(const SimaiDocument& document, int difficultyId,
    double clickSecond, int anchor, int position)
{
    TimelineActions result;
    const auto* difficulty = document.difficulty(difficultyId);
    bool valid = false;
    const double first = timeline::offset::parsedFirstSeconds(document.first, &valid);
    if (!difficulty || !valid || !std::isfinite(clickSecond)) return result;
    const auto& text = difficulty->chart;
    const double oldLength = number(document, QStringLiteral("demo_len"));
    const double length = oldLength > 0 ? oldLength : intro::kPvPreviewHoldSeconds;
    if (clickSecond >= 0) result.demo = {clickSecond, clickSecond + length};
    const auto grid = SimaiParser::parseGrid(text, simai::buildTimingMetadata(document));
    if (!grid.valid) return result;
    if (grid.cells.isEmpty()) {
        result.markerSecond = first;
        result.drop = timelineMarker(text, QStringLiteral("||Drop"), 0, 0);
        return result;
    }

    double start = 0, end = 0;
    int begin = 0, finish = 0;
    const auto content = selectedContent(text, anchor, position);
    if (content) {
        for (const auto& cell : grid.cells) {
            if (cell.begin >= content->end) break;
            if (cell.end <= content->begin) continue;
            if (!finish) {
                start = cell.second;
                begin = cell.begin;
            }
            finish = cell.end;
            end = cell.nextSecond;
        }
        // Hit-test against the raw media time, before snapping the point.
        if (finish && clickSecond >= first + start && clickSecond < first + end) {
            result.usesSelection = true;
            result.demo = {std::max(0.0, first + start), first + end};
        }
    }
    if (!result.usesSelection) {
        const double time = clickSecond - first;
        const auto& last = grid.cells.last();
        start = grid.cells.first().second;
        begin = grid.cells.first().begin;
        for (const auto& cell : grid.cells) {
            if (std::abs(cell.second - time) < std::abs(start - time)) {
                start = cell.second;
                begin = cell.begin;
            }
            if (cell.second > time) break;
        }
        if (std::abs(last.nextSecond - time) < std::abs(start - time)) {
            start = last.nextSecond;
            begin = afterTrailingComment(text, last.end);
        }
        finish = begin;
        end = start;
    }
    result.markerSecond = first + start;
    // Timeline Drop is a literal source command. Playback pairs the lines in source order.
    result.drop = timelineMarker(text, QStringLiteral("||Drop"), begin, finish);
    result.vig = timelineVig(text, grid.vigBoundaries, start, end, begin, finish);
    return result;
}

IntroWindow resolveIntroWindow(const SimaiDocument& document, int difficultyId,
    std::optional<MediaRange> explicitOverride, IntroWindowMode mode, double mediaDuration)
{
    const auto introRange = [mediaDuration](MediaRange range) {
        range.endSeconds = std::min(range.endSeconds, range.startSeconds + intro::kPvPreviewHoldSeconds);
        return previewWindow(range, mediaDuration);
    };
    if (explicitOverride && explicitOverride->isValid()) {
        const MediaRange window = introRange(*explicitOverride);
        if (window.isValid()) return {window, IntroWindowSource::Explicit};
    }
    if (mode == IntroWindowMode::Automatic) {
        const MediaRange demo = demoWindow(document, mediaDuration);
        if (demo.isValid()) return {introRange(demo), IntroWindowSource::Demo};
    }
    if (mode == IntroWindowMode::FollowDrop) {
        const auto drops = readDropRegions(document, difficultyId);
        for (auto it = drops.ranges.crbegin(); it != drops.ranges.crend(); ++it) {
            const auto window = introRange(*it);
            if (window.isValid()) return {window, IntroWindowSource::Drop};
        }
    }
    return {previewWindow({0.0, intro::kPvPreviewHoldSeconds}, mediaDuration), IntroWindowSource::Default};
}

} // namespace miacode::chart_preview
