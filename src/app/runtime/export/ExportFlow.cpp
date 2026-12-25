#include "app/services/HandOrderFeaturePreferences.h"
#include "app/services/VideoWatermarkPreferences.h"
#include "app/runtime/export/VideoExportHost.h"
#include "app/runtime/Shared.h"
#include "app/services/StickingPublicationMetadata.h"
#include "app/services/ChartZipExport.h"
#include "app/runtime/media/MediaJobsHost.h"
#include "app/runtime/document/DocumentSessionHost.h"
#include "app/runtime/playback/PlaybackCoordinator.h"
#include "app/runtime/shell/ShellHost.h"

#include "audio/QtPreviewSfxRuntime.h"
#include "core/chart/parser/SimaiParser.h"
#include "core/chart/ChartAssetPaths.h"
#include "core/video/AssetPaths.h"
#include "core/chart/ChartVersion.h"
#include "core/chart/document/ChartClockCount.h"
#include "core/chart/document/AdvancedMetadata.h"
#include "core/chart/model/TimelineMarkerOffset.h"
#include "app/runtime/ContentDurationConfig.h"
#include "common/DebugLog.h"
#include "common/DebugOptions.h"
#include "common/OperationLog.h"
#include "core/scene/PreviewSfxAssets.h"
#include "common/UiHangWatchdog.h"
#include "preview/runtime/PreviewRuntime.h"
#include "preview/stage_media/PreviewStageMediaHost.h"
#include "app/services/ExportPagePort.h"
#include "app/services/AutomaticChartPreparation.h"
#include "app/services/ChartBannerData.h"
#include "core/analysis/TimelineSlowRefresh.h"
#include "timeline/model/Model.h"
#include <QtConcurrentRun>
#include <QFutureWatcher>
#include <QPointer>
#include "app/services/AnimatedImageClipboard.h"
#include "core/analysis/MuriAnalyzer.h"
#include "core/analysis/MuriPanelEntries.h"
#include "export/video_export/VideoExportController.h"
#include "export/video_export/VideoExportGif.h"
#include "export/video_export/VideoExportSnapshot.h"
#include "export/video_export/VideoExportQuickRenderBackend.h"
#include "export/video_export/VideoExportSettings.h"

#include <QtCore>
#include <QtGui>

#include <algorithm>

using namespace miacode::runtime::shared;

namespace {
int difficultyIdFromCliToken(const QString& rawToken)
{
    const QString token = rawToken.trimmed().toUpper();
    if (token.isEmpty()) {
        return 0;
    }
    bool numericOk = false;
    const int numericId = token.toInt(&numericOk);
    if (numericOk && SimaiDocument::isDifficultyId(numericId)) {
        return numericId;
    }
    for (int id = 1; id <= 7; ++id) {
        if (SimaiDocument::difficultyShortName(id).compare(token, Qt::CaseInsensitive) == 0) {
            return id;
        }
        if (SimaiDocument::difficultyName(id).compare(token, Qt::CaseInsensitive) == 0) {
            return id;
        }
    }
    return 0;
}

QString resolveBatchChartPath(const QString& inputPath, bool annotated)
{
    const QString cleaned = QDir::cleanPath(inputPath.trimmed());
    if (cleaned.isEmpty()) {
        return QString();
    }

    const QFileInfo info(cleaned);
    if (info.isFile()) {
        return info.absoluteFilePath();
    }
    if (!info.isDir()) {
        return QString();
    }

    const QDir dir(info.absoluteFilePath());
    QStringList preferredNames{
        QStringLiteral("majdata.txt"),
        QStringLiteral("maidata.txt"),
        QStringLiteral("majdata.simai"),
        QStringLiteral("maidata.simai"),
        QStringLiteral("chart.txt"),
        QStringLiteral("chart.simai"),
    };
    if (annotated) preferredNames.prepend(QStringLiteral("maidata_sticking.txt"));
    else preferredNames.append(QStringLiteral("maidata_sticking.txt"));
    for (const QString& name : preferredNames) {
        const QString candidate = dir.filePath(name);
        if (QFileInfo::exists(candidate)) {
            return QDir::cleanPath(candidate);
        }
    }

    QStringList filters;
    filters << QStringLiteral("*.simai") << QStringLiteral("*.txt");
    const QStringList files = dir.entryList(filters, QDir::Files | QDir::Readable, QDir::Name);
    if (!files.isEmpty()) {
        return QDir::cleanPath(dir.filePath(files.constFirst()));
    }
    return QString();
}

QString readTextFileWithFallbackEncoding(const QString& path, bool* usedSystemEncoding)
{
    if (usedSystemEncoding != nullptr) {
        *usedSystemEncoding = false;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }

    const QByteArray bytes = file.readAll();
    if (bytes.startsWith("\xEF\xBB\xBF")) {
        return QString::fromUtf8(bytes.mid(3));
    }

    QStringDecoder utf8Decoder(QStringConverter::Utf8);
    const QString utf8Text = utf8Decoder.decode(bytes);
    if (!utf8Decoder.hasError()) {
        return utf8Text;
    }

    if (usedSystemEncoding != nullptr) {
        *usedSystemEncoding = true;
    }
    QStringDecoder systemDecoder(QStringConverter::System);
    return systemDecoder.decode(bytes);
}

QString normalizeLanguageToken(QString token)
{
    token = token.trimmed().toLower();
    token.replace('-', '_');
    return token;
}

bool systemLanguagePrefersChinese()
{
    static const bool prefersChinese = []() {
        const QStringList uiLanguages = QLocale::system().uiLanguages();
        for (const QString& language : uiLanguages) {
            const QString token = normalizeLanguageToken(language);
            if (token.startsWith(QStringLiteral("zh"))) {
                return true;
            }
            if (token.startsWith(QStringLiteral("en"))) {
                return false;
            }
        }
        return normalizeLanguageToken(QLocale::system().name()).startsWith(QStringLiteral("zh"));
    }();
    return prefersChinese;
}

QString systemL10n(const QString& en, const QString& zh)
{
    return systemLanguagePrefersChinese() ? zh : en;
}

QString localizeExportWorkerMessageForUiLanguage(const QString& rawMessage)
{
    const QString trimmed = rawMessage.trimmed();
    if (trimmed.isEmpty()) {
        return trimmed;
    }

    static const QRegularExpression renderProgressPattern(
        QStringLiteral("^Rendering frames and encoding\\.\\.\\.\\s+(\\d+)/(\\d+)$")
    );
    const QRegularExpressionMatch renderMatch = renderProgressPattern.match(trimmed);
    if (renderMatch.hasMatch()) {
        return qtTrId("dialog.video_export.progress.rendering_count")
            .arg(renderMatch.captured(1), renderMatch.captured(2));
    }

    if (trimmed == QLatin1String("Preparing SFX track...")) {
        return qtTrId("dialog.video_export.progress.preparing_audio");
    }
    if (trimmed == QLatin1String("Starting ffmpeg...")) {
        return qtTrId("dialog.video_export.progress.starting_ffmpeg");
    }
    if (trimmed == QLatin1String("Rendering frames and encoding...")) {
        return qtTrId("dialog.video_export.progress.rendering");
    }
    if (trimmed == QLatin1String("Finalizing encoded video stream...")) {
        return qtTrId("dialog.video_export.progress.finalizing_encode");
    }
    if (trimmed == QLatin1String("Repacking MP4 for fast start...")) {
        return qtTrId("dialog.video_export.progress.repacking");
    }
    if (trimmed == QLatin1String("Collecting export summary...")) {
        return qtTrId("dialog.video_export.progress.finishing");
    }
    if (trimmed == QLatin1String("Export completed.")) {
        return qtTrId("dialog.video_export.progress.done");
    }
    return rawMessage;
}


}  // namespace

