#include "core/chart/parser/SimaiParser.h"
#include "core/chart/SlideJudgeData.h"
#include "core/chart/model/TimelineMarkerOffset.h"
#include "core/scene/PreviewVisualAidTiming.h"
#include "core/scene/PreviewVisualAidLayerState.h"
#include "core/scene/PreviewOpacityCurves.h"
#include "core/scene/PreviewSceneConstants.h"
#include "core/analysis/MuriConfig.h"

#include <QCoreApplication>
#include <QTextStream>
#include <cmath>

using namespace miacode::preview::scene;
namespace {
bool require(bool value, const char* message)
{
    if (!value) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return value;
}
bool near(double a, double b) { return std::abs(a - b) < 1e-6; }
PreviewVisualAidLayerState sample(PreviewFrameState& state, double second)
{
    state.playheadSeconds = second;
    return buildPreviewVisualAidLayerState(state, PreviewActiveMarkerView(state.noteMarkers), QRectF(0, 0, 540, 540));
}
TimelineNoteMarker slide(const QString& token)
{
    const auto parsed = SimaiParser::parseForTimeline(QStringLiteral("(120){8}") + token + QStringLiteral(",\nE"));
    for (const auto& marker : parsed.noteMarkers)
        if (marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi")) return marker;
    return {};
}
bool vigTiming()
{
    const auto chart = QStringLiteral(
        "|| VIG OUT\n(120){8}1,\n  || VIG IN  \r\n2,\n|| VIG IN\n(240){8}3,4,\n|| VIG OUT\n5,6,\nE");
    const auto parsed = SimaiParser::parseForTimeline(chart);
    if (!require(parsed.ok && parsed.vigCues.size() == 2
        && near(parsed.vigCues[0].quarterBeat, 0.5) && near(parsed.vigCues[1].quarterBeat, 2.0),
        "standalone VIG comments use comma time, ignoring redundant targets")) return false;
    PreviewFrameState frame;
    frame.vig = PreviewVig(parsed.vigCues);
    frame.timingPoints = parsed.timingPoints;
    for (auto& point : frame.timingPoints) point.second += 1.0;
    frame.hudPlayheadSecondsOverride = 99.0;
    const auto alpha = [&](double second) {
        frame.playheadSeconds = second;
        return frame.vigOpacity();
    };
    bool ok = require(near(alpha(1.0), 1) && near(alpha(1.25), 1)
        && near(alpha(1.375), 0.84375) && near(alpha(1.5), 0.5)
        && near(alpha(1.5625), 0.15625) && near(alpha(1.625), 0)
        && near(alpha(1.75), 0) && near(alpha(1.875), 0.5) && near(alpha(2.0), 1)
        && near(alpha(1.5), 0.5) && near(alpha(1.5), 0.5),
        "VIG follows a BPM change mid-fade, seeks and pauses on scene time independently of HUD time");
    const auto reverse = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){8}\n|| VIG IN\n1,\n|| VIG OUT\n2,\n|| VIG IN\n|| VIG OUT\n3,\n|| VIG IN\n4,\nE\n|| VIG OUT"));
    frame.vig = PreviewVig(reverse.vigCues);
    frame.timingPoints = reverse.timingPoints;
    ok &= require(reverse.vigCues.size() == 3 && near(alpha(0.25), 0.5)
        && near(alpha(0.50), 0.75) && near(alpha(0.75), 1.0) && near(alpha(20), 0),
        "reversal starts at the current value, last same-beat target wins and open focus survives E");
    const auto legacy = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){8}1,|| VIG IN\n|| VIG IN extra\n|| Vigorous\n||VigIn\n|Vig\n||Vig notes\n"
        "||Drop\n2,\n||Drop\nE"));
    frame.vig = PreviewVig(legacy.vigCues);
    ok &= require(legacy.vigCues.isEmpty() && near(alpha(20), 1) && legacy.noteMarkers.size() == 2
        && near(legacy.noteMarkers[1].second, 0.25), "prefixes, inline text and Drop do not trigger Vig");
    const auto paired = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){16}1,,,,\n||Vig\n2,,,,\n||Drop\n3,,,,\n  ||  vIG \r\n4,,,,\n"
        "||Drop\n||vIg\n5,,,,\n||VIG\n6,,,,\n||Vig\n7,,,,\nE\n||Vig"));
    ok &= require(paired.vigCues.size() == 4 && paired.vigCues[0].focus && !paired.vigCues[1].focus
        && near(paired.vigCues[0].quarterBeat, 1) && near(paired.vigCues[1].quarterBeat, 3)
        && near(paired.vigCues[2].quarterBeat, 4) && near(paired.vigCues[3].quarterBeat, 5)
        && paired.noteMarkers.size() == 7 && near(paired.noteMarkers.last().second, 3.0),
        "pair only bare Vig rows in order, independently of Drop and a dangling opener");
    const auto mixed = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){4}\n||Vig\n1,\n||VIG IN\n2,\n||   vig\tOuT\n3,\n||VIG IN\n4,\nE"));
    ok &= require(mixed.vigCues.size() == 3 && near(mixed.vigCues[0].quarterBeat, 1)
        && !mixed.vigCues[1].focus && near(mixed.vigCues[1].quarterBeat, 2)
        && mixed.vigCues[2].focus && near(mixed.vigCues[2].quarterBeat, 3),
        "incomplete pairs do not swallow explicit legacy cues, including an open IN");
    const auto interleaved = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){4}\n||Vig\n1,\n||VIG OUT\n2,\n||VIG IN\n3,\n||Vig\n4,\nE"));
    ok &= require(interleaved.vigCues.size() == 4 && !interleaved.vigCues.last().focus,
        "explicit commands keep their direction and never consume a paired boundary");
    return ok;
}

