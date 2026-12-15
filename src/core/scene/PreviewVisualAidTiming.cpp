#include "core/scene/PreviewVisualAidTiming.h"

#include <QtMath>

namespace miacode::preview::scene {
QVector<double> buildPreviewMeasureLineSeconds(const SimaiParseResult& parsed,
    int chartClockCount, PreviewMeasureLineMode mode, int customBeats, double firstSeconds)
{
    QVector<double> result;
    if (!qIsFinite(firstSeconds) || parsed.noteMarkers.isEmpty()) return result;
    double lastNote = parsed.noteMarkers.first().second;
    for (const auto& marker : parsed.noteMarkers)
        lastNote = qMax(lastNote, qMax(marker.second, marker.endSecond));
    const auto append = [&](double second) {
        const double shifted = second + firstSeconds;
        if (qIsFinite(shifted) && (result.isEmpty() || qAbs(result.constLast() - shifted) > 1e-7))
            result.append(shifted);
    };
    if (mode == PreviewMeasureLineMode::TextLines) {
        for (double second : parsed.textLineStartSeconds) {
            if (second > lastNote + 1e-7) break;
            append(second);
        }
        return result;
    }
    double step = mode == PreviewMeasureLineMode::CustomBeats
        ? (customBeats > 0 ? customBeats : 4) : (chartClockCount > 0 ? chartClockCount : 4);
    double nextBeat = 0.0;
    for (qsizetype i = 0; i < parsed.timingPoints.size(); ++i) {
        const TimelineTimingPoint& point = parsed.timingPoints.at(i);
        if (point.second > lastNote + 1e-7) break;
        if (mode == PreviewMeasureLineMode::ChartMeter && point.startsMeter()) {
            step = 4.0 * point.meterNumerator / point.meterDenominator;
            nextBeat = point.quarterBeat;
        }
        const double lastBeat = point.quarterBeat + qMax(0.0, lastNote - point.second) * point.bpm / 60.0;
        const double endBeat = i + 1 < parsed.timingPoints.size()
            ? qMin(parsed.timingPoints.at(i + 1).quarterBeat, lastBeat) : qMin(parsed.endQuarterBeat, lastBeat);
        while (nextBeat <= endBeat + 1e-7) {
            const double beat = qBound(point.quarterBeat, nextBeat, endBeat);
            append(point.second + (beat - point.quarterBeat) * 60.0 / point.bpm);
            nextBeat += step;
        }
    }
    return result;
}
}