void miacode::runtime::VideoExportHost::applySharedExportTaskSettings(const VideoExportTask& task)
{
    session_.state_.exportShowTimestamp_ = task.showTimestamp;
    session_.state_.previewSlideTimingFromLaunchBeat_ = task.slideTimingFromLaunchBeat;
    session_.state_.previewSlideTimingEarlyPerfectFromHead_ = task.slideTimingEarlyPerfectFromHead;
    session_.state_.previewSlideTimingAlwaysGradient_ = task.slideTimingAlwaysGradient;
    session_.state_.previewShowMeasureLines_ = task.showMeasureLines;
    session_.state_.previewShowJudgementSkeleton_ = task.showJudgementSkeleton;
    session_.state_.previewShowSlideJudgementTiming_ = task.showSlideJudgementTiming;
    session_.state_.previewMeasureLineMode_ = task.measureLineMode;
    session_.state_.previewMeasureLineCustomBeats_ = task.measureLineCustomBeats;
    session_.previewShowObjectStatsHud_ = false;
    session_.exportShowObjectStatsHud_ = task.showObjectStatsHud;
    session_.previewShowChartInfoHud_ = false;
    session_.exportShowChartInfoHud_ = task.showChartInfoHud;
    session_.exportShowBpmHud_ = task.showBpmHud;
    session_.exportShowCpsHud_ = task.showCpsHud;
    session_.exportShowMeterHud_ = task.showMeterHud;
    session_.exportShowModsHud_ = task.showModsHud;
    session_.previewBackgroundBrightnessOuter_ = qBound(0.0, task.backgroundBrightnessOuter, 1.0);
    session_.previewBackgroundBrightnessInner_ = qBound(0.0, task.backgroundBrightnessInner, 1.0);
    session_.previewLayoutSquareScale_ = miacode::preview_video::normalizedLayoutSquareScale(task.layoutSquareScale);
    session_.previewFireworkBrightness_ = task.fireworkBrightness;
    session_.state_.infoStyle_ = task.infoStyle;
    session_.state_.completionDisplay_ = task.completionDisplay;
    session_.previewFireworkStyle_ = task.fireworkStyle;
    session_.state_.previewEffects_ = task.effects;
    session_.previewSmoothBrightness_ = task.smoothBrightness;
    session_.previewBackgroundScaleMode_ = task.backgroundScaleMode;
    session_.previewTapFlowSpeed_ = miacode::preview_gameplay::normalizePreviewTimingFlowSpeed(task.tapFlowSpeed);
    session_.previewTouchFlowSpeed_ = miacode::preview_gameplay::normalizePreviewTimingFlowSpeed(task.touchFlowSpeed);
    session_.previewStarFadeTiming_ = miacode::preview_gameplay::normalizedStarFadeTiming(task.starFadeTiming);
    session_.previewSlideEarlierSecondAndTextOnTop_ = task.slideEarlierSecondAndTextOnTop;
    session_.previewTapJudgeTextDistance_ = task.tapJudgeTextDistance;
    session_.previewJudgeEffectStyle_ = task.judgeEffectStyle;

    if (session_.exportPreviewActive_ && task.outputWidth > 0 && task.outputHeight > 0) {
        session_.setPreviewCanvasAspectRatio(
            static_cast<double>(task.outputWidth) / static_cast<double>(task.outputHeight), false);
    }
    if (session_.exportPreviewActive_ && session_.previewStageMediaHost_ != nullptr)
        session_.previewStageMediaHost_->setExportIncludePv(task.includePv);
    session_.applyEffectivePreviewOutlineVariantToCanvas();
    session_.applyPreviewStageMediaRouteVisualSettings();
    if (session_.scene_ != nullptr) {
        session_.scene_->setShowTimestamp(session_.exportPreviewActive_ ? task.showTimestamp : session_.previewShowTimestamp_);
        session_.scene_->setShowHandOrderAnnotations(
            session_.exportPreviewActive_
                ? task.showHandOrderAnnotations
                : session_.previewShowHandOrderAnnotations_);
        session_.scene_->setShowHandOrderWatermark((!session_.exportPreviewActive_ || task.allowHandOrderWatermark)
            && miacode::hand_order_features::watermark());
        session_.scene_->setSlideJudgementTiming(task.showSlideJudgementTiming);
        session_.scene_->setSlideTimingFromLaunchBeat(task.slideTimingFromLaunchBeat);
        session_.scene_->setSlideTimingEarlyPerfectFromHead(task.slideTimingEarlyPerfectFromHead);
        session_.scene_->setSlideTimingAlwaysGradient(task.slideTimingAlwaysGradient);
        session_.scene_->setVisualAidSettings(task.showMeasureLines, task.showJudgementSkeleton,
            task.measureLineMode, task.measureLineCustomBeats);
        if (session_.exportPreviewActive_) {
            session_.scene_->setMuriRenderOptions(videoExportMuriOptions(task.muriAnalysisEnabled, session_.muriRenderOptions_));
            session_.scene_->setShowObjectStatsHud(task.showObjectStatsHud);
            session_.scene_->setShowChartInfoHud(task.showChartInfoHud);
            session_.scene_->setShowBpmHud(task.showBpmHud);
            session_.scene_->setShowCpsHud(task.showCpsHud);
            session_.scene_->setShowMeterHud(task.showMeterHud);
            session_.scene_->setShowModsHud(task.showModsHud);
        }
        session_.scene_->setCenterDisplayMode(session_.previewCenterDisplayMode_);
        session_.scene_->setBackgroundBrightnessOuter(session_.previewBackgroundBrightnessOuter_);
        session_.scene_->setBackgroundBrightnessInner(session_.previewBackgroundBrightnessInner_);
        session_.scene_->setLayoutSquareScale(session_.previewLayoutSquareScale_);
        session_.scene_->setFireworkBrightness(session_.previewFireworkBrightness_);
        session_.scene_->setFireworkStyle(session_.previewFireworkStyle_);
        session_.scene_->setEffects(session_.state_.previewEffects_);
        session_.playback_->refreshAudioSpectrum();
        session_.scene_->setSmoothBrightness(session_.previewSmoothBrightness_);
        session_.scene_->setBackgroundScaleMode(session_.previewBackgroundScaleMode_);
        session_.scene_->setTapFlowSpeed(session_.previewTapFlowSpeed_);
        session_.scene_->setTouchFlowSpeed(session_.previewTouchFlowSpeed_);
        session_.scene_->setStarFadeTiming(session_.previewStarFadeTiming_);
        session_.scene_->setSlideEarlierSecondAndTextOnTop(session_.previewSlideEarlierSecondAndTextOnTop_);
        session_.scene_->setTapJudgeTextDistance(session_.previewTapJudgeTextDistance_);
        session_.scene_->setJudgeEffectStyle(session_.previewJudgeEffectStyle_);
        session_.scene_->update();
    }

    session_.savePortableState();
    emit session_.applicationServices_.shellNotifications().presentationChanged();
    // These are the values Preview Settings shows; it is open to them only if told.
    emit session_.applicationServices_.shellNotifications().previewRenderSettingsChanged();
}

std::optional<ChartIntroOutline> miacode::runtime::VideoExportHost::chartIntroOutline() const
{
    return chartIntroOutlineForChart(session_.applicationServices_.workspace().document(),
        session_.state_.timeline_.latestTimelineNoteMarkers_);
}

ChartIntroOutline miacode::runtime::VideoExportHost::chartIntroOutlineForChart(
    const SimaiDocument& document, const QVector<TimelineNoteMarker>& markers) const
{
    const QJsonObject regular = session_.regularPreviewModeSettings();
    if (regular.value(QStringLiteral("outlineAutomatic")).toBool()) {
        const auto version = miacode::chart_version::detect(document, markers);
        return {PreviewOutlineVariant::Line, miacode::assets::customOutlinePathForFileName(version.outlineFileName())};
    }
    const auto variant = static_cast<PreviewOutlineVariant>(regular.value(QStringLiteral("outlineVariant"))
        .toInt(static_cast<int>(PreviewOutlineVariant::Line)));
    return {chartIntroOutlineVariant(variant),
        miacode::assets::customOutlinePathForFileName(regular.value(QStringLiteral("outlineCustomFile")).toString())};
}

VideoExportTask miacode::runtime::VideoExportHost::buildVideoExportRenderTask() const
{
    VideoExportTask task;
    task.muriRenderOptions = session_.muriRenderOptions_;
    task.staticTapOnSlideThresholdSeconds = static_cast<double>(session_.staticTapOnSlideThresholdMs_) / 1000.0;
    task.backgroundBrightnessOuter = session_.previewBackgroundBrightnessOuter_;
    task.backgroundBrightnessInner = session_.previewBackgroundBrightnessInner_;
    task.layoutSquareScale = session_.previewLayoutSquareScale_;
    task.fireworkBrightness = session_.previewFireworkBrightness_;
    task.fireworkStyle = session_.previewFireworkStyle_;
    task.effects = session_.state_.previewEffects_;
    task.smoothBrightness = session_.previewSmoothBrightness_;
    task.infoStyle = session_.state_.infoStyle_;
    task.completionDisplay = session_.state_.completionDisplay_;
    task.outlineAutomatic = session_.previewOutlineVariantUsesAutoSelection_;
    task.outlineVariant = session_.previewOutlineVariant_;
    // Pair the variant with its custom-outline path (same resolver the real export
    // snapshot uses) so the cover's chart-frame ring matches the video export.
    task.outlineImagePath = session_.resolvePreviewCustomOutlinePath();
    task.backgroundScaleMode = session_.previewBackgroundScaleMode_;
    task.tapFlowSpeed = session_.previewTapFlowSpeed_;
    task.touchFlowSpeed = session_.previewTouchFlowSpeed_;
    task.starFadeTiming = session_.previewStarFadeTiming_;
    task.slideEarlierSecondAndTextOnTop = session_.previewSlideEarlierSecondAndTextOnTop_;
    task.tapJudgeTextDistance = session_.previewTapJudgeTextDistance_;
    task.judgeEffectStyle = session_.previewJudgeEffectStyle_;
    task.showTimestamp = session_.state_.exportShowTimestamp_;
    task.showHandOrderAnnotations = session_.previewShowHandOrderAnnotations_;
    task.showHandOrderWatermark = miacode::hand_order_features::watermark();
    task.showMeasureLines = session_.state_.previewShowMeasureLines_;
    task.showJudgementSkeleton = session_.state_.previewShowJudgementSkeleton_;
    task.showSlideJudgementTiming = session_.state_.previewShowSlideJudgementTiming_;
    task.slideTimingFromLaunchBeat = session_.state_.previewSlideTimingFromLaunchBeat_;
    task.slideTimingEarlyPerfectFromHead = session_.state_.previewSlideTimingEarlyPerfectFromHead_;
    task.slideTimingAlwaysGradient = session_.state_.previewSlideTimingAlwaysGradient_;
    task.measureLineMode = session_.state_.previewMeasureLineMode_;
    task.measureLineCustomBeats = session_.state_.previewMeasureLineCustomBeats_;
    task.showObjectStatsHud = session_.exportShowObjectStatsHud_;
    task.showChartInfoHud = session_.exportShowChartInfoHud_;
    task.showBpmHud = session_.exportShowBpmHud_;
    task.showCpsHud = session_.exportShowCpsHud_;
    task.showMeterHud = session_.exportShowMeterHud_;
    task.showModsHud = session_.exportShowModsHud_;
    task.centerDisplayMode = session_.previewCenterDisplayMode_;
    return task;
}

