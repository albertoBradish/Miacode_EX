#include "export/video_export/VideoExportSnapshot.h"
#include "export/video_export/VideoExportSettings.h"
#include "export/video_export/VideoExportQuickRenderBackend.h"
#include "export/session/PreviewQuickExportSession.h"
#include "export/session/PreviewQuickD3D11ExportSession.h"
#include "core/scene/PreviewVisualAidLayerState.h"

#include <QCoreApplication>
#include <QTextStream>
#include <cmath>

using namespace miacode::preview::scene;
namespace {
bool require(bool condition, const char* message)
{
    if (!condition) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return condition;
}
bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

bool verifyPairedSnapshot()
{
    VideoExportSnapshot source;
    source.chartTextUtf8 = QStringLiteral("&title=A\n&first=0.25\n&lv_5=12\n&inote_5=(120){4}1,2,\nE\n");
    source.difficultyId = 5;
    source.outputPath = QStringLiteral("pair.mp4");
    source.contentDurationSeconds = 4.0;
    source.intro.enabled = true;
    source.showMeasureLines = true;
    source.infoStyle = QStringLiteral("auto");
    source.effects.beat = {true, 0, 56};
    source.effects.beatTrigger = miacode::preview_video::PreviewEffects::Drop;
    source.effects.beatInterval = 2.0;
    source.editorBeatDrops = miacode::chart_preview::MediaRanges{{0.5, 1.8}, {2.1, 3.25}};
    source.effects.trail = {true, 1, 82};
    bool ok = require(!source.toJson().contains(QStringLiteral("second_chart")),
        "single-chart snapshots keep their original wire format");
    source.secondChartPath = QStringLiteral("B/maidata.txt");
    source.secondDifficultyId = 4;
    source.secondChartTextUtf8 = QStringLiteral(
        "&title=B\n&des=B designer\n&first=1.5\n&lv_4=11\n&inote_4=(60){4}5,6,7,8,\nE\n");
    VideoExportSnapshot restored;
    VideoExportTask task;
    QString error;
    if (!require(VideoExportSnapshot::fromJson(source.toJson(), &restored, &error)
        && buildVideoExportTaskFromSnapshot(restored, &task, &error) && task.secondChart,
        "worker can rebuild the second difficulty entirely from frozen text")) return false;
    {
        auto onlyDrop = source;
        onlyDrop.effects = {};
        onlyDrop.effects.dropSpectrum = {true, miacode::preview_video::PreviewEffects::Peaks, 80};
        onlyDrop.effects.dropFlash = {true, 0, 45};
        onlyDrop.secondEditorBeatDrops = miacode::chart_preview::MediaRanges{{0.2, 1.2}};
        VideoExportSnapshot frozen;
        VideoExportTask pair;
        ok &= require(VideoExportSnapshot::fromJson(onlyDrop.toJson(), &frozen, &error)
            && buildVideoExportTaskFromSnapshot(frozen, &pair, &error) && pair.secondChart
            && pair.effects == onlyDrop.effects && pair.beatDrops == *onlyDrop.editorBeatDrops
            && pair.secondChart->beatDrops == *onlyDrop.secondEditorBeatDrops,
            "standalone Drop effects carry independent media windows through the worker snapshot");
    }
    const auto& b = *task.secondChart;
    ok &= require(!task.combineDuoAchievement, "the default keeps separate achievements");
    {
        auto combined = source;
        combined.combineDuoAchievement = true;
        combined.secondChartTextUtf8.append(QStringLiteral("&inote_5=(120){4}1,\nE\n"));
        VideoExportSnapshot wire;
        VideoExportTask pair;
        ok &= require(VideoExportSnapshot::fromJson(combined.toJson(), &wire, &error)
            && buildVideoExportTaskFromSnapshot(wire, &pair, &error) && pair.combineDuoAchievement
            && pair.secondChart && pair.secondDifficultyId == 4 && pair.secondChart->noteMarkers.size() == 4,
            "combined achievement and B slot survive the wire even if B also contains the A slot");
        combined.secondChartPath.clear();
        ok &= require(VideoExportSnapshot::fromJson(combined.toJson(), &wire, &error)
            && buildVideoExportTaskFromSnapshot(wire, &pair, &error) && !pair.combineDuoAchievement && !pair.secondChart,
            "single-chart snapshots never inherit the dual rate option");
        PreviewProgressStatsCache left;
        PreviewProgressStatsCache right;
        auto hit = task.noteMarkers.first();
        hit.isBreak = true;
        left.rebuild({hit});
        hit.second = 2.0;
        right.rebuild({b.noteMarkers.first(), hit});
        const auto rate = [&](double second) {
            return combinedDuoAchievement(left.hudStatsAt(second), right.hudStatsAt(second));
        };
        ok &= require(near(rate(0), 0.0) && near(rate(1), 101.0)
            && near(rate(1.75), 101.0 + 100.0 / 6.0) && near(rate(3), 202.0) && near(rate(1), 101.0),
            "A+B adds independent realtime DX rates and break bonuses, including after a backwards seek");
        PreviewHudStats excessive;
        excessive.deluxeRate = 102.0;
        ok &= require(near(combinedDuoAchievement(excessive, excessive), 202.0), "the total never exceeds 202 percent");
    }
    ok &= require(task.beatDrops == *source.editorBeatDrops && b.beatDrops.isEmpty(),
        "Drop uses frozen media seconds without applying the first offset twice or leaking across players");
    {
        auto external = source;
        external.effects.beatTrigger = miacode::preview_video::PreviewEffects::Smart;
        external.editorBeatDrops = miacode::chart_preview::MediaRanges{{0.25, 1.25}};
        external.secondChartTextUtf8 = QStringLiteral(
            "&first=1.5\n&lv_4=11\n&inote_4=(60){4}\n|| Drop Start\n5,\n|| Drop End\n"
            "6,\n||Drop\n7,8,\n||dRoP\nE\n");
        VideoExportSnapshot wire;
        VideoExportTask rebuilt;
        ok &= require(external.toJson().value("render").toObject().value("beat_drop").isObject()
            && VideoExportSnapshot::fromJson(external.toJson(), &wire, &error)
            && buildVideoExportTaskFromSnapshot(wire, &rebuilt, &error) && rebuilt.secondChart
            && rebuilt.beatDrops == *external.editorBeatDrops
            && rebuilt.secondChart->beatDrops == miacode::chart_preview::MediaRanges{{1.5, 2.5}, {3.5, 5.5}},
            "Smart reads legacy single-object snapshots and independent partner comment pairs");
        auto stored = source;
        stored.secondChartTextUtf8.prepend(QStringLiteral(
            "&miacode_drop_start_4=1.75\n&miacode_drop_end_4=3.5\n&miacode_drop_source_4=manual\n"));
        VideoExportTask pair;
        ok &= require(buildVideoExportTaskFromSnapshot(stored, &pair, &error) && pair.secondChart
            && pair.secondChart->beatDrops == miacode::chart_preview::MediaRanges{{1.75, 3.5}},
            "external charts use their own stored Drop");
        stored.secondEditorBeatDrops = miacode::chart_preview::MediaRanges{};
        VideoExportSnapshot cleared;
        ok &= require(VideoExportSnapshot::fromJson(stored.toJson(), &cleared, &error)
            && buildVideoExportTaskFromSnapshot(cleared, &pair, &error) && pair.secondChart
            && pair.secondChart->beatDrops.isEmpty(), "a cleared Drop stays empty after serialization");
    }
    ok &= require(restored.effects == source.effects && task.effects == source.effects,
        "paired export freezes one effects configuration for both charts");
    ok &= require(task.secondChartPath == source.secondChartPath && task.secondDifficultyId == 4
        && task.secondChartTextUtf8 == source.secondChartTextUtf8
        && task.chartTitle == QStringLiteral("A") && b.chartTitle == QStringLiteral("B")
        && b.chartDesigner == QStringLiteral("B designer") && b.chartDifficultyLabel.endsWith(QStringLiteral("11"))
        && task.infoStyle == source.infoStyle && task.intro.enabled,
        "the paired HUDs keep distinct metadata and share the selected style and intro");
    ok &= require(task.noteMarkers.size() == 2 && b.noteMarkers.size() == 4
        && near(task.noteMarkers.first().second, 0.25) && near(b.noteMarkers.first().second, 1.5)
        && near(b.noteMarkers.last().second, 4.5) && near(task.contentDurationSeconds, 7.5)
        && !b.measureLineSeconds.isEmpty() && near(b.measureLineSeconds.first(), 1.5)
        && !b.timingPoints.isEmpty() && near(b.timingPoints.first().second, 1.5)
        && b.muriAnalysisReport.sourceSignature != task.muriAnalysisReport.sourceSignature,
        "each side has its own offset, beat grid and analysis, and the later side gets its full tail");
    source.secondChartExtendToEnd = false;
    source.contentDurationSeconds = 1.0;
    ok &= require(VideoExportSnapshot::fromJson(source.toJson(), &restored, &error)
        && buildVideoExportTaskFromSnapshot(restored, &task, &error)
        && near(task.contentDurationSeconds, 1.0) && task.intro.enabled,
        "a trimmed end is preserved even when the selection starts at zero");
    source.secondChartExtendToEnd = true;
    source.fullRangeExport = false;
    source.exportStartSeconds = 1.5;
    ok &= require(buildVideoExportTaskFromSnapshot(source, &task, &error)
        && near(task.exportStartSeconds, 1.5) && near(task.contentDurationSeconds, 1.0),
        "partial exports keep the same window on both sides");
    {
        auto vig = source;
        vig.chartTextUtf8.replace(QStringLiteral("1,2,"), QStringLiteral("1,\n||Vig\n2,,,,\n||Vig\n"));
        vig.secondChartTextUtf8.replace(QStringLiteral("5,6,"), QStringLiteral("\n||VIG IN\n5,6,\n||VIG OUT\n"));
        VideoExportTask cut;
        if (!require(VideoExportSnapshot::fromJson(vig.toJson(), &restored, &error)
            && buildVideoExportTaskFromSnapshot(restored, &cut, &error) && cut.secondChart,
            "VIG is rebuilt from each frozen chart")) return false;
        PreviewFrameState aFrame, bFrame;
        applyVideoExportChartData(aFrame, cut, cut.infoStyle, {}, {});
        applyVideoExportChartData(bFrame, *cut.secondChart, cut.infoStyle, {}, {});
        aFrame.playheadSeconds = bFrame.playheadSeconds = cut.exportStartSeconds;
        ok &= require(near(aFrame.vigOpacity(), 0) && near(bFrame.vigOpacity(), 1),
            "a cut preserves earlier focus while B starts its fade at its own first offset");
        bFrame.playheadSeconds += 0.5;
        ok &= require(near(bFrame.vigOpacity(), 0.5), "B uses its own tempo without visible notes");
    }
    source.secondChartTextUtf8.replace(QStringLiteral("&first=1.5"), QStringLiteral("&first=NaN"));
    ok &= require(!buildVideoExportTaskFromSnapshot(source, &task, &error) && error.startsWith(QStringLiteral("B:")),
        "invalid B timing is diagnosed instead of rendering a single chart");
    source.secondChartTextUtf8.clear();
    ok &= require(!VideoExportSnapshot::fromJson(source.toJson(), &restored, &error),
        "a damaged second_chart must never fall back to opening files in the worker");
    return ok;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool ok = verifyPairedSnapshot();
    VideoExportSnapshot source;
    source.chartTextUtf8 = QStringLiteral("&title=Visual Aid Spec\n&first=1.25\n&clock_count=3\n&lv_5=12\n"
        "&inote_5=(120){8}1,1,1,\n(240){8}1,1,1,1,1,1,1,1,1,1,\nE\n");
    source.difficultyId = 5;
    source.originalChartPath = QStringLiteral("C:/synthetic/maidata.txt");
    source.outputPath = QStringLiteral("C:/synthetic/out.mp4");
    source.contentDurationSeconds = 2.0;
    source.exportStartSeconds = 1.5;
    source.fullRangeExport = false;
    source.muriRenderOptions.renderMode = RenderMode::Debug;
    source.showMeasureLines = true;
    source.showJudgementSkeleton = true;
    source.showSlideJudgementTiming = true;
    source.slideTimingFromLaunchBeat = true;
    source.slideTimingEarlyPerfectFromHead = true;
    source.slideTimingAlwaysGradient = true;
    source.effects.trail = {false, 1, 20};
    source.effects.judge = {true, 0, 78};
    source.effects.beat = {true, 0, 34};
    source.effects.dropSpectrum = {false, miacode::preview_video::PreviewEffects::Ribbon, 35};
    source.starFadeTiming = -0.6;
    source.measureLineMode = 0;
    source.measureLineCustomBeats = 9;
    source.clockCountEnabled = false;
    source.videoWatermark = {true, QStringLiteral("署名 @Video"), 72};
    VideoExportSnapshot restored;
    QString error;
    ok &= require(VideoExportSnapshot::fromJson(source.toJson(), &restored, &error), "snapshot restores");
    ok &= require(restored.showMeasureLines && restored.showJudgementSkeleton && restored.showSlideJudgementTiming && restored.slideTimingFromLaunchBeat && restored.slideTimingEarlyPerfectFromHead
        && restored.slideTimingAlwaysGradient
        && restored.measureLineMode == 0 && restored.measureLineCustomBeats == 9,
        "both independent visibility flags and measure settings survive snapshot transport");
    VideoExportTask task;
    ok &= require(buildVideoExportTaskFromSnapshot(restored, &task, &error), "worker rebuilds visual-aid task");
    ok &= require(task.effects == source.effects && restored.effects == source.effects,
        "the worker receives enabled effects and the retained settings of disabled effects");
    ok &= require(near(restored.starFadeTiming, -0.6) && near(task.starFadeTiming, -0.6), "worker retains star fade timing");
    ok &= require(task.videoWatermark.enabled && task.videoWatermark.text == source.videoWatermark.text
        && task.videoWatermark.fontSize == 72, "worker receives the captured watermark text and size");
    ok &= require(task.measureLineSeconds.size() == 3 && near(task.measureLineSeconds[0], 1.25)
        && near(task.measureLineSeconds[1], 2.375) && near(task.measureLineSeconds[2], 3.125),
        "partial export retains chart-zero beat phase, offset and BPM integration");
    ok &= require(task.muriRenderOptions.renderMode == RenderMode::Debug,
        "the worker retains black-background rendering");
    VideoExportSnapshot plainSource = restored;
    plainSource.muriAnalysisEnabled = false;
    VideoExportSnapshot plainWire;
    VideoExportTask plainTask;
    ok &= require(VideoExportSnapshot::fromJson(plainSource.toJson(), &plainWire, &error)
        && buildVideoExportTaskFromSnapshot(plainWire, &plainTask, &error)
        && !plainTask.muriAnalysisEnabled && plainTask.muriAnalysisReport.sourceSignature.isEmpty()
        && plainTask.muriRenderOptions.renderMode == RenderMode::Native && !plainTask.muriRenderOptions.playAnalysisEnabled
        && !plainTask.muriRenderOptions.showChartReviewSlideJudgeOverlay && plainTask.showHandOrderAnnotations
        && !task.muriAnalysisReport.sourceSignature.isEmpty(), "plain export skips analysis and retains annotated notes");
    VideoExportTask templateTarget;
    ok &= require(miacode::video_export::applyVideoExportTemplateSettings(
        miacode::video_export::videoExportTemplateSettings(plainTask), &templateTarget) && !templateTarget.muriAnalysisEnabled,
        "named templates carry the Muri opt-out");
    ok &= require(task.slideTimingAlwaysGradient && templateTarget.slideTimingAlwaysGradient,
        "worker tasks and named templates retain the gradient independently of the legacy full-bright flag");
    auto oldTemplate = miacode::video_export::videoExportTemplateSettings(task);
    oldTemplate.remove(QStringLiteral("slideTimingAlwaysGradient"));
    VideoExportTask legacyTarget = task;
    ok &= require(miacode::video_export::applyVideoExportTemplateSettings(oldTemplate, &legacyTarget)
        && !legacyTarget.slideTimingAlwaysGradient && legacyTarget.slideTimingFromLaunchBeat
        && legacyTarget.slideTimingEarlyPerfectFromHead, "an older template restores its original launch behaviour");
    oldTemplate.insert(QStringLiteral("slideTimingAlwaysGradient"), QStringLiteral("true"));
    ok &= require(!miacode::video_export::applyVideoExportTemplateSettings(oldTemplate, &legacyTarget)
        && !legacyTarget.slideTimingAlwaysGradient, "a non-boolean gradient setting is rejected atomically");
    miacode::video_export::copyVideoExportUserSettings(templateTarget, &plainTask);
    ok &= require(!plainTask.muriAnalysisEnabled && miacode::video_export::applyVideoExportTemplateSettings(
        miacode::video_export::videoExportTemplateSettings(task), &plainTask) && plainTask.muriAnalysisEnabled,
        "selecting a traditional template restores analysis after a plain part");
    ok &= require(task.clockCount == 3 && !task.clockCountEnabled,
        "visual measure length leaves the existing count-in value and audio gate intact");
    VideoExportSnapshot meteredSource = restored;
    meteredSource.chartTextUtf8 = QStringLiteral("&first=0.25\n&clock_count=4\n&whole_time_signature=3/4\n"
        "&lv_5=12\n&inote_5=(120){4},,,,|| 3/8\n{8},,,1,\nE\n");
    VideoExportTask meteredTask;
    ok &= require(buildVideoExportTaskFromSnapshot(meteredSource, &meteredTask, &error)
        && meteredTask.measureLineSeconds == QVector<double>({0.25, 1.75, 2.25, 3.0})
        && meteredTask.clockCount == 4,
        "worker uses the active chart meter for rings and the separate clock_count for audio");
    VideoExportTask other;
    other.showMeasureLines = false;
    other.showJudgementSkeleton = false;
    miacode::video_export::copyVideoExportUserSettings(task, &other);
    ok &= require(near(other.starFadeTiming, -0.6), "difficulty reseeding retains star fade timing");
    ok &= require(other.showMeasureLines && other.showJudgementSkeleton && other.showSlideJudgementTiming && other.slideTimingFromLaunchBeat && other.slideTimingEarlyPerfectFromHead
        && other.slideTimingAlwaysGradient && other.measureLineCustomBeats == 9,
        "difficulty reseeding retains explicit export toggles");

    VideoExportSnapshot breakdownSource = source;
    breakdownSource.muriRenderOptions.renderMode = RenderMode::HandOrderBreakdown;
    breakdownSource.showHandOrderAnnotations = true;
    VideoExportSnapshot breakdownSnapshot;
    VideoExportTask breakdownTask;
    ok &= require(VideoExportSnapshot::fromJson(breakdownSource.toJson(), &breakdownSnapshot, &error)
        && buildVideoExportTaskFromSnapshot(breakdownSnapshot, &breakdownTask, &error)
        && breakdownTask.muriRenderOptions.renderMode == RenderMode::HandOrderBreakdown
        && breakdownTask.showHandOrderAnnotations, "worker retains breakdown mode and annotated rendering");

    QJsonObject legacyJson = source.toJson();
    QJsonObject render = legacyJson.value(QStringLiteral("render")).toObject();
    for (const char* key : {"show_measure_lines", "show_judgement_skeleton", "show_slide_judgement_timing", "slide_timing_from_launch_beat", "slide_timing_early_perfect_from_head", "slide_timing_always_gradient", "measure_line_mode", "measure_line_custom_beats"})
        render.remove(QLatin1String(key));
    render.remove(QStringLiteral("video_watermark"));
    render.remove(QStringLiteral("effects"));
    legacyJson.insert(QStringLiteral("render"), render);
    VideoExportSnapshot legacy;
    legacy.effects = source.effects;
    ok &= require(VideoExportSnapshot::fromJson(legacyJson, &legacy, &error)
        && !legacy.showMeasureLines && !legacy.showJudgementSkeleton && !legacy.showSlideJudgementTiming && !legacy.slideTimingFromLaunchBeat && !legacy.slideTimingEarlyPerfectFromHead
        && !legacy.slideTimingAlwaysGradient && legacy.measureLineCustomBeats == 4,
        "legacy snapshots default visual aids off and custom X to four");
    ok &= require(!legacy.videoWatermark.enabled, "legacy snapshots default video watermark off");
    ok &= require(legacy.effects == miacode::preview_video::PreviewEffects{},
        "legacy snapshots reset all optional effects even when reusing a snapshot");
    auto invalidSnapshot = source.toJson();
    auto invalidRender = invalidSnapshot.value("render").toObject();
    invalidRender.insert("effects", QJsonObject{{"judge", QJsonObject{{"enabled", 1}}}});
    invalidSnapshot.insert("render", invalidRender);
    ok &= require(!VideoExportSnapshot::fromJson(invalidSnapshot, &legacy, &error)
        && error.contains("effects") && legacy.effects == miacode::preview_video::PreviewEffects{}
        && !legacy.showMeasureLines, "a malformed effect must not partially replace a worker snapshot");
    render.insert(QStringLiteral("measure_line_custom_beats"), -8);
    render.insert(QStringLiteral("measure_line_mode"), 85);
    legacyJson.insert(QStringLiteral("render"), render);
    ok &= require(VideoExportSnapshot::fromJson(legacyJson, &legacy, &error)
        && legacy.measureLineCustomBeats == 4 && legacy.measureLineMode == 0,
        "invalid wire measure settings normalize before reaching the worker");

    PreviewFrameState frame;
    frame.measureLineSeconds = task.measureLineSeconds;
    frame.render.showMeasureLines = task.showMeasureLines;
    frame.render.showJudgementSkeleton = task.showJudgementSkeleton;
    frame.render.showSlideJudgementTiming = task.showSlideJudgementTiming;
    frame.render.slideTimingFromLaunchBeat = task.slideTimingFromLaunchBeat;
    frame.render.slideTimingEarlyPerfectFromHead = task.slideTimingEarlyPerfectFromHead;
    frame.render.slideTimingAlwaysGradient = task.slideTimingAlwaysGradient;
    frame.render.effects = task.effects;
    frame.render.starFadeTiming = task.starFadeTiming;
    PreviewQuickExportSession gl;
    PreviewQuickD3D11ExportSession d3d;
    gl.setFrameState(frame);
    d3d.setFrameState(frame);
    // A live edit after capture must not alter either export session.
    frame.render.showMeasureLines = false;
    frame.render.showJudgementSkeleton = false;
    frame.render.showSlideJudgementTiming = false;
    frame.render.slideTimingFromLaunchBeat = false;
    frame.render.slideTimingEarlyPerfectFromHead = false;
    frame.render.slideTimingAlwaysGradient = false;
    frame.render.effects = {};
    frame.render.starFadeTiming = 1.0;
    frame.measureLineSeconds.clear();
    for (double second : {2.2, 2.375, 2.4, 2.2}) {
        gl.applyExportFrameTick(second, false, false, false, 0, 60);
        d3d.applyExportFrameTick(second, false, false, false, 0, 60);
        for (const auto* captured : {&gl.frameState(), &d3d.frameState()}) {
            ok &= require(captured->render.showMeasureLines && captured->render.showJudgementSkeleton && captured->render.showSlideJudgementTiming && captured->render.slideTimingFromLaunchBeat && captured->render.slideTimingEarlyPerfectFromHead
                && captured->render.slideTimingAlwaysGradient
                && captured->render.effects == source.effects
                && near(captured->render.starFadeTiming, source.starFadeTiming)
                && captured->measureLineSeconds == task.measureLineSeconds && near(captured->playheadSeconds, second),
                "both explicit-frame export sessions retain captured aid settings through ticks and backward seeks");
        }
    }
    // The intro's display settings travel with the worker snapshot. Keep the
    // body outline and its explicit debug settings independent of that copy.
    source.fullRangeExport = true;
    source.exportStartSeconds = 0.0;
    source.intro.enabled = true;
    source.intro.pvPreview = true;
    source.intro.chartPreview = true;
    source.intro.chartOutline = ChartIntroOutline{PreviewOutlineVariant::JudgeAreaLabeled, {}};
    source.outlineVariant = PreviewOutlineVariant::Point;
    source.backgroundBrightnessInner = 0.73;
    source.backgroundBrightnessOuter = 0.21;
    source.backgroundScaleMode = PreviewBackgroundScaleMode::InnerCircleFitOuterFill;
    VideoExportTask introTask;
    ok &= require(VideoExportSnapshot::fromJson(source.toJson(), &restored, &error)
        && buildVideoExportTaskFromSnapshot(restored, &introTask, &error)
        && introTask.intro.chartOutline && introTask.intro.chartOutline->variant == PreviewOutlineVariant::JudgeArea
        && introTask.outlineVariant == PreviewOutlineVariant::Point
        && introTask.muriRenderOptions.renderMode == RenderMode::Debug
        && introTask.showJudgementSkeleton && introTask.showSlideJudgementTiming
        && near(introTask.backgroundBrightnessInner, 0.73)
        && near(introTask.backgroundBrightnessOuter, 0.21)
        && introTask.backgroundScaleMode == PreviewBackgroundScaleMode::InnerCircleFitOuterFill,
        "the worker receives a non-numbered intro outline alongside the independent debug body settings");

    PreviewFrameState body;
    body.render.backgroundPolicy = BackgroundPolicy::OpaqueBlack;
    body.render.backgroundBrightnessInner = introTask.backgroundBrightnessInner;
    body.render.backgroundBrightnessOuter = introTask.backgroundBrightnessOuter;
    body.render.backgroundScaleMode = introTask.backgroundScaleMode;
    body.render.layoutSquareScale = 0.87;
    body.render.showJudgementSkeleton = true;
    body.render.showSlideJudgementTiming = true;
    body.render.showDebugInfo = true;
    body.render.showBpmHud = true;
    body.muriRenderOptions.renderMode = RenderMode::Debug;
    body.muriRenderOptions.showJudgeMarkers = true;
    body.muriRenderOptions.showTouchTrail = true;
    body.selectedNoteLocations.insert(12);
    body.touchPadAuthoringEnabled = true;
    auto introFrame = body;
    applyChartIntroPresentation(introFrame);
    ok &= require(introFrame.render.backgroundPolicy == BackgroundPolicy::Normal
        && introFrame.muriRenderOptions.renderMode == RenderMode::Native
        && near(introFrame.render.backgroundBrightnessInner, 0.73)
        && near(introFrame.render.backgroundBrightnessOuter, 0.21)
        && near(introFrame.render.layoutSquareScale, 0.87)
        && introFrame.render.backgroundScaleMode == body.render.backgroundScaleMode
        && !introFrame.render.showJudgementSkeleton && !introFrame.render.showSlideJudgementTiming
        && !introFrame.render.showDebugInfo && !introFrame.render.showTimestamp && !introFrame.render.showBpmHud
        && !introFrame.muriRenderOptions.showJudgeMarkers && !introFrame.muriRenderOptions.showTouchTrail
        && introFrame.selectedNoteLocations.isEmpty() && !introFrame.touchPadAuthoringEnabled,
        "the chart-intro presentation keeps normal background geometry and removes editor overlays");
    ok &= require(body.render.backgroundPolicy == BackgroundPolicy::OpaqueBlack
        && body.render.showDebugInfo && body.render.showJudgementSkeleton
        && body.render.showTimestamp && body.muriRenderOptions.showTouchTrail,
        "projecting a clean intro does not clear the body's selected debug aids");

    if (!ok && !error.isEmpty()) QTextStream(stderr) << error << Qt::endl;
    if (ok) QTextStream(stdout) << "video_export_visual_aids_spec ok" << Qt::endl;
    return ok ? 0 : 1;
}
