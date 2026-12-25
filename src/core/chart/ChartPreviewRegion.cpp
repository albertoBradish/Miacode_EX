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
    const QString& fingerprint, double duration, const SimaiChartGrid* parsedGrid)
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
                    if (fitsMedia(range, duration)) result.ranges.append(range);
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
    const auto legacy = readDropSelection(document, difficultyId, fingerprint, duration);
    if (legacy && (!result.annotated || legacy->source == DropSource::Manual)) {
        const auto range = legacy->range;
        auto it = std::lower_bound(result.ranges.cbegin(), result.ranges.cend(), range.startSeconds,
            [](MediaRange other, double time) { return other.endSeconds <= time; });
        if (it == result.ranges.cend() || range.endSeconds <= it->startSeconds)
            result.ranges.insert(it, range);
    }
    return result;
}

std::optional<DropEdit> planDropEdit(const QString& chart, const SimaiChartGrid& grid,
    const DropRegions& existing, double first, double duration, int anchor, int position,
    std::optional<MediaRange> recommendation)
{
    if (!grid.valid || grid.cells.isEmpty() || (recommendation && (!recommendation->isValid() || existing.malformed)))
        return {};
    int left = std::min(anchor, position), right = std::max(anchor, position);
    if (!recommendation) {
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
    }
    struct Span { int begin, end; };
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
    const auto newline = chart.contains(QStringLiteral("\r\n")) ? QStringLiteral("\r\n") : QStringLiteral("\n");
    QString text;
    int from = -1;
    int to = -1;
    for (const auto span : spans) {
        int begin = span.begin;
        while (begin > 0 && chart[begin - 1] != u'\n' && chart[begin - 1].isSpace()) --begin;
        if (from < 0) from = begin;
        else text += chart.mid(to, begin - to);
        to = span.end;
        // Keep a trailing comment on its original line.
        int tail = to;
        while (tail < chart.size() && chart[tail] != u'\n' && chart[tail].isSpace()) ++tail;
        if (tail < chart.size() && chart[tail] == u'|') {
            const int lineEnd = chart.indexOf(u'\n', tail);
            to = lineEnd < 0 ? int(chart.size()) : lineEnd;
            if (to > 0 && chart[to - 1] == u'\r') --to;
        }
        if (begin && chart[begin - 1] != u'\n') text += newline;
        text += QStringLiteral("||Drop") + newline + chart.mid(begin, to - begin)
            + newline + QStringLiteral("||Drop");
        if (to < chart.size() && chart[to] != u'\n' && chart[to] != u'\r') text += newline;
    }
    return DropEdit{from, to, text};
}

IntroWindow resolveIntroWindow(const SimaiDocument& document, int difficultyId,
    std::optional<MediaRange> explicitOverride, IntroWindowMode mode, double mediaDuration,
    const QString& currentFingerprint, std::optional<DropSelection> sessionDrop, bool preferSessionDrop)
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
        if (sessionDrop && fitsMedia(sessionDrop->range, mediaDuration)
            && (sessionDrop->source == DropSource::Manual || (!currentFingerprint.isEmpty()
                && sessionDrop->inputFingerprint == currentFingerprint))) {
            return {introRange(sessionDrop->range), IntroWindowSource::Drop};
        }
        if (!preferSessionDrop) {
            const auto drops = readDropRegions(document, difficultyId, currentFingerprint, mediaDuration);
            if (!drops.ranges.isEmpty()) return {introRange(drops.ranges.last()), IntroWindowSource::Drop};
        }
    }
    return {previewWindow({0.0, intro::kPvPreviewHoldSeconds}, mediaDuration), IntroWindowSource::Default};
}

} // namespace miacode::chart_preview