namespace {

VideoExportTask assembleSeedTask(
    const SimaiDocument& document,
    VideoExportTask task,
    int difficultyId,
    const QString& chartPath,
    const QString& trackPath,
    const QString& skinDirectory,
    const QString& outlineImagePath,
    const QString& introSoundFileName,
    const PreviewAudioSettings& audioSettings,
    const PreviewTimingSettings& timingSettings,
    double trackDuration,
    const SimaiParseResult& parseResult,
    QVector<TimelineNoteMarker> noteMarkers,
    MuriAnalysisReport muriReport)
{
    const auto previewMarkerEndSecond = [](const TimelineNoteMarker& marker) {
        double markerEnd = qMax(marker.second, marker.endSecond);
        markerEnd = qMax(markerEnd, marker.slideTraceSecond);
        markerEnd = qMax(markerEnd, marker.availableSecond);
        for (double shootSecond : marker.slideSegmentShootSeconds) {
            markerEnd = qMax(markerEnd, shootSecond);
        }
        return qMax(0.0, markerEnd);
    };
    double lastMarkerEndSecond = 0.0;
    for (const TimelineNoteMarker& marker : noteMarkers) {
        lastMarkerEndSecond = qMax(lastMarkerEndSecond, previewMarkerEndSecond(marker));
    }
    // Unified content-duration policy = max(chartEnd + tail, music).
    const double unifiedExportEndSecond = miacode::content_duration::totalContentDurationSeconds(
        lastMarkerEndSecond, trackDuration);

    task.chartPath = chartPath;
    task.trackPath = trackPath;
    // The export page reads it to offer the PV-preview intro, the cover editor
    // to offer the chart-frame PV background (same resolution as the snapshot).
    task.backgroundMediaPath = miacode::chart_assets::resolveChartVideoPath(
        chartPath, document.videoPath);
    // Seed the skin dir so the dialog's "Export Cover" chart-frame renderer can
    // load the note sprites without building a full export snapshot.
    task.skinDirectory = skinDirectory;
    task.noteMarkers = std::move(noteMarkers);
    task.muriAnalysisReport = std::move(muriReport);
    task.audioSettings = audioSettings;
    task.timingSettings = timingSettings;
    task.introSoundFileName = introSoundFileName;
    // Pair the variant with its custom-outline path (same resolver the real export
    // snapshot uses) so the cover's chart-frame ring matches the video export.
    task.outlineImagePath = outlineImagePath;
    task.fireworkBrightness = 0.5;
    task.exportStartSeconds = 0.0;
    task.contentDurationSeconds = unifiedExportEndSecond;
    task.fullRangeExport = true;
    task.outputWidth = 1080;
    task.outputHeight = 1080;
    task.fps = 60;
    const double first = miacode::timeline::offset::parsedFirstSeconds(document.first);
    task.measureLineSeconds = miacode::preview::scene::buildPreviewMeasureLineSeconds(
        parseResult, miacode::chart_clock::clockCountFromDocument(document),
        miacode::preview::scene::normalizedMeasureLineMode(task.measureLineMode), task.measureLineCustomBeats,
        first);
    task.timingPoints = parseResult.timingPoints;
    task.vigCues = parseResult.vigCues;
    for (auto& point : task.timingPoints) point.second += first;

    const QString chartTitle = document.title;
    const QString chartDesigner = document.effectiveDesignerForSlot(difficultyId);
    QString chartDifficultyLabel;
    const SimaiDifficultyData* resolvedDifficulty = document.difficulty(difficultyId);
    if (resolvedDifficulty != nullptr) {
        const QString diffShort = SimaiDocument::difficultyShortName(difficultyId);
        const QString diffLevel = resolvedDifficulty->level.trimmed();
        if (!diffShort.isEmpty() || !diffLevel.isEmpty()) {
            chartDifficultyLabel = QStringLiteral("%1 %2")
                .arg(diffShort, diffLevel)
                .trimmed();
        }
    }
    task.chartTitle = chartTitle;
    task.chartArtist = document.artist;
    task.chartDifficultyLabel = chartDifficultyLabel;
    task.chartDesigner = chartDesigner;
    const QString outputName = QStringLiteral("%1_%2.mp4").arg(
        miacode::sticking::publicationFileComponent(chartTitle, QStringLiteral("out")),
            SimaiDocument::difficultyShortName(difficultyId).replace(':', '_'));
    task.outputPath = outputName;
    // Seed the banner-card payload so the dialog's "Export Cover" can render the
    // difficulty card without building a full export snapshot.
    task.intro = miacode::chart_banner::forDifficulty(document, difficultyId);
    task.intro.enabled = true;
    task.intro.jacketPath = chartPath.isEmpty() ? QString()
        : miacode::chart_assets::resolveDisplayBackgroundImagePath(chartPath);
    // Seed clock_count so the dialog's "Enable clock_count (N)" checkbox shows the
    // chart's value; the checkbox then gates whether it reaches the export.
    task.clockCount = miacode::chart_clock::clockCountFromDocument(document);
    return task;
}

}  // namespace

struct miacode::runtime::VideoExportHost::SeedInput {
    SimaiDocument document;
    VideoExportTask baseTask;
    int difficultyId = 0;
    QString chartPath;
    QString trackPath;
    QString skinDirectory;
    QString outlineImagePath;
    QString introSoundFileName;
    PreviewAudioSettings audioSettings;
    PreviewTimingSettings timingSettings;
    double trackDuration = 0.0;
    bool reuseTimeline = false;
    SimaiParseResult parseResult;
    TimelinePreviewRefreshState previewState;
    MuriAnalysisReport muriReport;
};

struct miacode::runtime::VideoExportHost::PreparedSeed {
    VideoExportTask task;
    int difficultyId = 0;
    QString chartText;
    miacode::simai::SimaiTimingMetadata timingMetadata;
    SimaiParseResult parseResult;
    TimelinePreviewRefreshState previewState;
    MuriAnalysisReport muriReport;
    miacode::timeline::model::Model timeline;
    bool timelineUpdated = false;
    double trackDuration = 0.0;
};

miacode::runtime::VideoExportHost::SeedInput
miacode::runtime::VideoExportHost::captureSeedInput(int difficultyId, bool muriAnalysisEnabled) const
{
    SeedInput input;
    input.document = session_.applicationServices_.workspace().document();
    input.difficultyId = difficultyId > 0 ? difficultyId : session_.activeDifficultyId_;
    input.baseTask = buildVideoExportRenderTask();
    input.baseTask.muriAnalysisEnabled = muriAnalysisEnabled;
    input.chartPath = session_.currentFilePath_;
    input.trackPath = session_.resolveDefaultTrackPath();
    input.skinDirectory = session_.resolvePreviewSkinDir();
    input.outlineImagePath = session_.resolvePreviewCustomOutlinePath();
    input.introSoundFileName = session_.previewIntroSoundFileName_;
    input.audioSettings = session_.previewAudioSettings_;
    input.timingSettings = session_.previewTimingSettings_;
    input.trackDuration = session_.previewTrackDurationSeconds_;
    input.reuseTimeline = liveTimelineCoversDifficulty(input.difficultyId);
    if (input.reuseTimeline) {
        input.parseResult = state_.timeline_.lastTimelineParseResult_;
        input.previewState.shiftedNoteMarkers = state_.timeline_.latestTimelineNoteMarkers_;
        input.previewState.noteMarkerSignature = state_.timeline_.latestTimelineNoteMarkerSignature_;
        if (muriAnalysisEnabled) input.muriReport = session_.muriAnalysisReport_;
    }
    return input;
}

