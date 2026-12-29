#include "core/analysis/ChartStructureAnalysis.h"
#include "core/chart/document/SimaiDocument.h"

#include <QCoreApplication>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

using namespace miacode::chart_preview;
using namespace miacode::chart_structure;

namespace {

bool expect(bool condition, const char* message)
{
    if (!condition) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return condition;
}

bool testAudioStructure()
{
    constexpr int sampleRate = 8000;
    QVector<float> audio(sampleRate * 24);
    for (qsizetype index = 0; index < audio.size(); ++index) {
        const double second = static_cast<double>(index) / sampleRate;
        const bool chorus = second >= 8.0 && second < 16.0;
        const double beat = 0.7 + 0.3 * std::cos(4.0 * std::numbers::pi * second);
        audio[index] = static_cast<float>(chorus
            ? beat * (0.38 * std::sin(2.0 * std::numbers::pi * 82 * second)
                + 0.17 * std::sin(2.0 * std::numbers::pi * 1771 * second))
            : 0.018 * std::sin(2.0 * std::numbers::pi * 440 * second));
    }
    const auto features = analyzeAudio(audio, sampleRate);
    const auto drops = recommendDrops(features, {});
    bool ok = expect(features.frames.size() == 48, "audio feature cadence");
    ok &= expect(features.frames.at(20).lowBand > features.frames.at(2).lowBand,
        "spectral feature detects the chorus bass band");
    ok &= expect(!drops.isEmpty() && drops.first().confident
        && std::abs(drops.first().range.startSeconds - 8.0) <= 1.0,
        "the abrupt sustained chorus ranks first");
    ok &= expect(recommendDrops(analyzeAudio(QVector<float>(sampleRate * 6), sampleRate), {}).isEmpty(),
        "silent PCM never produces a drop");
    ok &= expect(recommendDrops(analyzeAudio(audio.sliced(0, sampleRate * 2), sampleRate), {}).isEmpty(),
        "very short audio has no drop");
    const auto steady = recommendDrops(analyzeAudio(audio.sliced(0, sampleRate * 7), sampleRate), {});
    ok &= expect(std::none_of(steady.begin(), steady.end(), [](const auto& candidate) { return candidate.confident; }),
        "steady audio cannot be a confident drop");
    PressureCurve intense;
    intense.frames.resize(96);
    for (auto& frame : intense.frames) frame.strength = 1.0;
    const auto quiet = recommendDrops(analyzeAudio(audio.sliced(0, sampleRate * 7), sampleRate), intense);
    ok &= expect(std::none_of(quiet.begin(), quiet.end(), [](const auto& candidate) { return candidate.confident; }),
        "high chart pressure does not make steady audio a confident drop");
    AudioFeatures compressed;
    compressed.durationSeconds = 32.0;
    compressed.frames.resize(64);
    for (int i = 0; i < compressed.frames.size(); ++i) {
        auto& frame = compressed.frames[i];
        frame.energy = i >= 32 && i < 48 ? 0.55 : 0.5;
        frame.lowBand = i == 8 || i >= 24 ? 0.35 : 0.02;
        frame.highBand = i >= 16 && i < 24 ? 0.4 : 0.2;
    }
    const auto bassReturn = recommendDrops(compressed, {});
    ok &= expect(!bassReturn.isEmpty()
        && bassReturn.first().range.startSeconds == 12.0,
        "compressed track starts at sustained bass return after buildup, before the loudest passage");
    AudioFeatures reprises;
    reprises.durationSeconds = 96.0;
    reprises.frames.fill({0.04, 0.01, 0.01, 0.01}, 192);
    for (const int entry : {48, 60, 72, 84}) {
        for (int i = entry * 2; i < entry * 2 + 16; ++i)
            reprises.frames[i] = {entry == 84 ? 0.58 : 0.60, 0.2, 0.3, 0.15};
    }
    const auto later = recommendDrops(reprises, {});
    ok &= expect(later.size() == 3 && later.first().range.startSeconds == 84.0,
        "a comparable fourth drop outranks earlier slightly louder reprises");
    for (int i = 168; i < 184; ++i) reprises.frames[i] = {0.12, 0.03, 0.05, 0.03};
    const auto weakOutro = recommendDrops(reprises, {});
    ok &= expect(!weakOutro.isEmpty() && weakOutro.first().range.startSeconds == 72.0,
        "a weak outro does not displace the last full drop");
    QVector<float> repeatedAudio(sampleRate * 96);
    for (int second = 0; second < 96; ++second) {
        const bool loud = second >= 48 && (second - 48) % 12 < 8;
        const int slice = loud ? 8 + second % 8 : 0;
        const float gain = second >= 84 ? 0.96f : 1.0f;
        for (int i = 0; i < sampleRate; ++i)
            repeatedAudio[second * sampleRate + i] = audio[slice * sampleRate + i] * gain;
    }
    const auto repeatedPcm = recommendDrops(analyzeAudio(repeatedAudio, sampleRate), {});
    ok &= expect(!repeatedPcm.isEmpty() && repeatedPcm.first().range.startSeconds == 84.0,
        "a slightly quieter final reprise wins after PCM feature extraction");
    const std::atomic_bool cancelled{true};
    ok &= expect(analyzeAudio(audio, sampleRate, &cancelled).frames.isEmpty(), "audio DSP honors cancellation");
    return ok;
}

bool testPressure()
{
    SimaiParseResult chart;
    chart.durationSeconds = 10.0;
    TimelineNoteMarker hold;
    hold.type = QStringLiteral("hold");
    hold.second = 2.0;
    hold.endSecond = 4.0;
    TimelineNoteMarker tap;
    tap.type = QStringLiteral("tap");
    tap.second = 2.0;
    tap.lane = 5;
    TimelineNoteMarker slide;
    slide.type = QStringLiteral("slide");
    slide.second = 2.0;
    slide.slideTraceSecond = 2.5;
    slide.endSecond = 4.0;
    slide.hasHeadStar = false;
    chart.noteMarkers = {hold, tap, slide};
    const auto curve = estimatePressure(chart, 0.5, 12.0);
    bool ok = expect(curve.frames.size() == 48, "pressure spans the media duration");
    ok &= expect(curve.frames.at(10).simultaneous == 1.0 && curve.frames.at(10).movement > 0.0,
        "a distant chord is one simultaneous load in offset media time");
    ok &= expect(curve.frames.at(14).held == 1.0 && curve.frames.at(14).slides == 1.0,
        "hold and slide occupations overlap separately");
    ok &= expect(curve.frames.at(14).hybrid > 0.0,
        "a concurrent hold and headless slide require additional effort");
    ok &= expect(curve.frames.at(18).density > 0.0 && curve.frames.at(18).held == 0.0,
        "the scoring event at a hold release is not another press");
    const auto shifted = estimatePressure(chart, -0.5, 0.0);
    ok &= expect(shifted.frames.at(6).simultaneous == 1.0, "negative first applies once");
    return ok;
}

SimaiParseResult repeatLanes(const QVector<int>& lanes, double start, double interval, int count)
{
    SimaiParseResult chart;
    chart.durationSeconds = 20.0;
    for (int i = 0; i < count; ++i) {
        TimelineNoteMarker note;
        note.type = QStringLiteral("tap");
        note.second = start + interval * i;
        note.lane = lanes.at(i % lanes.size());
        chart.noteMarkers.append(note);
    }
    return chart;
}

const PressureFrame& frameAt(const PressureCurve& curve, double second)
{
    return curve.frames.at(static_cast<qsizetype>(second / curve.secondsPerFrame));
}

bool testMovementAndEndurance()
{
    const auto near = estimatePressure(repeatLanes({1, 2}, 0.0, 0.125, 64), 0.0, 0.0);
    const auto far = estimatePressure(repeatLanes({1, 5}, 0.0, 0.125, 64), 0.0, 0.0);
    const auto rotated = estimatePressure(repeatLanes({4, 8}, 0.0, 0.125, 64), 0.0, 0.0);
    const auto isolated = estimatePressure(repeatLanes({1, 5}, 7.0, 0.125, 8), 0.0, 0.0);
    const auto& sustained = frameAt(far, 7.5);
    const auto& nearby = frameAt(near, 7.5);
    const auto& recovered = frameAt(far, 16.0);
    bool ok = expect(nearby.density == sustained.density && nearby.movement < sustained.movement
        && nearby.strength + 0.08 < sustained.strength, "equal TPS with longer reaches produces more pressure");
    ok &= expect(std::abs(frameAt(rotated, 7.5).strength - sustained.strength) < 1e-12,
        "rotating all button contacts preserves their effort");
    ok &= expect(frameAt(isolated, 7.5).density == sustained.density
        && frameAt(isolated, 7.5).endurance + 0.3 < sustained.endurance,
        "sustained exertion increases pressure above an isolated copy of the same pattern");
    ok &= expect(recovered.density == 0.0 && recovered.endurance < sustained.endurance * 0.1,
        "endurance load recovers during a rest");

    const auto alternating = estimatePressure(repeatLanes({1, 4}, 0.0, 0.125, 64), 0.0, 0.0);
    const auto circling = estimatePressure(repeatLanes({1, 4, 7, 2, 5, 8, 3, 6}, 0.0, 0.125, 64), 0.0, 0.0);
    ok &= expect(frameAt(alternating, 4.0).movement < frameAt(circling, 4.0).movement,
        "alternating revisits are easier than a series of equally long new reaches");

    const QString phrase = QStringLiteral("{16}") + QStringLiteral("1,5,").repeated(32) + QStringLiteral("E");
    const auto slowChart = SimaiParser::parseForTimeline(QStringLiteral("(120)") + phrase);
    const auto fastChart = SimaiParser::parseForTimeline(QStringLiteral("(240)") + phrase);
    const auto slow = estimatePressure(slowChart, 0.0, 20.0);
    const auto fast = estimatePressure(fastChart, 0.0, 20.0);
    ok &= expect(slowChart.ok && fastChart.ok && frameAt(fast, 1.25).strength > frameAt(slow, 1.25).strength,
        "a higher BPM raises exertion when the same subdivision reduces contact spacing in time");
    return ok;
}

bool testTouchAndTraceGeometry()
{
    auto chart = repeatLanes({1}, 0.0, 0.125, 16);
    for (qsizetype i = 0; i < chart.noteMarkers.size(); ++i) {
        auto& note = chart.noteMarkers[i];
        note.type = QStringLiteral("touch");
        note.touchPoint = i % 2 ? QPointF(300.0, 195.0) : QPointF(100.0, 315.0);
    }
    auto transformed = chart;
    for (auto& note : transformed.noteMarkers) {
        const auto p = note.touchPoint;
        note.touchPoint = QPointF(540.0 - p.y() + 21.0, p.x() - 17.0);
    }
    const auto originalCurve = estimatePressure(chart, 0.0, 0.0);
    const auto movedCurve = estimatePressure(transformed, 0.0, 0.0);
    bool ok = expect(frameAt(originalCurve, 1.0).movement > 0.0
        && std::abs(frameAt(originalCurve, 1.0).strength - frameAt(movedCurve, 1.0).strength) < 1e-12,
        "touch displacement is measured and is invariant to rigid transforms");

    TimelineNoteMarker trace;
    trace.type = QStringLiteral("slide");
    trace.second = 1.0;
    trace.slideTraceSecond = 1.0;
    trace.endSecond = 1.125;
    trace.hasHeadStar = false;
    trace.slideSegmentPoints = {{QPointF(0, 0), QPointF(240, 0)}};
    TimelineNoteMarker hold;
    hold.type = QStringLiteral("hold");
    hold.second = 1.125;
    hold.endSecond = 1.25;
    chart.noteMarkers = {trace, hold};
    const auto separate = estimatePressure(chart, 0.0, 0.0);
    ok &= expect(frameAt(separate, 1.0).slides == 0.5 && frameAt(separate, 1.0).held == 0.5
        && frameAt(separate, 1.0).hybrid == 0.0, "separate occupations within the same frame do not overlap");
    ok &= expect(frameAt(separate, 1.0).movement > 0.0, "a headless trace contributes path movement");
    chart.noteMarkers[0].type = QStringLiteral("wifi");
    chart.noteMarkers[0].wifiLanePoints = trace.slideSegmentPoints;
    const auto wifi = estimatePressure(chart, 0.0, 0.0);
    ok &= expect(frameAt(wifi, 1.0).hybrid > frameAt(separate, 1.0).hybrid
        && frameAt(wifi, 1.0).strength > frameAt(separate, 1.0).strength, "Wi-Fi traces add concurrent load");
    chart.noteMarkers[0].trackMine = true;
    const auto mine = estimatePressure(chart, 0.0, 0.0);
    ok &= expect(frameAt(mine, 1.0).slides == 0.0, "a headless mine trace adds no occupation");
    return ok;
}

bool testPressureStartsAtActivity()
{
    auto chart = repeatLanes({1, 5}, 4.20, 0.125, 32);
    chart.noteMarkers.append(repeatLanes({1, 3, 5, 7}, 12.03, 0.0, 4).noteMarkers);
    const auto curve = estimatePressure(chart, 0.0, 20.0);
    bool ok = expect(samplePressure(curve, 4.19).strength == 0.0 && samplePressure(curve, 4.19).endurance == 0.0
        && samplePressure(curve, 4.20).strength > 0.0 && curve.spans.first().startSecond == 4.20,
        "leading silence stays empty even in the same reporting bucket as the first strike");
    const auto earlyRest = samplePressure(curve, 8.5);
    const auto lateRest = samplePressure(curve, 12.02);
    ok &= expect(earlyRest.strength == 0.0 && lateRest.strength == 0.0
        && earlyRest.endurance > lateRest.endurance && lateRest.endurance > 0.0
        && samplePressure(curve, 12.03).strength > 0.0,
        "the long rest is an actual gap while endurance decays before the next burst");
    ok &= expect(samplePressure(curve, 12.20).strength == 0.0
        && samplePressure(curve, 19.75).strength == 0.0
        && curve.spans.last().endSecond < 12.20,
        "the last strike fades only for its contact window without filling trailing silence");

    TimelineNoteMarker trace;
    trace.type = QStringLiteral("slide");
    trace.hasHeadStar = false;
    trace.second = 1.01;
    trace.slideTraceSecond = 1.04;
    trace.endSecond = 1.9;
    trace.endLane = 5;
    chart.noteMarkers = {trace};
    const auto traceOnly = estimatePressure(chart, 0.0, 20.0);
    chart.noteMarkers.append(repeatLanes({1, 3, 5, 7}, 1.23, 0.0, 4).noteMarkers);
    const auto withBurst = estimatePressure(chart, 0.0, 20.0);
    ok &= expect(samplePressure(withBurst, 1.03).strength == 0.0
        && samplePressure(withBurst, 1.22).strength > 0.0
        && samplePressure(withBurst, 1.22).strength == samplePressure(traceOnly, 1.22).strength
        && samplePressure(withBurst, 1.23).strength > samplePressure(traceOnly, 1.23).strength,
        "an active trace stays visible without inheriting a later burst in its reporting bucket");
    return ok;
}

bool testCompactDrops()
{
    auto doc = SimaiDocument::createEmpty();
    doc.first = QStringLiteral("0.25");
    doc.ensureDifficulty(4).chart = QStringLiteral("(120){4}\n||Drop\n1,\nE");
    auto& chart = doc.ensureDifficulty(5).chart;
    chart = QStringLiteral("(120){4}\n ||  dRoP \n1,\n||Vig\n2,\n||Drop\n3,\n||Vig\n"
        "||Dropzone\n|| Drop extra\n4,||Drop\n||Drop\n5,6,\n||DROP\n"
        "||Drop\n7,\n|| Drop   START\n(60){4}8,\n||drop End\nE");
    const auto drops = readDropRegions(doc, 5);
    bool ok = expect(drops.malformed && drops.ranges == MediaRanges{{0.25, 1.25}, {2.25, 3.25}, {3.75, 4.75}}
        && readDropRegions(doc, 4).ranges.isEmpty(), "bare pairs, old explicit pairs and difficulties are independent");
    const int tail = chart.indexOf(QStringLiteral("7,"));
    const auto grid = SimaiParser::parseGrid(chart);
    ok &= expect(!planDropEdit(chart, grid, drops, 0.25, 0, tail, tail + 1),
        "a new pair cannot steal a dangling opener");
    const int gap = chart.indexOf(QStringLiteral("3,"));
    ok &= expect(planDropEdit(chart, grid, drops, 0.25, 0, gap, gap + 1).has_value(),
        "a later orphan does not lock earlier gaps");
    chart = QStringLiteral("(120){4}1,2,3,4,\nE");
    const auto autoEdit = planDropEdit(chart, SimaiParser::parseGrid(chart), {}, 0.25, 3, 0, 0,
        MediaRange{0.75, 1.75});
    if (!expect(autoEdit.has_value(), "automatic candidate snaps to complete cells")) return false;
    chart.replace(autoEdit->begin, autoEdit->end - autoEdit->begin, autoEdit->replacement);
    ok &= expect(chart.count(QStringLiteral("||Drop")) == 2 && !chart.contains(QStringLiteral("|| Drop"))
        && readDropRegions(doc, 5).ranges == MediaRanges{{0.75, 1.75}}
        && resolveIntroWindow(doc, 5, {}, IntroWindowMode::FollowDrop, 5).range == MediaRange{0.75, 1.75},
        "automatic edit writes compact markers and explicit follow uses them");
    doc.first = QStringLiteral("-0.125");
    chart = QStringLiteral("(120){4}\n||Drop\n1,2,\n||Drop\nE");
    ok &= expect(readDropRegions(doc, 5).ranges == MediaRanges{{0.0, 0.875}},
        "a negative first preserves the audible part of the leading Drop");
    return ok;
}

bool testDropComments()
{
    auto doc = SimaiDocument::createEmpty();
    doc.first = QStringLiteral("0.25");
    doc.ensureDifficulty(4).chart = QStringLiteral("(120){4}1,2,\nE");
    auto& chart = doc.ensureDifficulty(5).chart;
    chart = QStringLiteral("(120){4}1,|| ordinary, || Drop Start\n"
        "|| Drop Start\n<HS*2>2,3,(60){8}4,\n|| Drop End\n"
        "5,6,7,8,\n|| Drop Start\n(60){4}1,2,3,4,5,6,7,8,1,2,3,\n|| Drop End\nE");
    const auto pairs = readDropRegions(doc, 5);
    bool ok = expect(!pairs.malformed && pairs.ranges == MediaRanges{{0.75, 2.25}, {4.25, 15.25}}
        && readDropRegions(doc, 4).ranges.isEmpty(), "native BPM/grid, HS, first and standalone markers per slot");
    if (!ok) return false;
    const QString before = chart;
    const auto grid = SimaiParser::parseGrid(chart);
    const int comment = chart.indexOf(QStringLiteral("ordinary"));
    ok &= expect(!planDropEdit(chart, grid, pairs, 0.25, 20, comment, comment + 8),
        "ordinary comment text alone never selects a grid cell");
    const int left = chart.indexOf(QStringLiteral("6,7,"));
    const auto edit = planDropEdit(chart, grid, pairs, 0.25, 20, left + 3, left);
    if (!expect(edit.has_value(), "backwards selection expands to whole comma cells")) return false;
    chart.replace(edit->begin, edit->end - edit->begin, edit->replacement);
    const auto reopened = SimaiDocument::fromText(doc.toText());
    const auto expanded = readDropRegions(reopened, 5);
    ok &= expect(expanded.ranges == MediaRanges{{0.75, 2.25}, {2.75, 3.75}, {4.25, 15.25}}
        && chart.contains(QStringLiteral("|| ordinary, || Drop Start")) && !demoWindow(reopened).isValid(),
        "insertion preserves comments and other windows through serialization");
    const auto fill = planDropEdit(chart, SimaiParser::parseGrid(chart), expanded, 0.25, 20, 0, chart.size());
    if (!expect(fill.has_value(), "crossing existing pairs fills only unmarked cells")) return false;
    auto filled = reopened;
    filled.ensureDifficulty(5).chart = QString(chart).replace(fill->begin, fill->end - fill->begin, fill->replacement);
    const auto covered = readDropRegions(filled, 5);
    ok &= expect(!covered.malformed && covered.ranges == MediaRanges{
        {0.25, 0.75}, {0.75, 2.25}, {2.25, 2.75}, {2.75, 3.75}, {3.75, 4.25}, {4.25, 15.25}}
        && filled.difficulty(5)->chart.contains(QStringLiteral("|| Drop Start\n<HS*2>2,3,(60){8}4,\n|| Drop End"))
        && filled.difficulty(5)->chart.contains(QStringLiteral("||Drop\n6,7,\n||Drop")),
        "existing legacy and compact pairs keep both partners");
    const auto& marked = filled.difficulty(5)->chart;
    ok &= expect(!planDropEdit(marked, SimaiParser::parseGrid(marked), covered, 0.25, 20, 0, marked.size()),
        "an already covered selection is a no-op");
    chart.replace(edit->begin, edit->replacement.size(), before.mid(edit->begin, edit->end - edit->begin));
    ok &= expect(chart == before && readDropRegions(doc, 5).ranges == pairs.ranges,
        "one replacement can be undone exactly");
    ok &= expect(writeDemoWindow(doc, pairs.ranges.last()), "copy the later pair explicitly");
    chart = QStringLiteral("|| Drop End\n(120){4}1,\n|| Drop Start\n|| Drop End\n"
        "|| Drop Start\n2,3,\n|| Drop End\n|| Drop Start\n4,\nE\n|| Drop End");
    const auto broken = readDropRegions(doc, 5);
    ok &= expect(broken.malformed && broken.ranges == MediaRanges{{0.75, 1.75}}
        && !planDropEdit(chart, SimaiParser::parseGrid(chart), broken, 0.25, 20, 0, 10)
        && demoWindow(doc) == MediaRange{4.25, 15.25}, "skip orphan, zero-length and post-E pairs safely");
    ok &= expect(resolveIntroWindow(doc, 5, {}, IntroWindowMode::Automatic, 20).range == MediaRange{4.25, 12.75}
        && resolveIntroWindow(doc, 5, {}, IntroWindowMode::FollowDrop, 20).range == MediaRange{0.75, 1.75},
        "only explicit follow tracks subsequent Drop edits, only the intro is duration-capped");
    doc.first = QStringLiteral("nan");
    ok &= expect(readDropRegions(doc, 5).ranges.isEmpty(), "invalid first cannot silently retime markers");
    return ok;
}

bool testTimelineActions()
{
    auto doc = SimaiDocument::createEmpty();
    doc.first = "0.25";
    auto& text = doc.ensureDifficulty(5).chart;
    text = QStringLiteral("(120){4}1,2,|| \u4e2d\u6587\U0001F3B5\r\n(60){4}3,4,5,\r\nE");
    const auto original = text;
    const int a = text.indexOf(QStringLiteral("2,"));
    const int b = text.indexOf(QStringLiteral("3,")) + 1;
    const auto point = planTimelineActions(doc, 5, 1.231, 0, 0);
    if (!expect(!point.usesSelection && point.drop && point.vig && point.markerSecond == 1.25
            && std::abs(point.demo.startSeconds - 1.231) < 1e-9
            && std::abs(point.demo.endSeconds - point.demo.startSeconds - 8.5) < 1e-9
            && !demoWindow(doc).isValid() && text == original,
            "a bare point previews from the pointer for 8.5 seconds without committing the menu plan")) return false;
    const auto plan = planTimelineActions(doc, 5, 1.5, b, a);
    if (!expect(plan.usesSelection && plan.drop && plan.vig && plan.demo == MediaRange{0.75, 2.25},
        "a reversed selection follows BPM and first in media time")) return false;
    const auto apply = [&](const DropEdit& edit) {
        text.replace(edit.begin, edit.end - edit.begin, edit.replacement);
    };
    apply(*plan.drop);
    auto current = readDropRegions(doc, 5);
    bool ok = expect(current.ranges == MediaRanges{{0.75, 2.25}} && !current.malformed
        && text.contains(QStringLiteral("||Drop\r\n2,|| \u4e2d\u6587\U0001F3B5\r\n"))
        && !demoWindow(doc).isValid(), "a pair keeps the inline comment, UTF-16 offsets and CRLF");
    auto same = planTimelineActions(doc, 5, 1.5, text.indexOf(QStringLiteral("2,")), text.indexOf(QStringLiteral("3,")) + 1);
    if (!expect(same.drop && same.vig, "timeline Drop can mark a selection already covered by Drop")) return false;
    const auto marked = text;
    apply(*same.drop);
    ok &= expect(text.count(QStringLiteral("||Drop")) == 4
        && text.contains(QStringLiteral("||Drop\r\n||Drop\r\n2,"))
        && text.contains(QStringLiteral("3,\r\n||Drop\r\n||Drop")),
        "timeline selection inserts both lines in place without replacing the original markers");
    text = marked;
    apply(*same.vig);
    const auto parsed = SimaiParser::parseForTimeline(text);
    ok &= expect(parsed.vigCues.size() == 2 && parsed.noteMarkers.size() == 5
        && readDropRegions(doc, 5).ranges == current.ranges, "Vig and Drop survive together without retiming");
    const auto both = text;
    const auto covered = planTimelineActions(doc, 5, 1.5, text.indexOf(QStringLiteral("2,")),
        text.indexOf(QStringLiteral("3,")) + 1);
    if (!expect(covered.usesSelection && covered.vig, "existing Vig does not block a repeated range")) return false;
    apply(*covered.vig);
    ok &= expect(text.contains(QStringLiteral("||Vig\r\n||Vig\r\n2,"))
        && text.contains(QStringLiteral("3,\r\n||Vig\r\n||Vig"))
        && readDropRegions(doc, 5).ranges == current.ranges, "Vig adds both lines without replacing Drop");
    text = both;
    const auto inside = planTimelineActions(doc, 5, 1.26, 0, 0);
    if (!expect(inside.drop && inside.vig, "both markers can be inserted inside existing pairs")) return false;
    apply(*inside.vig);
    ok &= expect(text.contains(QStringLiteral("||Vig\r\n(60){4}3,")),
        "a point inside an existing pair writes a literal Vig at the clicked beat");
    text = both;
    apply(*inside.drop);
    ok &= expect(text.contains(QStringLiteral("||Drop\r\n(60){4}3,")),
        "a point inside an existing pair writes a literal Drop at the clicked beat");
    text = original;
    writeDemoWindow(doc, {1, 17});
    const auto outside = planTimelineActions(doc, 5, 2.28, a, b);
    if (!expect(!outside.usesSelection && outside.drop && outside.vig && outside.markerSecond == 2.25
        && std::abs(outside.demo.startSeconds - 2.28) < 1e-9
        && std::abs(outside.demo.endSeconds - 18.28) < 1e-9, "outside click snaps only the marker and keeps demo length")) return false;
    for (const bool vig : {false, true}) {
        const auto marker = vig ? QStringLiteral("||Vig\r\n") : QStringLiteral("||Drop\r\n");
        text = original;
        apply(vig ? *outside.vig : *outside.drop);
        const auto pending = text;
        for (double time : {2.25, 0.75}) {
            text = pending;
            const auto next = planTimelineActions(doc, 5, time, 0, 0);
            const auto& edit = vig ? next.vig : next.drop;
            if (!expect(edit && next.markerSecond == time, "same and earlier beats remain writable")) return false;
            apply(*edit);
            ok &= expect(text.contains(time == 2.25 ? marker + marker + QStringLiteral("4,")
                                                   : marker + QStringLiteral("2,")),
                "single timeline marker is inserted without checking its partner");
        }
    }
    text = original;
    apply(*outside.drop);
    ok &= expect(readDropRegions(doc, 5).ranges.isEmpty(), "one point alone is not a playback interval");
    const auto close = planTimelineActions(doc, 5, 4.24, 0, 0);
    if (!expect(close.drop.has_value(), "the last comma is a writable end")) return false;
    apply(*close.drop);
    ok &= expect(readDropRegions(doc, 5).ranges == MediaRanges{{2.25, 4.25}}
        && demoWindow(doc) == MediaRange{1,17}, "a second point closes the pair without changing the demo");
    text = QStringLiteral("E");
    const auto empty = planTimelineActions(doc, 5, 1, 0, 0);
    if (!expect(empty.drop && empty.vig && empty.markerSecond == 0.25, "empty chart has a start anchor")) return false;
    apply(*empty.vig);
    ok &= expect(text == QStringLiteral("||Vig\nE"), "Vig precedes the terminator");
    text = QStringLiteral("E");
    apply(*empty.drop);
    ok &= expect(text == QStringLiteral("||Drop\nE"), "first marker precedes the terminator");
    text = original;
    writeDropSelection(doc, 5, DropSelection{{0.75, 2.25}, DropSource::Manual, {}});
    const auto legacy = storedDropSelection(doc, 5);
    const auto edit = planDropEdit(text, SimaiParser::parseGrid(text), {}, 0.25, 0, 0, 0, legacy->range);
    if (!expect(edit.has_value(), "old manual window can explicitly become markers")) return false;
    apply(*edit);
    ok &= expect(readDropRegions(doc, 5).ranges == current.ranges, "manual adoption uses the same grid");
    text = original;
    const auto reopened = SimaiDocument::fromText(doc.toText());
    ok &= expect(readDropRegions(reopened, 5).ranges.isEmpty() && storedDropSelection(reopened, 5) == legacy,
        "deleting or undoing the last pair does not revive the old source after reopen");
    return ok;
}

bool testDocumentRegion()
{
    auto document = SimaiDocument::createEmpty();
    document.ensureDifficulty(6).chart = QStringLiteral("(120){4}1,2,3,4,\nE");
    document.ensureDifficulty(5).chart = QStringLiteral("(120){4}1,1,1,1,\nE");
    const QString audio = QStringLiteral("synthetic-audio-sha256");
    const QString fingerprint = dropInputFingerprint(document, 6, audio);
    const DropSelection detected{{12.0, 23.0}, DropSource::Auto, fingerprint};
    const qsizetype originalFields = document.extraFields.size();
    bool ok = expect(writeDropSelection(document, 6, detected), "store a difficulty-specific auto drop");
    ok &= expect(document.extraFields.size() == originalFields + 5
        && document.difficulty(6)->chart == QStringLiteral("(120){4}1,2,3,4,\nE"),
        "only the five drop metadata fields are written; the chart contains no generated annotations");
    ok &= expect(!writeDropSelection(document, 6, detected), "the same metadata is a no-op");
    ok &= expect(dropInputFingerprint(document, 6, audio) == fingerprint, "metadata write does not invalidate its input");
    ok &= expect(readDropSelection(document, 6, fingerprint, 30.0) == detected, "current auto drop resolves");
    auto oldAlgorithm = document;
    for (auto& field : oldAlgorithm.extraFields) {
        if (field.key == QStringLiteral("miacode_drop_version_6"))
            field.value = QString::number(kDropAlgorithmVersion - 1);
    }
    ok &= expect(!readDropSelection(oldAlgorithm, 6, fingerprint, 30.0),
        "the previous pressure algorithm's auto drop is invalidated");
    ok &= expect(!readDropSelection(document, 5, fingerprint, 30.0), "drop does not cross difficulty");
    ok &= expect(!readDropSelection(document, 6, QStringLiteral("stale"), 30.0), "stale audio or chart invalidates auto drop");
    auto changedChart = document;
    changedChart.first = QStringLiteral("-0.3");
    ok &= expect(dropInputFingerprint(changedChart, 6, audio) != fingerprint, "first changes the chart input fingerprint");
    ok &= expect(!demoWindow(document).isValid()
        && resolveIntroWindow(document, 6, {}, IntroWindowMode::Automatic, 30.0).source
            == IntroWindowSource::Default, "automatic intro never borrows a Drop");
    ok &= expect(writeDemoWindow(document, detected.range) && demoWindow(document) == detected.range,
        "an explicit demo edit stores the complete window including durations beyond the intro cap");
    document.extraFields.append({QStringLiteral("miacode_demo_source"), QStringLiteral("auto")});
    ok &= expect(resolveIntroWindow(document, 6, {}, IntroWindowMode::Automatic, 30.0).source
        == IntroWindowSource::Demo, "legacy demo metadata is independent of the former source flag");
    ok &= expect(writeDemoWindow(document, {3.0, 7.0}), "explicit edit replaces the demo");
    ok &= expect(resolveIntroWindow(document, 6, {}, IntroWindowMode::Automatic, 30.0).range
        == MediaRange{3.0, 7.0}, "the saved demo is independent of the drop");
    ok &= expect(readDropRegions(document, 6).ranges.isEmpty()
        && resolveIntroWindow(document, 6, {}, IntroWindowMode::FollowDrop, 30.0).source
            == IntroWindowSource::Default, "even a valid legacy fingerprint does not confirm a Drop");
    ok &= expect(resolveIntroWindow(document, 6, MediaRange{27.0, 37.0}, IntroWindowMode::Automatic, 30.0).range
        == MediaRange{27.0, 30.0}, "explicit start near the end clips to available media");
    const DropSelection manual{{8.0, 14.0}, DropSource::Manual, audio};
    ok &= expect(writeDropSelection(document, 6, manual), "manual replaces auto");
    const auto reopened = SimaiDocument::fromText(document.toText());
    ok &= expect(readDropSelection(reopened, 6, {}, 30.0) == manual, "manual round-trips without auto fingerprint");
    ok &= expect(!readDropSelection(reopened, 6, {}, 12.0), "manual past media duration requires review");
    ok &= expect(readDropRegions(reopened, 6).ranges.isEmpty()
        && resolveIntroWindow(reopened, 6, {}, IntroWindowMode::FollowDrop, 30.0).source
            == IntroWindowSource::Default, "legacy manual ranges require an explicit source edit");
    ok &= expect(!MediaRange{2.0, std::numeric_limits<double>::infinity()}.isValid(), "reject non-finite times");
    auto cleared = reopened;
    ok &= expect(writeDropSelection(cleared, 6, {}), "clearing stores an explicit manual decision");
    cleared = SimaiDocument::fromText(cleared.toText());
    ok &= expect(!storedDropSelection(cleared, 6) && hasManualDropMarker(cleared, 6),
        "reopening a cleared Drop keeps automatic analysis from recreating it");
    ok &= expect(!writeDropSelection(cleared, 6, {}), "repeated manual clear is a no-op");
    ok &= expect(writeDropSelection(cleared, 6, manual) && storedDropSelection(cleared, 6) == manual,
        "a new manual range replaces the cleared preference");
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    const QCoreApplication app(argc, argv);
    const bool audio = testAudioStructure();
    const bool pressure = testPressure();
    const bool movement = testMovementAndEndurance();
    const bool traces = testTouchAndTraceGeometry();
    const bool gaps = testPressureStartsAtActivity();
    const bool document = testDocumentRegion() && testTimelineActions() && testDropComments() && testCompactDrops();
    const QString lf = QStringLiteral("&lv_5=12\n&inote_5=(120)\n{4}1,2,3,4,E\n");
    QString crlf = lf; crlf.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
    const bool newlineIdentity = expect(dropChartFingerprint(SimaiDocument::fromText(lf), 5)
        == dropChartFingerprint(SimaiDocument::fromText(crlf), 5),
        "logical LF/CRLF equivalents share a portable drop fingerprint");
    return audio && pressure && movement && traces && gaps && document && newlineIdentity ? 0 : 1;
}
