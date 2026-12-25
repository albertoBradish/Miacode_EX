#pragma once

#include <QJsonObject>
#include <QString>

#include "core/analysis/MuriConfig.h"
#include "core/analysis/MuriRenderOptions.h"
#include "export/video_export/VideoExportController.h"

// IntroBannerSpec is defined in VideoExportController.h (so VideoExportTask can
// carry it too); VideoExportSnapshot just serializes one.

// New snapshots use v2; the reader also migrates existing v1 CLI requests.
inline constexpr auto kVideoExportSnapshotSchema = "miacode_export_snapshot_v2";

struct VideoExportSnapshot {
    miacode::preview::scene::PreviewHudFontSettings hudFontSettings;
    QString schema = QString::fromLatin1(kVideoExportSnapshotSchema);
    QString jobId;
    QString createdAtUtc;
    QString chartTextUtf8;
    int difficultyId = 0;
    QString difficultyName;
    QString originalChartPath;
    QString secondChartPath;
    int secondDifficultyId = 0;
    bool combineDuoAchievement = false;
    QString secondChartTextUtf8;
    // A selection starting at zero still gets the intro. Its end may be trimmed.
    bool secondChartExtendToEnd = true;
    std::optional<miacode::chart_preview::MediaRanges> editorBeatDrops;
    std::optional<miacode::chart_preview::MediaRanges> secondEditorBeatDrops;
    QString projectDir;
    QString trackPath;
    QString backgroundMediaPath;
    QString skinDirectory;
    PreviewAudioSettings audioSettings;
    PreviewTimingSettings timingSettings;
    double backgroundBrightnessOuter = miacode::preview_video::kBackgroundBrightnessDefault;
    double backgroundBrightnessInner = miacode::preview_video::kBackgroundBrightnessInnerDefault;
    double layoutSquareScale = miacode::preview_video::kLayoutSquareScaleDefault;
    double fireworkBrightness = miacode::preview_video::kFireworkBrightnessDefault;
    PreviewFireworkStyle fireworkStyle = PreviewFireworkStyle::Standard;
    miacode::preview_video::PreviewEffects effects;
    QString infoStyle = QStringLiteral("default");
    CompletionDisplay completionDisplay = CompletionDisplay::Both;
    bool smoothBrightness = miacode::preview_video::kSmoothBrightnessDefault;
    PreviewOutlineVariant outlineVariant = PreviewOutlineVariant::Line;
    QString outlineImagePath;
    PreviewBackgroundScaleMode backgroundScaleMode = PreviewBackgroundScaleMode::FillCrop;
    double tapFlowSpeed = miacode::preview_gameplay::kPreviewTimingDefaultFlowSpeed;
    double touchFlowSpeed = miacode::preview_gameplay::kPreviewTimingDefaultFlowSpeed;
    double starFadeTiming = 0.0;
    bool slideEarlierSecondAndTextOnTop = miacode::preview_gameplay::kPreviewSlideEarlierSecondAndTextOnTop;
    PreviewTapJudgeTextDistance tapJudgeTextDistance = PreviewTapJudgeTextDistance::Inner;
    PreviewJudgeEffectStyle judgeEffectStyle = PreviewJudgeEffectStyle::Standard;
    bool muriAnalysisEnabled = true;
    MuriRenderOptions muriRenderOptions;
    double staticTapOnSlideThresholdSeconds =
        static_cast<double>(miacode::muri::kStaticTapOnSlideThresholdDefaultMs) / 1000.0;
    double exportStartSeconds = 0.0;
    double contentDurationSeconds = 0.0;
    int outputWidth = 1080;
    int outputHeight = 1080;
    int fps = 60;
    int audioBitrateKbps = 192;
    miacode::video_export::VideoEncodingSettings encoding;
    bool includePv = true;
    bool fullRangeExport = true;
    QString outputPath;
    VideoExportOutputMode outputMode = VideoExportOutputMode::Mp4;
    bool showTimestamp = true;
    bool showHandOrderAnnotations = true;
    bool showHandOrderWatermark = false;
    bool allowHandOrderWatermark = true;
    miacode::video_export::VideoWatermarkSettings videoWatermark;
    bool showMeasureLines = false;
    bool showJudgementSkeleton = false;
    bool showSlideJudgementTiming = false;
    bool slideTimingFromLaunchBeat = false;
    bool slideTimingEarlyPerfectFromHead = false;
    bool slideTimingAlwaysGradient = false;
    int measureLineMode = 0;
    int measureLineCustomBeats = 4;
    bool showObjectStatsHud = false;
    bool showChartInfoHud = false;
    bool showBpmHud = false;
    bool showCpsHud = false;
    bool showMeterHud = false;
    bool showModsHud = false;
    // Count-in on/off. The clock_count VALUE is always re-derived from the chart;
    // only this gate is serialized. Default true so legacy / CLI / batch snapshots
    // keep emitting the count-in; the video dialog's checkbox toggles it.
    bool clockCountEnabled = true;
    miacode::preview_gameplay::CenterDisplayMode centerDisplayMode =
        miacode::preview_gameplay::kDefaultCenterDisplayMode;
    int skinLoadWaitMs = 2000;
    IntroBannerSpec intro;
    QString introSoundFileName;

    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& object, VideoExportSnapshot* snapshot, QString* errorMessage = nullptr);
};

bool buildVideoExportTaskFromSnapshot(
    const VideoExportSnapshot& snapshot,
    VideoExportTask* task,
    QString* errorMessage = nullptr
);

// Reuse the worker's timing and offset rules when estimating a partner chart.
QString readVideoExportChartText(const QString& path, bool* usedSystemEncoding = nullptr);
double videoExportPartnerDuration(const QString& text, int difficultyId);

std::shared_ptr<const VideoExportChartData> prepareExportPartner(const VideoExportTask& task);