miacode::runtime::VideoExportHost::PreparedSeed
miacode::runtime::VideoExportHost::prepareSeed(SeedInput input)
{
    PreparedSeed result;
    result.difficultyId = input.difficultyId;
    const auto* difficulty = input.document.difficulty(input.difficultyId);
    result.chartText = difficulty != nullptr ? difficulty->chart : QString();
    result.timingMetadata = miacode::simai::buildTimingMetadata(input.document);
    bool firstOk = false;
    const double first = miacode::timeline::offset::parsedFirstSeconds(input.document.first, &firstOk);
    const double effectiveFirst = firstOk ? first : 0.0;
    if (input.reuseTimeline) {
        result.parseResult = std::move(input.parseResult);
        result.previewState = std::move(input.previewState);
        result.muriReport = std::move(input.muriReport);
    } else {
        result.parseResult = SimaiParser::parseForTimeline(result.chartText, result.timingMetadata);
        result.previewState = buildTimelinePreviewRefreshState(result.parseResult, effectiveFirst);
        if (input.baseTask.muriAnalysisEnabled) {
            result.muriReport = MuriAnalyzer::analyze(result.previewState.shiftedNoteMarkers,
                input.baseTask.muriRenderOptions, input.baseTask.staticTapOnSlideThresholdSeconds);
        }
        result.timeline.updateFromText(result.chartText, effectiveFirst, result.timingMetadata);
        result.timelineUpdated = true;
    }
    result.trackDuration = input.trackDuration > 0 ? input.trackDuration
        : probeAudioDurationSeconds(input.trackPath);
    result.task = assembleSeedTask(
        input.document,
        std::move(input.baseTask),
        input.difficultyId,
        input.chartPath,
        input.trackPath,
        input.skinDirectory,
        input.outlineImagePath,
        input.introSoundFileName,
        input.audioSettings,
        input.timingSettings,
        result.trackDuration,
        result.parseResult,
        result.previewState.shiftedNoteMarkers,
        result.muriReport);
    return result;
}


void miacode::runtime::VideoExportHost::publishPreparedSeed(const PreparedSeed& prepared)
{
    auto& timeline = state_.timeline_;
    timeline.lastTimelineParseDifficultyId_ = prepared.difficultyId;
    timeline.lastTimelineParseChartText_ = prepared.chartText;
    timeline.lastTimelineParseTimingMetadata_ = prepared.timingMetadata;
    timeline.lastTimelineParseResult_ = prepared.parseResult;
    timeline.latestTimelineNoteMarkers_ = prepared.previewState.shiftedNoteMarkers;
    timeline.latestTimelineNoteMarkerSignature_ = prepared.previewState.noteMarkerSignature;
    timeline.latestTimelinePreviewSnapshotReady_ = true;
    if (prepared.timelineUpdated) {
        timeline.model_ = prepared.timeline;
    }
    if (prepared.task.muriAnalysisEnabled || prepared.timelineUpdated) {
        session_.muriAnalysisReport_ = prepared.muriReport;
    }
    session_.previewTrackDurationSeconds_ = prepared.trackDuration;
}

std::optional<VideoExportTask> miacode::runtime::VideoExportHost::tryBuildCachedSeedTask(
    int difficultyId, bool muriAnalysisEnabled)
{
    const int resolvedDifficultyId = difficultyId > 0 ? difficultyId : session_.activeDifficultyId_;
    if (!liveTimelineCoversDifficulty(resolvedDifficultyId)
        || session_.previewTrackDurationSeconds_ <= 0.0) {
        return std::nullopt;
    }
    const SimaiDocument& document = session_.applicationServices_.workspace().document();
    auto baseTask = buildVideoExportRenderTask();
    baseTask.muriAnalysisEnabled = muriAnalysisEnabled;
    return assembleSeedTask(
        document,
        std::move(baseTask),
        resolvedDifficultyId,
        session_.currentFilePath_,
        session_.resolveDefaultTrackPath(),
        session_.resolvePreviewSkinDir(),
        session_.resolvePreviewCustomOutlinePath(),
        session_.previewIntroSoundFileName_,
        session_.previewAudioSettings_,
        session_.previewTimingSettings_,
        session_.previewTrackDurationSeconds_,
        state_.timeline_.lastTimelineParseResult_,
        state_.timeline_.latestTimelineNoteMarkers_,
        muriAnalysisEnabled ? session_.muriAnalysisReport_ : MuriAnalysisReport{});
}

VideoExportTask miacode::runtime::VideoExportHost::buildVideoExportSeedTask(int difficultyId, bool muriAnalysisEnabled)
{
    const auto prepared = prepareSeed(captureSeedInput(difficultyId, muriAnalysisEnabled));
    publishPreparedSeed(prepared);
    return prepared.task;
}

void miacode::runtime::VideoExportHost::requestSeedTask(
    int difficultyId, QObject* context, std::function<bool()> isCurrent, SeedTaskCallback callback,
    bool muriAnalysisEnabled)
{
    const auto snapshot = session_.applicationServices_.workspace().snapshot();
    const quint64 sequence = ++seedRequestSequence_;
    auto* watcher = new QFutureWatcher<PreparedSeed>(&session_);
    const QPointer<QObject> receiver(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, &session_,
        [this, watcher, receiver, snapshot, sequence,
         isCurrent = std::move(isCurrent), callback = std::move(callback)]() mutable {
            watcher->deleteLater();
            if (receiver.isNull() || !isCurrent()) {
                return;
            }
            const auto current = session_.applicationServices_.workspace().snapshot();
            if (sequence != seedRequestSequence_ || snapshot.revision != current.revision
                || snapshot.documentOpenGeneration != current.documentOpenGeneration) {
                callback(std::nullopt);
                return;
            }
            const auto prepared = watcher->result();
            publishPreparedSeed(prepared);
            callback(prepared.task);
        });
    watcher->setFuture(QtConcurrent::run([input = captureSeedInput(difficultyId, muriAnalysisEnabled)]() mutable {
        return prepareSeed(std::move(input));
    }));
}

void miacode::runtime::VideoExportHost::updatePartnerPreview(const VideoExportTask& task)
{
    auto* scene = session_.scene_;
    if (!scene || !session_.exportPreviewActive_ || task.secondChartTextUtf8.isEmpty()) {
        ++partnerSequence_;
        partnerRequest_.reset();
        partnerChart_.reset();
        partnerFrame_.reset();
        if (scene) scene->setExportPartner({});
        return;
    }

    // Only chart-dependent inputs require parsing. A resize, transport seek or
    // switch between the two score layouts must not restart the audition.
    if (partnerRequest_) {
        auto& last = *partnerRequest_;
        if (last.secondDifficultyId == task.secondDifficultyId
            && last.secondChartPath == task.secondChartPath
            && last.secondChartTextUtf8 == task.secondChartTextUtf8
            && last.secondEditorBeatDrops == task.secondEditorBeatDrops
            && last.trackPath == task.trackPath
            && last.measureLineMode == task.measureLineMode
            && last.measureLineCustomBeats == task.measureLineCustomBeats
            && last.muriAnalysisEnabled == task.muriAnalysisEnabled
            && last.muriRenderOptions == task.muriRenderOptions
            && last.staticTapOnSlideThresholdSeconds == task.staticTapOnSlideThresholdSeconds
            && last.showHandOrderAnnotations == task.showHandOrderAnnotations
            && last.effects.usesDrop() == task.effects.usesDrop()
            && last.completionDisplay == task.completionDisplay) {
            last = task;
            presentPartnerPreview();
            return;
        }
    }

    partnerChart_.reset();
    partnerRequest_ = task;
    partnerFrame_.reset();
    scene->setExportPartner({});
    const auto sequence = ++partnerSequence_;
    auto* watcher = new QFutureWatcher<std::shared_ptr<const VideoExportChartData>>(&session_);
    QObject::connect(watcher, &QFutureWatcherBase::finished, &session_, [this, watcher, sequence] {
        watcher->deleteLater();
        if (sequence != partnerSequence_ || !partnerRequest_ || !session_.exportPreviewActive_ || !session_.scene_)
            return;
        partnerChart_ = watcher->result();
        if (!partnerChart_) {
            partnerRequest_.reset();
            return;
        }
        presentPartnerPreview();
    });
    watcher->setFuture(QtConcurrent::run([task] { return prepareExportPartner(task); }));
}