bool timing()
{
    bool ok = true;
    const auto parsed = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){8}1,1,1,\n(240){8}1,1,1,1,1,1,1,1,1,1,\nE"));
    const auto defaults = buildPreviewMeasureLineSeconds(parsed, 0, PreviewMeasureLineMode::ChartMeter, 4, 1.25);
    ok &= require(defaults.size() == 2 && near(defaults[0], 1.25) && near(defaults[1], 2.625),
        "quarter-note grid survives an off-grid BPM change and applies &first once");
    const auto negative = buildPreviewMeasureLineSeconds(parsed, -4, PreviewMeasureLineMode::ChartMeter, 4, -0.5);
    ok &= require(negative.size() == defaults.size() && near(negative[1], 0.875), "invalid chart clock_count falls back to four");
    const auto three = buildPreviewMeasureLineSeconds(parsed, 3, PreviewMeasureLineMode::ChartMeter, 9, 0.0);
    ok &= require(three.size() == 3 && near(three[1], 1.125) && near(three[2], 1.875),
        "positive chart clock_count determines measure length independently of custom X");
    const auto custom = buildPreviewMeasureLineSeconds(parsed, 3, PreviewMeasureLineMode::CustomBeats, 2, 0.0);
    ok &= require(custom.size() == 4 && near(custom[1], 0.875) && near(custom[2], 1.375),
        "custom positive X counts quarter notes across tempo changes");
    const auto badCustom = buildPreviewMeasureLineSeconds(parsed, 3, PreviewMeasureLineMode::CustomBeats, 0, 0.0);
    ok &= require(badCustom.size() == 2 && near(badCustom[1], 1.375), "invalid custom X safely defaults to four");
    const auto lines = SimaiParser::parseForTimeline(QStringLiteral("|| comment\n(120)\n{4}\n1,\n\n|| another\n2,\n|| trailing\n\nE\n"));
    const auto lineTimes = buildPreviewMeasureLineSeconds(lines, 7, PreviewMeasureLineMode::TextLines, 5, -0.25);
    ok &= require(lineTimes == QVector<double>({-0.25, 0.25}),
        "text-line mode uses all row entry times, deduplicates equal times and excludes terminal rows");
    const auto unchanged = SimaiParser::parseForTimeline(QStringLiteral("(120){8}1,1,1,(120){8}1,1,1,1,1,1,\nE"));
    const auto unchangedTimes = buildPreviewMeasureLineSeconds(unchanged, 0, PreviewMeasureLineMode::ChartMeter, 4, 0.0);
    ok &= require(unchangedTimes.size() == 2 && near(unchangedTimes[1], 2.0), "repeated BPM directive does not restart the aid grid");
    const auto meter = miacode::simai::buildTimingMetadataFromRawText(QStringLiteral("&whole_time_signature=3/4"), true);
    const auto mixed = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){4},(240){4},,,|| 5/8\n{8},,,,,|| 4/4\n{4},,,,1,\nE"), meter);
    const auto bars = buildPreviewMeasureLineSeconds(mixed, 4, PreviewMeasureLineMode::ChartMeter, 4, 0.5);
    // A mid-bar BPM change keeps the 3/4 phase. Each meter directive starts a bar.
    ok &= require(bars == QVector<double>({0.5, 1.5, 1.75, 2.375, 3.375}),
        "automatic rings follow global 3/4, inline 5/8 and inline 4/4 across tempo and media offsets");
    const auto repeat = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){4},|| 3/4\n,,|| 3/4\n,,,1,\nE"));
    ok &= require(buildPreviewMeasureLineSeconds(repeat, 4, PreviewMeasureLineMode::ChartMeter, 9, 0.0)
                      == QVector<double>({0.0, 0.5, 1.5, 3.0}),
        "first and repeated inline meter declarations start measures immediately");
    ok &= require(buildPreviewMeasureLineSeconds(repeat, 4, PreviewMeasureLineMode::CustomBeats, 2, 0.0)
                      == QVector<double>({0.0, 1.0, 2.0, 3.0}),
        "custom cadence stays on its own grid across signature changes");
    const auto trailing = SimaiParser::parseForTimeline(QStringLiteral("(120){4}1h[1:2],2,\n,,,,,,,,,,,,,,,,\nE"));
    const auto tail = buildPreviewMeasureLineSeconds(trailing, 4, PreviewMeasureLineMode::ChartMeter, 4, 0.25);
    ok &= require(tail == QVector<double>({0.25, 2.25, 4.25}), "stop at the hold release even when its head precedes the last tap");
    const auto empty = SimaiParser::parseForTimeline(QStringLiteral("(120){4},,,,,,,,\nE"));
    ok &= require(buildPreviewMeasureLineSeconds(empty, 4, PreviewMeasureLineMode::ChartMeter, 4, 0).isEmpty(),
        "empty measures without notes do not produce rings");
    return ok;
}
bool rings()
{
    bool ok = true;
    PreviewFrameState state;
    state.measureLineSeconds = {2.0};
    ok &= require(sample(state, 1.9).circles.isEmpty(), "measure lines default off");
    state.render.showMeasureLines = true;
    const auto timing = previewTapTimingForFlowSpeed(state.render.tapFlowSpeed);
    ok &= require(sample(state, 2.0 - timing.lifecycleDurationSeconds - .001).circles.isEmpty(), "ring waits for base tap appearance");
    const double mid = 2.0 - timing.flyDurationSeconds / 2;
    const auto before = sample(state, mid);
    const auto hit = sample(state, 2.0);
    ok &= require(before.circles.size() == 1 && hit.circles.size() == 1
        && before.circles[0].radiusX < hit.circles[0].radiusX
        && near(hit.circles[0].radiusX, kLogicalDistanceEdge)
        && near(hit.circles[0].radiusY, kLogicalDistanceEdge)
        && hit.circles[0].fillColor.alpha() == 0, "entire thin hollow ring approaches and reaches the judge circle");
    ok &= require(sample(state, 2.00001).circles.isEmpty(), "ring disappears immediately after its timestamp");
    const auto seek = sample(state, mid);
    ok &= require(seek.circles.size() == before.circles.size() && near(seek.circles[0].radiusX, before.circles[0].radiusX),
        "explicit-time replay and backward seek are deterministic");
    return ok;
}
bool skeletons()
{
    bool ok = true;
    PreviewFrameState state;
    state.noteMarkers = {slide(QStringLiteral("1V35[4:1]"))};
    const auto marker = state.noteMarkers[0];
    ok &= require(marker.type == QLatin1String("slide") && marker.slideSegmentJudgeAreas.size() == 1,
        "parser exposes real judgement data through shared chart data");
    const double waiting = marker.slideTraceSecond - .001;
    ok &= require(sample(state, waiting).lines.isEmpty(), "judgement skeleton defaults off");
    state.render.showJudgementSkeleton = true;
    const auto initial = sample(state, waiting);
    ok &= require(initial.lines.size() == 8 && state.muriAnalysisReport.isEmpty(),
        "all eight candidate connections of a V slide are shown without requiring Muri analysis");
    bool padCenters = true, serializedAlternatives = false;
    const QPointF a2 = miacode::muri::padCenter(QStringLiteral("A2"));
    const QPointF b2 = miacode::muri::padCenter(QStringLiteral("B2"));
    for (const auto& line : initial.lines) {
        const auto& areas = marker.slideSegmentJudgeAreas[0];
        bool source = false, target = false;
        for (const auto& pad : areas[line.areaIndex]) source |= QLineF(line.line.p1(), miacode::muri::padCenter(pad)).length() < 1e-6;
        for (const auto& pad : areas[line.areaIndex + 1]) target |= QLineF(line.line.p2(), miacode::muri::padCenter(pad)).length() < 1e-6;
        padCenters &= source && target;
        serializedAlternatives |= (line.line.p1() == a2 && line.line.p2() == b2) || (line.line.p1() == b2 && line.line.p2() == a2);
    }
    ok &= require(padCenters && !serializedAlternatives, "skeleton joins pad centres and preserves alternative groups without serializing them");
    const auto middle = sample(state, marker.slideTraceSecond + .7 * (marker.endSecond - marker.slideTraceSecond));
    ok &= require(middle.lines.size() < initial.lines.size() && !middle.lines.isEmpty(), "consumed judge areas disappear while the remaining slide stays visible");
    ok &= require(sample(state, marker.endSecond).lines.isEmpty(), "skeleton finishes with its slide");
    state.noteMarkers = {slide(QStringLiteral("1^3-5[4:1]"))};
    const auto chain = state.noteMarkers[0];
    const auto chainBefore = sample(state, chain.slideTraceSecond - .001);
    bool first = false, second = false;
    for (const auto& line : chainBefore.lines) { first |= line.segmentIndex == 0; second |= line.segmentIndex == 1; }
    ok &= require(first && second, "connected slide keeps both judgement segments");
    const auto chainAfter = sample(state, chain.slideSegmentShootSeconds.value(1) + .001);
    bool onlySecond = !chainAfter.lines.isEmpty();
    for (const auto& line : chainAfter.lines) onlySecond &= line.segmentIndex == 1;
    ok &= require(onlySecond, "completed chain segment disappears independently");
    state.noteMarkers = {slide(QStringLiteral("1w5[4:1]"))};
    const auto wifi = state.noteMarkers[0];
    const auto fan = sample(state, wifi.slideTraceSecond - .001);
    bool lanes[3] = {false, false, false};
    for (const auto& line : fan.lines) lanes[line.laneIndex] = true;
    ok &= require(fan.lines.size() == 12 && lanes[0] && lanes[1] && lanes[2], "Wifi preserves three distinct judge lanes and alternative endpoints");
    state.noteMarkers[0].wifiLaneJudgeAreas.clear();
    const auto missing = sample(state, wifi.slideTraceSecond);
    ok &= require(missing.lines.isEmpty() && missing.missingJudgeDataCount == 1, "missing judge data is skipped and diagnosed");
    state.noteMarkers[0] = wifi;
    state.noteMarkers[0].wifiLaneJudgeAreas[1][0] = {QStringLiteral("invalid")};
    const auto malformed = sample(state, wifi.slideTraceSecond);
    ok &= require(malformed.lines.isEmpty() && malformed.missingJudgeDataCount == 1, "malformed judge data does not fabricate geometry");
    ok &= require(miacode::slide_judge::slideAreas(QStringLiteral("not-a-shape")).isEmpty()
        && miacode::slide_judge::wifiLanes(QStringLiteral("not-a-shape")).isEmpty(), "shared judge loader rejects missing reference keys");
    return ok;
}
}
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const bool ok = vigTiming() & timing() & rings() & skeletons();
    if (ok) QTextStream(stdout) << "preview_visual_aids_spec ok" << Qt::endl;
    return ok ? 0 : 1;
}
