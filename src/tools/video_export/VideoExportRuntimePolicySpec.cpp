#include <QCoreApplication>
#include <QDir>
#include <QTemporaryFile>
#include <QTextStream>

#include <optional>

#include "export/video_export/VideoExportRuntimePolicy.h"
#include "export/video_export/VideoExportSettings.h"
#include "export/video_export/VideoExportSnapshot.h"
#include "export/video_export/VideoExportAudioRenderPlan.h"

namespace {

bool require(bool condition, const QString& message, QTextStream& err)
{
    if (!condition) {
        err << message << Qt::endl;
        return false;
    }
    return true;
}

bool verifyTemplateEffects(QTextStream& err)
{
    using namespace miacode::video_export;
    using miacode::preview_video::PreviewEffects;
    VideoExportTask source;
    if (!require(source.effects.beatTrigger == PreviewEffects::Smart && !source.effects.beat.enabled
            && VideoExportSnapshot{}.effects.beatTrigger == PreviewEffects::Smart,
            "Smart is the default trigger without enabling the effect", err)) return false;
    for (int trigger = 0; trigger <= 4; ++trigger) {
        PreviewEffects saved;
        if (!require(saved.applyJson({{"beat", QJsonObject{{"trigger", trigger}}}})
                && saved.applyJson({{"beat", QJsonObject{{"intensity", 75}}}})
                && saved.beatTrigger == trigger
                && saved.toJson().value("beat").toObject().value("trigger").toInt(-1) == trigger,
                "explicit triggers survive a partial edit with stable enum values", err)) return false;
    }
    source.fireworkStyle = PreviewFireworkStyle::Modern;
    source.fireworkBrightness = 1.2;
    source.effects.trail = {true, 1, 42};
    source.effects.judge = {false, 0, 90};
    source.effects.beat = {true, 0, 36};
    source.effects.beatTrigger = miacode::preview_video::PreviewEffects::Drop;
    source.effects.beatInterval = 0.5;
    auto edited = source.effects;
    if (!require(!edited.applyJson({{"beat", QJsonObject{{"interval", 0.0}, {"style", 1}}}})
            && !edited.applyJson({{"beat", QJsonObject{{"trigger", 5}}}})
            && edited == source.effects, "invalid beat settings rejected atomically", err)) return false;
    if (!require(edited.applyJson({{"beat", QJsonObject{{"style", 2}}}})
            && edited.beatTrigger == source.effects.beatTrigger && edited.beatInterval == 0.5
            && !edited.usesDrop() && !edited.usesBeatEvents(),
            "bars retain but ignore the selected trigger", err)) return false;
    source.effects.dropSpectrum = {true, miacode::preview_video::PreviewEffects::Ribbon, 52};
    source.effects.dropFlash = {true, 0, 24};
    auto invalidDrop = source.effects;
    if (!require(!invalidDrop.applyJson({{"dropSpectrum", QJsonObject{{"enabled", false}}},
            {"dropFlash", QJsonObject{{"style", 1}}}}) && invalidDrop == source.effects,
            "Drop effect changes are validated atomically", err)) return false;
    source.judgeEffectStyle = PreviewJudgeEffectStyle::Starry;
    source.tapJudgeTextDistance = PreviewTapJudgeTextDistance::Outer;
    source.slideEarlierSecondAndTextOnTop = !source.slideEarlierSecondAndTextOnTop;
    source.centerDisplayMode = miacode::preview_gameplay::CenterDisplayMode::Combo;
    source.muriRenderOptions.showChartReviewSlideJudgeOverlay = false;
    source.muriRenderOptions.showChartReviewTapJudgeOverlay = true;
    source.muriRenderOptions.showChartReviewBreakJudgeOverlay = true;
    source.muriRenderOptions.showChartReviewTouchJudgeOverlay = true;
    const auto settings = videoExportTemplateSettings(source);
    const auto matches = [&source](const VideoExportTask& task) {
        return task.fireworkStyle == source.fireworkStyle && task.fireworkBrightness == source.fireworkBrightness
            && task.effects == source.effects
            && task.judgeEffectStyle == source.judgeEffectStyle && task.tapJudgeTextDistance == source.tapJudgeTextDistance
            && task.slideEarlierSecondAndTextOnTop == source.slideEarlierSecondAndTextOnTop
            && task.centerDisplayMode == source.centerDisplayMode
            && !task.muriRenderOptions.showChartReviewSlideJudgeOverlay
            && task.muriRenderOptions.showChartReviewTapJudgeOverlay
            && task.muriRenderOptions.showChartReviewBreakJudgeOverlay
            && task.muriRenderOptions.showChartReviewTouchJudgeOverlay;
    };
    VideoExportTask restored;
    restored.muriRenderOptions.renderMode = RenderMode::Debug;
    if (!require(applyVideoExportTemplateSettings(settings, &restored) && matches(restored)
            && restored.muriRenderOptions.renderMode == RenderMode::Debug, "template effect round-trip", err)) return false;
    VideoExportTask reseeded;
    copyVideoExportUserSettings(restored, &reseeded);
    if (!require(matches(reseeded) && reseeded.muriRenderOptions.renderMode == RenderMode::Native,
            "difficulty change copies effects without changing analysis mode", err)) return false;
    auto oldBars = settings;
    oldBars.insert("effects", QJsonObject{{"dropSpectrum", QJsonObject{{"enabled", true}, {"intensity", 63}}}});
    if (!require(applyVideoExportTemplateSettings(oldBars, &restored)
            && restored.effects.dropSpectrum.enabled && restored.effects.dropSpectrum.style == 0
            && restored.effects.dropSpectrum.intensity == 63 && !restored.effects.dropFlash.enabled,
            "missing style defaults to original bars even when replacing a ribbon template", err)) return false;
    auto legacy = settings;
    legacy.remove("effects");
    legacy.remove("fireworkStyle");
    legacy.remove("judgeEffectTap");
    restored.muriRenderOptions.showChartReviewTapJudgeOverlay = false;
    if (!require(applyVideoExportTemplateSettings(legacy, &restored)
            && restored.effects == miacode::preview_video::PreviewEffects{}
            && restored.fireworkStyle == PreviewFireworkStyle::Modern
            && !restored.muriRenderOptions.showChartReviewTapJudgeOverlay,
            "legacy templates clear optional effects and preserve unrelated skin choices", err)) return false;
    auto oldBeat = settings;
    oldBeat.insert("effects", QJsonObject{{"beat", QJsonObject{{"enabled", true}}}});
    restored = source;
    if (!require(applyVideoExportTemplateSettings(oldBeat, &restored)
            && restored.effects.beatTrigger == PreviewEffects::Smart && restored.effects.usesBeatEvents(),
            "templates missing the trigger use Smart", err)) return false;
    oldBeat.insert("effects", QJsonObject{{"beat", QJsonObject{{"trigger", 0}}}});
    if (!require(applyVideoExportTemplateSettings(oldBeat, &restored)
            && restored.effects.beatTrigger == PreviewEffects::Continuous,
            "an explicit zero in a template remains Continuous", err)) return false;
    auto partial = settings;
    partial.insert("effects", QJsonObject{{"judge", QJsonObject{{"enabled", true}}}});
    restored = source;
    miacode::preview_video::PreviewEffects expected;
    expected.judge.enabled = true;
    if (!require(applyVideoExportTemplateSettings(partial, &restored) && restored.effects == expected,
            "a partial template applies over defaults without inheriting other effects", err)) return false;
    for (const auto& invalid : {QJsonValue(QJsonValue::Null), QJsonValue(false),
                                QJsonValue(QJsonObject{{"dropSpectrum", QJsonObject{{"style", 3}}}}),
                                QJsonValue(QJsonObject{{"trail", QJsonObject{{"enabled", true}}},
                                                       {"beat", QJsonObject{{"intensity", 101}}}})}) {
        auto broken = settings;
        broken.insert("effects", invalid);
        restored.fireworkBrightness = 0.75;
        if (!require(!applyVideoExportTemplateSettings(broken, &restored)
                && restored.effects == expected && restored.fireworkBrightness == 0.75,
                "invalid optional effects leave the entire template target intact", err)) return false;
    }
    for (const auto& invalid : {QJsonValue(-1), QJsonValue(2), QJsonValue(0.5), QJsonValue(true),
                                QJsonValue(QStringLiteral("1")), QJsonValue(QJsonValue::Null)}) {
        auto broken = settings;
        broken.insert("fireworkStyle", invalid);
        VideoExportTask unchanged;
        if (!require(!applyVideoExportTemplateSettings(broken, &unchanged) && unchanged.fireworkBrightness == 1.0,
                "invalid firework style rejects the entire template", err)) return false;
    }
    auto broken = settings;
    broken.insert("judgeEffectTouch", 1);
    VideoExportTask unchanged;
    return require(!applyVideoExportTemplateSettings(broken, &unchanged)
            && unchanged.fireworkStyle == PreviewFireworkStyle::Standard
            && !unchanged.muriRenderOptions.showChartReviewTapJudgeOverlay,
            "malformed judgement toggle cannot partially apply", err);
}

bool verifyMixerThroughWorker(QTextStream& err)
{
    using namespace miacode::video_export;
    const auto fresh = PreviewAudioSettings::fromJson({});
    const auto saved = PreviewAudioSettings::fromJson({
        {"global_volume", 0.5}, {"answer_volume", 0.7}, {"tap_volume", 0.0}, {"tap_restore_volume", 0.6}});
    for (const auto& mix : {fresh, saved}) {
        for (const auto mode : {RenderMode::Native, RenderMode::SimulatedPlay}) {
            VideoExportSnapshot snapshot;
            snapshot.chartTextUtf8 = QStringLiteral("&title=Mix\n&lv_5=13\n&inote_5=(120){4},,1~r,\nE\n");
            snapshot.difficultyId = 5;
            snapshot.originalChartPath = QStringLiteral("C:/fixture/maidata.txt");
            snapshot.outputPath = QStringLiteral("C:/fixture/mix.mp4");
            snapshot.contentDurationSeconds = 3.0;
            snapshot.muriAnalysisEnabled = true;
            snapshot.muriRenderOptions.renderMode = mode;
            snapshot.audioSettings = mix;
            VideoExportSnapshot wire;
            VideoExportTask restored;
            VideoExportAudioRenderPlan plan;
            QString error;
            if (!require(VideoExportSnapshot::fromJson(snapshot.toJson(), &wire, &error)
                    && buildVideoExportTaskFromSnapshot(wire, &restored, &error)
                    && restored.muriRenderOptions.renderMode == mode && restored.audioSettings == mix
                    && buildVideoExportAudioRenderPlan(restored, &plan, &error),
                    QStringLiteral("preview and simulated play retain the complete mixer: %1").arg(error), err))
                return false;
            double answer = 0.0, tap = 0.0;
            for (const auto& sound : plan.scheduledSfxPlaybacks) {
                if (sound.kind == "answer") answer += sound.gain;
                if (sound.kind == "judge") tap += sound.gain;
            }
            if (!require(qAbs(answer - previewSfxVolumeForKind(mix, "answer")) < 1e-9
                    && qAbs(tap - previewSfxVolumeForKind(mix, "judge")) < 1e-9,
                    "export applies the preview gains once and respects muted taps", err)) return false;
        }
    }
    return true;
}

bool verifyNvencSize(QTextStream& err)
{
    using namespace miacode::video_export;
    VideoExportTask task;
    task.outputWidth = task.outputHeight = 1080;
    task.fps = 60;
    task.contentDurationSeconds = 18;
    task.audioBitrateKbps = 192;
    task.encoding.quality = VideoQualityLevel::High;
    for (int i = 0; i < 144; ++i) {
        TimelineNoteMarker tap;
        tap.type = QStringLiteral("tap");
        tap.second = i / 8.0;
        task.noteMarkers.append(tap);
    }
    const auto estimate = [&](const QString& codec = QStringLiteral("h264_nvenc")) {
        return qualityEstimateKbps(task, videoExportTiming(task), codec);
    };
    const auto high = estimate();
    if (!require(high > 9000 && high < 11500 && estimate("hevc_nvenc") < high
        && estimate("hevc_nvenc") > 0 && !estimate("libx264") && !estimate("h264_amf") && !estimate("h264_qsv"),
        "NVENC uses its own quality estimate for 144 taps in 20 seconds", err)) return false;
    task.encoding.quality = VideoQualityLevel::Standard;
    const auto standard = estimate();
    task.encoding.quality = VideoQualityLevel::Small;
    if (!require(estimate() < standard && standard < high, "ordered CQ presets", err)) return false;
    task.encoding.quality = VideoQualityLevel::High;
    QTemporaryFile pv(QDir::temp().filePath(QStringLiteral("size-XXXXXX.mp4")));
    if (!require(pv.open() && pv.resize(20'000'000), "synthetic PV size", err)) return false;
    task.backgroundMediaPath = pv.fileName();
    pv.close();
    const auto moving = estimate();
    if (!require(pv.open() && pv.resize(400'000), "resize synthetic PV", err)) return false;
    pv.close();
    if (!require(moving > high && estimate() > high && estimate() < moving,
                 "a small PV adds less than the full moving background estimate", err)) return false;
    task.includePv = false;
    if (!require(estimate() == high, "PV checkbox excludes moving background", err)) return false;
    task.includePv = true;
    task.muriRenderOptions.renderMode = RenderMode::Debug;
    if (!require(estimate() == high, "debug black suppresses PV motion", err)) return false;
    task.muriRenderOptions.renderMode = RenderMode::Native;
    task.backgroundMediaPath.clear();
    task.fps = 120;
    if (!require(estimate() > high && estimate() < high * 2, "frame rate scales sublinearly", err)) return false;
    task.fps = 60;
    task.fullRangeExport = false;
    task.contentDurationSeconds = 4;
    const auto busy = estimate();
    task.exportStartSeconds = 20;
    const auto quiet = estimate();
    TimelineNoteMarker hold;
    hold.type = QStringLiteral("hold");
    hold.second = 19;
    hold.endSecond = 22;
    task.noteMarkers.append(hold);
    if (!require(quiet < estimate() && estimate() < busy, "selection counts only visible activity", err)) return false;
    auto partner = std::make_shared<VideoExportChartData>();
    partner->noteMarkers = task.noteMarkers;
    task.secondChart = partner;
    const auto pair = estimate();
    partner->noteMarkers.clear();
    if (!require(estimate() < pair, "partner motion in its own viewport", err)) return false;
    task.secondChart.reset();
    task.fullRangeExport = true;
    task.exportStartSeconds = 0;
    task.intro.enabled = task.intro.pvPreview = task.intro.chartPreview = true;
    const auto early = estimate();
    task.intro.pvPreviewStartSeconds = 25;
    if (!require(estimate() < early, "chart intro samples its own segment", err)) return false;

    auto inputs = videoRateInputsForTask(task, videoExportTiming(task));
    inputs.encoder = QStringLiteral("h264_nvenc");
    inputs.audioBytes = 12345;
    for (const auto mode : {VideoRateMode::Quality, VideoRateMode::FileSize,
                            VideoRateMode::CappedBitrate, VideoRateMode::Bitrate}) {
        task.encoding.mode = mode;
        inputs.qualityEstimateKbps = 0;
        const auto original = planVideoRate(task.encoding, inputs);
        inputs.qualityEstimateKbps = high;
        const auto plan = planVideoRate(task.encoding, inputs);
        if (!require(plan.videoKbps == original.videoKbps && plan.control == original.control
                && plan.maxRateKbps == original.maxRateKbps && plan.bufSizeKbps == original.bufSizeKbps
                && plan.sizeLimitBytes == original.sizeLimitBytes && plan.valid == original.valid
                && (plan.estimatedBytes != original.estimatedBytes) == (mode == VideoRateMode::Quality),
                "size estimation cannot alter rate control or a non-quality estimate", err)) return false;
    }
    return true;
}

bool verifyPolicy(QTextStream& err)
{
    using miacode::video_export::shouldRequestOffscreenPboReadback;
    using miacode::video_export::shouldRetryVideoExportWorkerAfterCrash;

    using namespace miacode::video_export;
    VideoEncodingSettings settings;
    settings.mode = VideoRateMode::FileSize;
    settings.sizeLimitMb = 20;
    VideoRateInputs inputs;
    inputs.audioKbps = 128;
    for (int seconds : {3, 120, 180, 240, 480, 900}) {
        inputs.seconds = seconds;
        inputs.videoFrameCount = seconds * 60;
        const auto plan = planVideoRate(settings, inputs);
        const auto total = (plan.videoKbps * (seconds + 1) + 128 * seconds) * 125
            + estimatedMp4OverheadBytes(inputs.videoFrameCount, seconds);
        if (!require(plan.valid == (seconds != 900) && plan.sizeLimitBytes == 20'000'000
                && (!plan.valid || total <= plan.sizeLimitBytes), "review MP4 budget", err)) return false;
    }
    VideoExportTask part;
    part.fullRangeExport = false;
    part.exportStartSeconds = 25.0;
    part.contentDurationSeconds = 3.0;
    part.intro.enabled = false;
    const auto review = applyHandOrderVideoProfile(part, false);
    if (!require(review.valid && part.outputWidth == 480 && part.outputHeight == 480
            && part.fps == 60 && review.audioKbps == 128 && review.sizeLimitBytes == 20'000'000
            && !review.exceedsSizeLimit(20'000'000) && review.exceedsSizeLimit(20'000'001)
            && videoExportTiming(part).outputFrameCount == 270, "review includes partial-range lead-in", err))
        return false;
    const auto publish = applyHandOrderVideoProfile(part, true);
    if (!require(publish.valid && part.outputWidth == 1080 && part.outputHeight == 1080
            && part.fps == 60 && publish.audioKbps == 320 && part.encoding.videoBitrateKbps == 6000
            && !publish.exceedsSizeLimit(20'000'001) && !exceedsVideoBitrate(3'375'000, 270, 60, 6000)
            && exceedsVideoBitrate(3'375'001, 270, 60, 6000)
            && publish.maxRateKbps + publish.bufSizeKbps <= 6000
            && !exceedsVideoBitrate(750'000, 60, 60, 6000) && exceedsVideoBitrate(750'001, 60, 60, 6000),
            "publication limits both the full video and every one-second window", err))
        return false;
    part.contentDurationSeconds = 900.0;
    if (!require(!applyHandOrderVideoProfile(part, false).valid && part.audioBitrateKbps == 128,
            "switching back to review rejects overlong ranges before packaging", err)) return false;
    settings.mode = VideoRateMode::CappedBitrate;
    settings.videoBitrateKbps = 6000;
    inputs.audioKbps = 320;
    const auto plan = planVideoRate(settings, inputs);
    if (!require(plan.valid && plan.maxRateKbps <= 6000 && plan.audioKbps == 320
            && plan.videoKbps * inputs.seconds + plan.bufSizeKbps <= 6000 * inputs.seconds
            && plan.control == VideoRateControl::CappedBitrate, "publication video cap", err)) return false;
    for (const auto preset : {VideoRateMode::Quality, VideoRateMode::FileSize,
                              VideoRateMode::Bitrate, VideoRateMode::CappedBitrate}) {
        for (bool includePv : {true, false}) {
            VideoExportTask task;
            task.encoding.mode = preset;
            task.encoding.videoBitrateKbps = 7125;
            task.includePv = includePv;
            task.intro.pvPreview = true;
            task.intro.chartPreview = true;
            VideoExportTask restored;
            if (!require(applyVideoExportTemplateSettings(videoExportTemplateSettings(task), &restored)
                    && restored.encoding.mode == preset && restored.includePv == includePv
                    && restored.encoding.videoBitrateKbps == 7125 && restored.intro.chartPreview,
                QStringLiteral("the template preserves the PV toggle at every current preset"), err)) return false;
            VideoExportSnapshot snapshot;
            snapshot.chartTextUtf8 = QStringLiteral("&title=Codec spec\n&lv_5=13\n&inote_5=(120){4}1,\nE\n");
            snapshot.difficultyId = 5;
            snapshot.originalChartPath = QStringLiteral("C:/fixture/maidata.txt");
            snapshot.outputPath = QStringLiteral("C:/fixture/video.mp4");
            snapshot.contentDurationSeconds = 1.0;
            snapshot.encoding.mode = preset;
            snapshot.includePv = includePv;
            snapshot.encoding.videoBitrateKbps = 7125;
            VideoExportSnapshot wire;
            QString error;
            if (!require(VideoExportSnapshot::fromJson(snapshot.toJson(), &wire, &error)
                    && buildVideoExportTaskFromSnapshot(wire, &restored, &error)
                    && restored.encoding.mode == preset && restored.includePv == includePv
                    && restored.encoding.videoBitrateKbps == 7125,
                QStringLiteral("the worker receives size mode, target bitrate and independent PV: %1").arg(error), err))
                return false;
        }
    }
    VideoExportTask migrated;
    applyVideoExportPreferences({{"size_preset", "ultra_compact"}}, &migrated);
    if (!require(migrated.encoding.mode == VideoRateMode::Quality
            && migrated.encoding.quality == VideoQualityLevel::Small && migrated.includePv,
        QStringLiteral("old preferences follow the official quality migration without old PV or size behavior"), err)) return false;
    VideoExportSnapshot legacySnapshot;
    QJsonObject legacyWire{{"schema", "miacode_export_snapshot_v1"},
        {"chart", QJsonObject{{"difficulty_id", 5}, {"text_utf8", "&title=Legacy\n&lv_5=12\n&inote_5=(120){4}1,E\n"}}},
        {"export", QJsonObject{{"output_path", "C:/fixture/legacy.mp4"}, {"size_preset", "custom"}, {"target_video_bitrate_mbps", 6.25}}}};
    QString legacyError;
    if (!require(!VideoExportSnapshot::fromJson(legacyWire, &legacySnapshot, &legacyError),
        QStringLiteral("retired worker encoding fields fail explicitly rather than silently changing size semantics"), err)) return false;
    legacyWire.insert("export", QJsonObject{{"output_path", "C:/fixture/legacy.mp4"},
        {"rate_mode", "bitrate"}, {"video_bitrate_kbps", 6250}});
    if (!require(VideoExportSnapshot::fromJson(legacyWire, &legacySnapshot, &legacyError)
            && legacySnapshot.encoding.mode == VideoRateMode::Bitrate && legacySnapshot.encoding.videoBitrateKbps == 6250,
        QStringLiteral("container compatibility retains only the official current encoding fields"), err)) return false;
    legacyWire.insert("schema", "miacode_export_snapshot_v999");
    if (!require(!VideoExportSnapshot::fromJson(legacyWire, &legacySnapshot, &legacyError),
        QStringLiteral("unknown protocols remain rejected"), err)) return false;

    if (!require(
            shouldRequestOffscreenPboReadback(std::nullopt, std::nullopt),
            QStringLiteral("default export PBO policy should be enabled when no env override is set"),
            err)) {
        return false;
    }
    if (!require(
            shouldRequestOffscreenPboReadback(true, std::nullopt),
            QStringLiteral("ENABLE=1 should keep PBO requested"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRequestOffscreenPboReadback(false, std::nullopt),
            QStringLiteral("ENABLE=0 should disable PBO"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRequestOffscreenPboReadback(true, true),
            QStringLiteral("DISABLE=1 should override ENABLE=1"),
            err)) {
        return false;
    }
    if (!require(
            shouldRetryVideoExportWorkerAfterCrash(true, true, false, 1),
            QStringLiteral("CrashExit with PBO enabled should retry once"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRetryVideoExportWorkerAfterCrash(true, false, false, 1),
            QStringLiteral("CrashExit without PBO should not retry"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRetryVideoExportWorkerAfterCrash(false, true, false, 1),
            QStringLiteral("NormalExit failure should not retry"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRetryVideoExportWorkerAfterCrash(true, true, true, 1),
            QStringLiteral("Canceled crash should not retry"),
            err)) {
        return false;
    }
    if (!require(
            !shouldRetryVideoExportWorkerAfterCrash(true, true, false, 2),
            QStringLiteral("Crash retry should happen at most once"),
            err)) {
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream err(stderr);
    QTextStream out(stdout);

    if (!verifyTemplateEffects(err) || !verifyMixerThroughWorker(err) || !verifyNvencSize(err) || !verifyPolicy(err)) {
        return 1;
    }

    out << "video_export_runtime_policy_spec ok" << Qt::endl;
    return 0;
}