void miacode::runtime::VideoExportHost::presentPartnerPreview()
{
    if (!partnerChart_ || !partnerRequest_ || !session_.scene_) return;
    const auto& current = *partnerRequest_;
    const auto& chart = *partnerChart_;
    if (!partnerFrame_ || partnerFrame_->render.showObjectStatsHud != current.showObjectStatsHud
        || partnerFrame_->render.effects.usesBeatEvents() != current.effects.usesBeatEvents()
        || partnerFrame_->render.showSlideJudgementTiming != current.showSlideJudgementTiming
        || partnerFrame_->render.videoHudVersion != miacode::chart_version::resolveVideoHudStyle(
            current.infoStyle, chart.chartVersion)) {
        auto frame = std::make_shared<miacode::preview::scene::PreviewFrameState>();
        frame->render.showObjectStatsHud = current.showObjectStatsHud;
        frame->render.effects = current.effects;
        frame->render.showSlideJudgementTiming = current.showSlideJudgementTiming;
        applyVideoExportChartData(*frame, chart, current.infoStyle, chart.noteMarkers, chart.muriAnalysisReport);
        partnerFrame_ = std::move(frame);
    }
    session_.scene_->setExportPartner(partnerFrame_, {current.outputWidth, current.outputHeight},
                                      current.combineDuoAchievement);
}

void miacode::runtime::VideoExportHost::beginExportPreviewSession(const VideoExportTask& task)
{
    ++session_.previewPaneRestoreGeneration_;
    // The export dialog/panel drives the (paused) on-screen preview. Force PV/BG
    // visible + the export's chosen outline variant for its lifetime so the
    // user sees the real exported look, ignoring the "暂停时显示判定区" pause-hide option.
    session_.exportPreviewActive_ = true;
    if (session_.previewStageMediaHost_ != nullptr) {
        session_.previewStageMediaHost_->setExportIncludePv(task.includePv);
        session_.previewStageMediaHost_->setMissingMediaFallbackEnabled(true);
    }
    session_.applyEffectivePreviewOutlineVariantToCanvas();
    session_.applyPreviewStageMediaRouteVisualSettings();
    // While the export dialog/panel is up the debug HUD is replaced by
    // the optional chart info HUD — the debug numbers don't reach the
    // exported video anyway, and the user wants to see chart metadata
    // here. Suppress the debug HUD without clearing the persisted
    // showDebugInfo preference so it returns intact afterwards.
    if (session_.scene_ != nullptr) {
        session_.scene_->setSuppressDebugInfo(true);
        session_.scene_->setMuriRenderOptions(videoExportMuriOptions(task.muriAnalysisEnabled, session_.muriRenderOptions_));
        session_.scene_->setShowObjectStatsHud(task.showObjectStatsHud);
        applyExportPreviewChartInfo(task);
    }
}

void miacode::runtime::VideoExportHost::applyExportPreviewChartInfo(const VideoExportTask& task)
{
    if (session_.scene_ == nullptr) {
        return;
    }
    // The seed task already carries the resolved chart metadata (built in
    // buildVideoExportSeedTask).
    session_.scene_->setChartInfo(
        task.chartTitle, task.chartArtist, task.chartDifficultyLabel, task.chartDesigner);
    session_.scene_->setShowChartInfoHud(task.showChartInfoHud);
    session_.scene_->setShowBpmHud(task.showBpmHud);
    session_.scene_->setShowCpsHud(task.showCpsHud);
    session_.scene_->setShowMeterHud(task.showMeterHud);
    session_.scene_->setShowModsHud(task.showModsHud);
}

void miacode::runtime::VideoExportHost::endExportPreviewSession()
{
    updatePartnerPreview({});
    // Release export-owned playback before restoring the editor appearance.
    teardownExportPreviewAuditionScene();
    if (session_.scene_ != nullptr) {
        session_.scene_->setSuppressDebugInfo(false);
        session_.scene_->setEffects(session_.state_.previewEffects_);
        session_.playback_->refreshAudioSpectrum();
        session_.scene_->setMuriRenderOptions(session_.muriRenderOptions_);
        session_.scene_->setShowTimestamp(session_.previewShowTimestamp_);
        session_.scene_->setShowHandOrderAnnotations(session_.previewShowHandOrderAnnotations_);
        session_.scene_->setSlideJudgementTiming(session_.state_.previewShowSlideJudgementTiming_);
        session_.scene_->setSlideTimingFromLaunchBeat(session_.state_.previewSlideTimingFromLaunchBeat_);
        session_.scene_->setSlideTimingEarlyPerfectFromHead(session_.state_.previewSlideTimingEarlyPerfectFromHead_);
        session_.scene_->setSlideTimingAlwaysGradient(session_.state_.previewSlideTimingAlwaysGradient_);
        session_.scene_->setVisualAidSettings(session_.state_.previewShowMeasureLines_,
            session_.state_.previewShowJudgementSkeleton_, session_.state_.previewMeasureLineMode_,
            session_.state_.previewMeasureLineCustomBeats_);
        session_.scene_->setShowBpmHud(session_.previewShowBpmHud_);
        session_.scene_->setShowCpsHud(session_.previewShowCpsHud_);
        session_.scene_->setShowMeterHud(session_.previewShowMeterHud_);
        session_.scene_->setShowModsHud(session_.previewShowModsHud_);
    }
    // Restore normal paused-preview behaviour — the pause-hide option applies again.
    session_.exportPreviewActive_ = false;
    if (session_.previewStageMediaHost_ != nullptr) {
        session_.previewStageMediaHost_->setExportIncludePv(std::nullopt);
        session_.previewStageMediaHost_->setMissingMediaFallbackEnabled(false);
    }
    session_.applyEffectivePreviewOutlineVariantToCanvas();
    session_.applyPreviewStageMediaRouteVisualSettings();
    session_.setPreviewCanvasAspectRatio(1.0, false);
    session_.restoreSquareAfterVideoExport_ = false;
}

// Opens the pure-QML export centre on its single-export tab. Extensions reach
// this through "export.video.start" / "export/startVideoExport"; there is no
// modal export dialog behind it any more.
void miacode::runtime::VideoExportHost::onExportPreviewVideo(int difficultyId)
{
    MC_OP("miacode::runtime::VideoExportHost::onExportPreviewVideo");
    // Tab is chosen before enter() queues the first seed, which reads
    // activeTab_ when the audition starts.
    if (session_.qmlExportSession_ != nullptr) {
        session_.qmlExportSession_->setActiveTab(QStringLiteral("export"));
    }
    if (session_.documents_ == nullptr || !session_.documents_->switchToExportField()) {
        _mc_op_.fail(QStringLiteral("export field unavailable"));
        return;
    }
    // enter() queues seed one tick later and reads selectedDifficultyId_ then.
    // Set the requested id now so that tick is the only parse.
    if (!SimaiDocument::isDifficultyId(difficultyId)) {
        return;
    }
    if (session_.qmlExportSession_ != nullptr) {
        session_.qmlExportSession_->selectDifficulty(difficultyId);
    }
}

void miacode::runtime::VideoExportHost::onBatchExportPreviewVideo(int difficultyId)
{
    MC_OP("miacode::runtime::VideoExportHost::onBatchExportPreviewVideo");
    Q_UNUSED(difficultyId);
    // The Tools menu follows the same embedded page route as clicking the
    // Batch Export sub-nav. It deliberately never constructs a modal dialog.
    // Tab is chosen before enter() queues the first seed, which reads
    // activeTab_ when the audition starts.
    if (session_.qmlExportSession_ != nullptr) {
        session_.qmlExportSession_->setActiveTab(QStringLiteral("batch"));
    }
    if (session_.documents_ != nullptr) {
        session_.documents_->switchToExportField();
    }
}

bool miacode::runtime::VideoExportHost::runBatchExport(
    const VideoExportTask& templateTask,
    const QStringList& chartDirectories,
    const QList<int>& selectedDifficultyIds,
    const QString& outputDirectory,
    BatchExportResult* result,
    const BatchExportCallbacks& callbacks,
    QString* errorMessage)
{
    if (result == nullptr) {
        return false;
    }
    *result = BatchExportResult{};
    if (errorMessage != nullptr) {
        errorMessage->clear();
    }
    if (chartDirectories.isEmpty()) {
        if (errorMessage != nullptr) {
            *errorMessage = qtTrId("dialog.batch_export.error.no_chart_dirs");
        }
        return false;
    }
    if (selectedDifficultyIds.isEmpty() && callbacks.chartDifficulties.isEmpty()) {
        if (errorMessage != nullptr) {
            *errorMessage = qtTrId("dialog.batch_export.error.no_difficulties");
        }
        return false;
    }
    if (outputDirectory.trimmed().isEmpty()) {
        if (errorMessage != nullptr) {
            *errorMessage = qtTrId("dialog.batch_export.error.no_output_dir");
        }
        return false;
    }
    if (!QDir().mkpath(outputDirectory)) {
        if (errorMessage != nullptr) {
            *errorMessage = qtTrId("dialog.batch_export.error.output_dir_create_failed")
                + QStringLiteral("\n") + QDir::toNativeSeparators(outputDirectory);
        }
        return false;
    }

    struct BatchExportJob {
        QString chartPath;
        int difficultyId = 0;
        QString difficultyToken;
        QString displayName;
    };
    QVector<BatchExportJob> jobs;
    jobs.reserve(chartDirectories.size() * qMax<qsizetype>(1, selectedDifficultyIds.size()));
    QSet<QPair<QString, int>> queued;
    for (const QString& chartDirectory : chartDirectories) {
        const bool fromLibrary = callbacks.chartDifficulties.contains(chartDirectory);
        const auto difficulties = callbacks.chartDifficulties.value(chartDirectory, selectedDifficultyIds);
        if (difficulties.isEmpty()) continue;
        const QString chartPath = resolveBatchChartPath(chartDirectory, templateTask.showHandOrderAnnotations);
        const QString folderName = QFileInfo(chartPath).dir().dirName();
        const QString trackPath = miacode::chart_assets::resolveTrackPath(chartPath);
        if (trackPath.isEmpty() || chartPath.isEmpty()) {
            result->failedCharts.append(QDir::toNativeSeparators(chartDirectory) + QStringLiteral(" - ")
                + qtTrId(chartPath.isEmpty() ? "dialog.batch_export.error.missing_chart_file" : "dialog.batch_export.error.missing_track_file"));
            continue;
        }
        const QString canonical = QFileInfo(chartPath).canonicalFilePath();
        const QString currentPath = QFileInfo(session_.currentFilePath_).canonicalFilePath();
        const bool isCurrentChart = !currentPath.isEmpty() && currentPath == canonical;
        bool usedSystemEncoding = false;
        const QString chartText = isCurrentChart ? session_.applicationServices_.workspace().document().toText()
            : readTextFileWithFallbackEncoding(chartPath, &usedSystemEncoding);
        if (chartText.isNull()) {
            result->failedCharts.append(QDir::toNativeSeparators(chartDirectory) + QStringLiteral(" - ")
                + qtTrId("dialog.batch_export.error.read_chart_failed")
                    .arg(QFileInfo(chartPath).fileName()));
            continue;
        }
        const SimaiDocument document = SimaiDocument::fromText(chartText);
        int matchedDifficulties = 0;
        for (int difficultyId : difficulties) {
            const auto* difficulty = document.difficulty(difficultyId);
            if (!difficulty || (fromLibrary && difficulty->chart.trimmed().isEmpty())) continue;
            ++matchedDifficulties;
            const auto key = qMakePair(canonical, difficultyId);
            if (queued.contains(key)) continue;
            queued.insert(key);
            const QString token = SimaiDocument::difficultyShortName(difficultyId);
            jobs.append({chartPath, difficultyId, token,
                         QStringLiteral("%1 [%2]").arg(
                             document.title.trimmed().isEmpty() ? folderName : document.title.trimmed(), token)});
        }
        if (matchedDifficulties == 0 && !fromLibrary) {
            QStringList requested;
            for (int difficultyId : difficulties) {
                requested.append(SimaiDocument::difficultyShortName(difficultyId));
            }
            result->failedCharts.append(QDir::toNativeSeparators(chartDirectory) + QStringLiteral(" - ")
                + qtTrId("dialog.batch_export.error.no_selected_difficulties_in_folder")
                    .arg(requested.join(QStringLiteral(", "))));
        }
    }

    const int totalJobs = qMax(1, jobs.size());
    for (int index = 0; index < jobs.size(); ++index) {
        const BatchExportJob& job = jobs.at(index);
        if (callbacks.cancellationRequested && callbacks.cancellationRequested()) {
            result->canceled = true;
            break;
        }

        VideoExportSnapshot snapshot;
        QString failureText;
        if (!buildVideoExportSnapshotForChartDirectory(
                job.chartPath,
                job.difficultyId,
                job.difficultyToken,
                templateTask,
                outputDirectory,
                &snapshot,
                &failureText)) {
            result->failedCharts.append(job.displayName + QStringLiteral(" - ") + failureText);
            continue;
        }
        const QString outputFileName = QFileInfo(snapshot.outputPath).fileName();
        if (callbacks.progressChanged) {
            callbacks.progressChanged(
                qRound(static_cast<double>(index) * 100.0 / totalJobs),
                QStringLiteral("%1\n%2").arg(outputFileName,
                    qtTrId("dialog.batch_export.progress.exporting_named")
                        .arg(index + 1).arg(jobs.size()).arg(job.displayName)));
        }
        bool canceledThisItem = false;
        const auto updateBatchProgress = [&callbacks, index, totalJobs, &outputFileName](
                                             int percent,
                                             const QString& rawMessage) {
            if (!callbacks.progressChanged) {
                return;
            }
            const double overall = (static_cast<double>(index) + qBound(0, percent, 100) / 100.0)
                / static_cast<double>(totalJobs);
            callbacks.progressChanged(
                qBound(0, qRound(overall * 100.0), 100),
                QStringLiteral("%1\n%2")
                    .arg(outputFileName, localizeExportWorkerMessageForUiLanguage(rawMessage)));
        };
        if (!runVideoExportWorkerSync(
                snapshot,
                &canceledThisItem,
                &failureText,
                updateBatchProgress,
                callbacks.cancellationRequested,
                callbacks.retrying)) {
            if (canceledThisItem) {
                result->canceled = true;
                break;
            }
            result->failedCharts.append(job.displayName + QStringLiteral(" - ") + failureText);
            continue;
        }
        ++result->successCount;
        for (const auto& outputPath : videoExportOutputPaths(snapshot.outputPath, snapshot.outputMode)) {
            result->exportedFiles.append(QFileInfo(outputPath).fileName());
        }
        if (callbacks.cancellationRequested && callbacks.cancellationRequested()) {
            result->canceled = true;
            break;
        }
        if (callbacks.exportCover) {
            if (callbacks.progressChanged) {
                callbacks.progressChanged(qRound(static_cast<double>(index) * 100.0 / totalJobs),
                    qtTrId("cover.export_cover") + QStringLiteral("\n") + job.displayName);
            }
            VideoExportTask coverTask;
            QString coverError;
            QStringList adjustments;
            QStringList coverPaths;
            if (buildVideoExportTaskFromSnapshot(snapshot, &coverTask, &coverError)) {
                coverPaths = callbacks.exportCover(coverTask, snapshot.outputPath, &coverError, &adjustments);
            }
            if (!coverError.isEmpty()) {
                for (const auto& error : coverError.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                    result->failedCovers.append(job.displayName + QStringLiteral(" - ") + error);
            }
            result->coverSuccessCount += coverPaths.size();
            for (const auto& coverPath : coverPaths) result->exportedFiles.append(QFileInfo(coverPath).fileName());
            for (const auto& adjustment : adjustments) {
                result->coverAdjustments.append(job.displayName + QStringLiteral(" - ") + adjustment);
            }
        }
    }
    if (callbacks.progressChanged) {
        callbacks.progressChanged(100, QString());
    }
    return true;
}

void miacode::runtime::VideoExportHost::ensureExportTrackDuration()
{
    if (session_.previewTrackDurationSeconds_ > 0.0) {
        return;
    }
    session_.previewTrackDurationSeconds_ =
        probeAudioDurationSeconds(session_.resolveDefaultTrackPath());
}

bool miacode::runtime::VideoExportHost::liveTimelineCoversDifficulty(int difficultyId) const
{
    if (difficultyId <= 0 || !session_.state_.timeline_.latestTimelinePreviewSnapshotReady_
        || session_.state_.timeline_.lastTimelineParseDifficultyId_ != difficultyId) {
        return false;
    }
    const SimaiDifficultyData* difficulty =
        session_.applicationServices_.workspace().document().difficulty(difficultyId);
    if (difficulty == nullptr || session_.state_.timeline_.lastTimelineParseChartText_ != difficulty->chart) {
        return false;
    }
    const miacode::simai::SimaiTimingMetadata timingMetadata =
        miacode::simai::buildTimingMetadata(session_.applicationServices_.workspace().document());
    return session_.state_.timeline_.lastTimelineParseTimingMetadata_ == timingMetadata;
}

bool miacode::runtime::VideoExportHost::startQmlExportAudition(int difficultyId, const VideoExportTask& visualTask)
{
    if (!SimaiDocument::isDifficultyId(difficultyId)
        || session_.applicationServices_.workspace().document().difficulty(difficultyId) == nullptr
        || session_.scene_ == nullptr) {
        return false;
    }
    session_.playback_->pausePlayback();
    auto& services = session_.applicationServices_;
    using miacode::automatic_chart::Trigger;
    const auto prepared = miacode::automatic_chart::prepare(services.workspace(), services.files(),
        visualTask.showHandOrderAnnotations ? Trigger::Render : Trigger::RenderOriginal);
    if (!prepared.accepted)
        services.uiRequests().postNotice(miacode::NoticeSeverity::Warning,
            miacode::localizedText("library.normalize_warning"), prepared.error);

    beginExportPreviewSession(visualTask);
    const double aspectRatio =
        (visualTask.outputWidth > 0 && visualTask.outputHeight > 0)
            ? (static_cast<double>(visualTask.outputWidth)
               / static_cast<double>(visualTask.outputHeight))
            : 1.0;
    session_.setPreviewCanvasAspectRatio(aspectRatio, false);
    auditionClockCountEnabled_ = visualTask.clockCountEnabled;
    installExportPreviewAuditionScene(difficultyId);
    if (session_.scene_ != nullptr) {
        session_.scene_->setBackgroundBrightnessOuter(visualTask.backgroundBrightnessOuter);
        session_.scene_->setBackgroundBrightnessInner(visualTask.backgroundBrightnessInner);
        session_.scene_->setLayoutSquareScale(visualTask.layoutSquareScale);
        session_.scene_->setFireworkBrightness(visualTask.fireworkBrightness);
        session_.scene_->setFireworkStyle(visualTask.fireworkStyle);
        session_.scene_->setEffects(visualTask.effects);
        session_.playback_->refreshAudioSpectrum();
        session_.scene_->setSmoothBrightness(visualTask.smoothBrightness);
        session_.scene_->setBackgroundScaleMode(visualTask.backgroundScaleMode);
        session_.scene_->setTapFlowSpeed(visualTask.tapFlowSpeed);
        session_.scene_->setTouchFlowSpeed(visualTask.touchFlowSpeed);
        session_.scene_->setStarFadeTiming(visualTask.starFadeTiming);
        session_.scene_->setShowTimestamp(visualTask.showTimestamp);
        session_.scene_->setShowHandOrderAnnotations(visualTask.showHandOrderAnnotations);
        session_.scene_->setShowHandOrderWatermark(visualTask.allowHandOrderWatermark && visualTask.showHandOrderWatermark);
        session_.scene_->setSlideJudgementTiming(visualTask.showSlideJudgementTiming);
        session_.scene_->setSlideTimingFromLaunchBeat(visualTask.slideTimingFromLaunchBeat);
        session_.scene_->setSlideTimingEarlyPerfectFromHead(visualTask.slideTimingEarlyPerfectFromHead);
        session_.scene_->setSlideTimingAlwaysGradient(visualTask.slideTimingAlwaysGradient);
        session_.scene_->setVisualAidSettings(visualTask.showMeasureLines, visualTask.showJudgementSkeleton,
            visualTask.measureLineMode, visualTask.measureLineCustomBeats);
        session_.scene_->setShowObjectStatsHud(visualTask.showObjectStatsHud);
        session_.scene_->setShowChartInfoHud(visualTask.showChartInfoHud);
        session_.scene_->setShowBpmHud(visualTask.showBpmHud);
        session_.scene_->setShowCpsHud(visualTask.showCpsHud);
        session_.scene_->setShowMeterHud(visualTask.showMeterHud);
        session_.scene_->setShowModsHud(visualTask.showModsHud);
    }
    session_.refreshExportIntroState();
    return true;
}

void miacode::runtime::VideoExportHost::stopQmlExportAudition()
{
    endExportPreviewSession();
}

void miacode::runtime::VideoExportHost::applyExportAuditionClockSchedule(int difficultyId)
{
    const SimaiDocument& document = session_.applicationServices_.workspace().document();
    const SimaiDifficultyData* difficulty = document.difficulty(difficultyId);
    if (difficulty == nullptr) {
        session_.clearExportAuditionClockSchedule();
        return;
    }
    session_.setExportAuditionClockSchedule(
        auditionClockCountEnabled_ ? miacode::chart_clock::clockCountFromDocument(document) : 0,
        miacode::chart_clock::clockBpmForChart(document, difficulty->chart));
}

void miacode::runtime::VideoExportHost::setAuditionClockCountEnabled(int difficultyId, bool enabled)
{
    auditionClockCountEnabled_ = enabled;
    if (!session_.exportPreviewAuditionActive_) {
        return;
    }
    applyExportAuditionClockSchedule(difficultyId);
    // Skip ticks already behind the playhead so a toggle mid-playback does not replay them.
    session_.playback_->resetExportAuditionClockCursor(currentAudioClockSecond());
}

void miacode::runtime::VideoExportHost::launchSelectionGifExport(
    int difficultyId, double startSecond, double endSecond)
{
    auto& requests = session_.applicationServices_.uiRequests();
    auto* clipboard = session_.applicationServices_.animatedImageClipboard();
    if (session_.applicationServices_.jobProgress().active()) {
        requests.postToast(miacode::NoticeSeverity::Information,
            miacode::localizedText("job_progress.busy"));
        return;
    }
    if (clipboard == nullptr || !qIsFinite(startSecond) || !qIsFinite(endSecond)
        || endSecond <= startSecond) {
        requests.postToast(miacode::NoticeSeverity::Error,
            miacode::localizedText("export.gif.clipboard_unavailable"));
        return;
    }
    QString error;
    const QString outputPath = clipboard->reserveGifPath(&error);
    if (outputPath.isEmpty()) {
        requests.postToast(miacode::NoticeSeverity::Error, miacode::LocalizedText(error));
        return;
    }
    session_.playback_->pausePlayback();
    VideoExportTask task = buildVideoExportRenderTask();
    task.showTimestamp = session_.previewShowTimestamp_;
    task.showObjectStatsHud = session_.previewShowObjectStatsHud_;
    task.showChartInfoHud = session_.previewShowChartInfoHud_;
    task.showBpmHud = session_.previewShowBpmHud_;
    task.showCpsHud = session_.previewShowCpsHud_;
    task.showMeterHud = session_.previewShowMeterHud_;
    task.showModsHud = session_.previewShowModsHud_;
    miacode::video_export::applyGifExportSettings(task);
    task.outputPath = outputPath;
    task.exportStartSeconds = startSecond;
    task.contentDurationSeconds = endSecond - startSecond;
    VideoExportSnapshot snapshot;
    if (!buildVideoExportSnapshot(task, &snapshot, &error, difficultyId)
        || !launchVideoExportWorker(snapshot, &error)) {
        finishSelectionGifExport(outputPath, false, miacode::LocalizedText(error));
    }
}

bool miacode::runtime::VideoExportHost::launchQmlVideoExport(
    const VideoExportTask& requestedTask,
    int difficultyId,
    QString* errorMessage)
{
    if (session_.applicationServices_.jobProgress().active()) {
        if (errorMessage != nullptr) *errorMessage = qtTrId("job_progress.busy");
        return false;
    }
    session_.playback_->pausePlayback();
    auto& services = session_.applicationServices_;
    using miacode::automatic_chart::Trigger;
    const auto prepared = miacode::automatic_chart::prepare(services.workspace(), services.files(),
        requestedTask.showHandOrderAnnotations ? Trigger::Render : Trigger::RenderOriginal);
    if (!prepared.accepted)
        services.uiRequests().postNotice(miacode::NoticeSeverity::Warning,
            miacode::localizedText("library.normalize_warning"), prepared.error);
    VideoExportTask task = requestedTask;
    task.videoWatermark = miacode::video_watermark_preferences::load();
    applySharedExportTaskSettings(task);
    VideoExportSnapshot snapshot;
    if (!buildVideoExportSnapshot(task, &snapshot, errorMessage, difficultyId)
        || !launchVideoExportWorker(snapshot, errorMessage)) {
        return false;
    }
    return true;
}

bool miacode::runtime::VideoExportHost::exportHandOrderPackage(
    const VideoExportTask& requestedTask, int difficultyId, const QString& outputDirectory,
    bool publish, QString* errorMessage)
{
    const auto fail = [errorMessage](const QString& message) {
        if (errorMessage != nullptr) *errorMessage = message;
        return false;
    };
    auto& services = session_.applicationServices_;
    auto& progress = services.jobProgress();
    if (progress.active()) return fail(qtTrId("job_progress.busy"));

    const SimaiDocument document = services.workspace().document();
    const auto* difficulty = document.difficulty(difficultyId);
    if (!miacode::hand_order_features::enabled() || difficulty == nullptr
        || requestedTask.chartPath != session_.currentFilePath_) {
        return fail(qtTrId("video_export.hand_order_package.no_annotations"));
    }
    const auto parsed = SimaiParser::parseForTimeline(difficulty->chart, miacode::simai::buildTimingMetadata(document));
    if (!parsed.annotationErrors.isEmpty()) return fail(parsed.annotationErrors.constFirst().message);
    if (!miacode::video_export::hasHandOrderAnnotations(parsed.noteMarkers))
        return fail(qtTrId("video_export.hand_order_package.no_annotations"));

    QDir destination(outputDirectory);
    if (outputDirectory.isEmpty() || !destination.exists())
        return fail(qtTrId("dialog.batch_export.error.output_dir_create_failed"));
    QTemporaryDir staging(destination.filePath(QStringLiteral(".miacode-XXXXXX")));
    if (!staging.isValid()) return fail(staging.errorString());

    const QString stem = miacode::library::handOrderArchiveStem(document, difficultyId);
    const auto title = miacode::localizedText("video_export.hand_order_package");
    session_.playback_->pausePlayback();
    const quint64 token = progress.begin(title,
        miacode::localizedText("dialog.video_export.progress.preparing"), true);
    const QScopedValueRollback packageToken(handOrderPackageToken_, token);
    const auto endProgress = qScopeGuard([&progress, token] {
        if (progress.token() == token) progress.end();
    });
    const auto canceled = [&progress, token] {
        return progress.token() != token || progress.cancelRequested();
    };
    const auto report = [&progress, token](int percent, const miacode::LocalizedText& label) {
        if (progress.token() == token) progress.report(percent, label);
    };

    const auto version = miacode::chart_version::detect(document, parsed.noteMarkers);
    const double timing = static_cast<double>(miacode::muri::kStaticTapOnSlideThresholdDefaultMs) / 1000.0;
    MuriRenderOptions styledMuri;
    styledMuri.playAnalysisEnabled = false;
    using namespace miacode::timeline::offset;
    const auto markers = shiftedNoteMarkers(parsed.noteMarkers, parsedFirstSeconds(document.first),
        NonFiniteHandling::PassThrough);
    QVector<MuriStaticReference> staticReferences;
    const auto reportResult = MuriAnalyzer::analyze(markers, styledMuri, timing, &staticReferences);
    const auto entries = miacode::muri::selectVisibleMuriPanelEntries(reportResult, staticReferences);
    const bool containsMuri = std::any_of(entries.cbegin(), entries.cend(), [](const auto& entry) {
        return entry.alertLevel == MuriAlertLevel::Muri
            && (entry.kind == MuriKind::SlideTooFast || entry.kind == MuriKind::SlideHeadTap);
    });
    styledMuri.renderMode = containsMuri ? RenderMode::Native : RenderMode::MaimuriDxStyle;
    constexpr struct {
        const char* templatePath;
        const char* label;
    } parts[] = {
        {":/templates/hand-order-simple.miatemplate", QT_TRID_NOOP("video_export.hand_order_package.simple")},
        {":/templates/hand-order-styled.miatemplate", QT_TRID_NOOP("video_export.hand_order_package.styled")},
    };
    // Chart family is independent of the game version used by the HUD.
    const auto cabinet = miacode::metadata::fieldValue(document, "cabinet").trimmed().toUpper();
    const auto id = miacode::metadata::fieldValue(document, "shortid").trimmed().toInt();
    const auto titleText = document.title.trimmed();
    const auto skin = [&]() -> QString {
        if (cabinet == "DX" || cabinet == "SD") return cabinet;
        if (titleText.endsWith("[DX]", Qt::CaseInsensitive)) return QStringLiteral("DX");
        if (titleText.endsWith("[SD]", Qt::CaseInsensitive)) return QStringLiteral("SD");
        if (id >= 10000 && id < 20000) return QStringLiteral("DX");
        if (id > 0 && id < 10000) return QStringLiteral("SD");
        for (const auto& marker : parsed.noteMarkers)
            if (marker.isEx || marker.type == "touch" || marker.type == "touch_hold") return QStringLiteral("DX");
        return {};
    }();
    VideoExportSnapshot snapshots[2];
    miacode::video_export::VideoRatePlan plans[2];
    for (int index = 0; index < 2; ++index) {
        const auto& part = parts[index];
        QFile templateFile(QLatin1String(part.templatePath));
        if (!templateFile.open(QIODevice::ReadOnly)) return fail(templateFile.errorString());
        const auto settings = QJsonDocument::fromJson(templateFile.readAll()).object()
            .value(QStringLiteral("settings")).toObject();
        VideoExportTask task;
        task.muriRenderOptions = styledMuri;
        if (!miacode::video_export::applyVideoExportTemplateSettings(settings, &task))
            return fail(qtTrId("video_template.invalid"));

        task.exportStartSeconds = requestedTask.exportStartSeconds;
        task.contentDurationSeconds = requestedTask.contentDurationSeconds;
        task.fullRangeExport = requestedTask.fullRangeExport;
        plans[index] = miacode::video_export::applyHandOrderVideoProfile(task, publish);
        if (!publish && !plans[index].valid)
            return fail(qtTrId("video_export.hand_order_package.review_budget"));
        task.showHandOrderAnnotations = task.handOrderExportMode == HandOrderExportMode::Annotated;
        task.staticTapOnSlideThresholdSeconds = timing;
        task.muriRenderOptions = videoExportMuriOptions(task.muriAnalysisEnabled, task.muriRenderOptions);
        task.outputPath = staging.filePath(QStringLiteral("P%1 %2.mp4").arg(index + 1).arg(qtTrId(part.label)));
        auto& snapshot = snapshots[index];
        if (!buildVideoExportSnapshot(task, &snapshot, errorMessage, difficultyId)) return false;
        if (snapshot.trackPath.isEmpty()) return fail(qtTrId("dialog.batch_export.error.missing_track_file"));
        snapshot.chartTextUtf8 = document.toText();
        snapshot.hudFontSettings = {};
        // For untyped custom charts retain the preview skin from the snapshot.
        if (!skin.isEmpty())
            snapshot.skinDirectory = miacode::assets::assetPath(QStringLiteral("skin/skin") + skin);
        snapshot.outlineImagePath = task.outlineAutomatic
            ? miacode::assets::customOutlinePathForFileName(version.outlineFileName())
            : miacode::assets::outlinePathForVariant(task.outlineVariant);
    }

    const QString zipName = stem + QStringLiteral(".zip");
    const auto zip = miacode::library::exportHandOrderZip(
        document, difficultyId, requestedTask.chartPath, staging.filePath(zipName),
        miacode::hand_order_features::designer(), QDateTime::currentDateTime(),
        [&](int index, int count, const QString&) {
            report(10 * index / qMax(1, count), miacode::LocalizedText(zipName));
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
            return !canceled();
        });
    if (zip.canceled || canceled()) return true;
    if (!zip.ok) return fail(zip.errorMessage);

    for (int index = 0; index < 2; ++index) {
        const QString name = QFileInfo(snapshots[index].outputPath).fileName();
        bool canceledPart = false;
        if (!runVideoExportWorkerSync(snapshots[index], &canceledPart, errorMessage,
                [&](int percent, const QString& label) {
                    report(10 + 45 * index + 45 * qBound(0, percent, 100) / 100,
                        miacode::LocalizedText(name + QLatin1Char('\n') + label));
                }, canceled)) return canceledPart;
        const QFileInfo video(snapshots[index].outputPath);
        if (!video.isFile() || video.size() <= 0)
            return fail(qtTrId("dialog.video_export.error.encode_failed"));
        if (plans[index].exceedsSizeLimit(video.size()))
            return fail(qtTrId("video_export.hand_order_package.too_large").arg(name));
    }
    if (canceled()) return true;

    // Publish the whole export together after both renders and the archive succeed.
    QString folder = stem;
    for (int suffix = 2; destination.exists(folder); ++suffix)
        folder = QStringLiteral("%1 (%2)").arg(stem).arg(suffix);
    const QString outputPath = destination.filePath(folder);
    if (!destination.rename(staging.path(), outputPath))
        return fail(qtTrId("dialog.batch_export.error.output_dir_create_failed") + QLatin1Char('\n') + outputPath);
    services.uiRequests().postNotice(miacode::NoticeSeverity::Information, title,
        miacode::localizedText("dialog.video_export.message.completed"), QDir::toNativeSeparators(outputPath));
    return true;
}

void miacode::runtime::VideoExportHost::cancelHandOrderPackage()
{
    auto& progress = session_.applicationServices_.jobProgress();
    if (handOrderPackageToken_ != 0 && progress.token() == handOrderPackageToken_)
        progress.requestCancel();
}

bool miacode::runtime::VideoExportHost::launchQmlBatchExport(
    const VideoExportTask& templateTask,
    const QStringList& chartDirectories,
    const QList<int>& selectedDifficultyIds,
    const QString& outputDirectory,
    BatchExportResult* result,
    const BatchExportCallbacks& callbacks,
    QString* errorMessage)
{
    session_.playback_->pausePlayback();
    VideoExportTask requestedTask = templateTask;
    requestedTask.videoWatermark = miacode::video_watermark_preferences::load();
    applySharedExportTaskSettings(requestedTask);
    requestedTask.exportStartSeconds = 0.0;
    requestedTask.fullRangeExport = true;
    return runBatchExport(
        requestedTask,
        chartDirectories,
        selectedDifficultyIds,
        outputDirectory,
        result,
        callbacks,
        errorMessage);
}
