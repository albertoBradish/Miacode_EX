#include "export/video_export/VideoExportEncoding.h"

#include "audio/PreviewAudioMixConfig.h"
#include "common/GpuDevicePolicy.h"
#include "core/chart/ChartAssetPaths.h"
#include "core/video/ChartPairLayout.h"
#include "export/video_export/EncoderProbeCache.h"
#include "export/video_export/VideoExportAudioRenderPlan.h"
#include "export/video_export/VideoExportSettings.h"

#include <QFileInfo>
#include <QtMath>

#include <cmath>

namespace miacode::video_export {
namespace {

// Average bits per pixel per frame of each quality level (high, standard, small)
// with the settings in VideoExportEncoderProfiles.cpp. Measured 2026-11-13 on 30 s
// chart exports at 1080x1080@60 with a PV and a still background, at VMAF about
// 97.5 / 94.5 / 89. Encoders without their own row use the libx264 row.
constexpr double kX264BitsPerPixel[] = {0.066, 0.040, 0.0275};
constexpr double kAmfBitsPerPixel[] = {0.114, 0.077, 0.052};
constexpr double kMediaFoundationBitsPerPixel[] = {0.185, 0.125, 0.070};

constexpr qint64 kMp4FixedOverheadBytes = 64 * 1024;
// Sample size, chunk offset and sync entries per sample, rounded up.
constexpr qint64 kMp4BytesPerSample = 12;
constexpr int kAacSamplesPerFrame = 1024;

qint64 bytesForKbps(qint64 kbps, double seconds)
{
    return qRound64(static_cast<double>(kbps) * 125.0 * seconds);
}

// NVENC CQ measurements, 1080-square at 60 fps. Columns are the static floor,
// marginal motion per tap/s and extra moving background cost, all in kbps.
struct NvencProfile {
    double still;
    double tap;
    double pv;
};
constexpr NvencProfile kNvencProfiles[] = {
    {190, 1900, 3800}, {140, 1160, 2150}, {110, 780, 1350}
};

double chartMotion(const VideoExportChartData& chart, double start, double seconds, QSize size,
                   double layoutScale, const NvencProfile& profile)
{
    if (seconds <= 0 || size.isEmpty()) return 0;
    const double end = start + seconds;
    double events = 0;
    for (const auto& note : chart.noteMarkers) {
        if (note.second >= end || (note.second < start && note.endSecond <= start)) continue;
        const bool slide = note.type == QLatin1String("slide") || note.type == QLatin1String("wifi");
        if (note.second >= start) {
            events += slide ? 1.8 : 1.0;
            if (note.isFirework) events += 0.5;
        }
        // Sustained motion also matters for a selection starting mid-note.
        if (note.endSecond > note.second) {
            const double overlap = qMin(end, note.endSecond) - qMax(start, note.second);
            events += qMax(0.0, overlap) * (slide ? 1.5 : 0.5);
        }
    }
    const double density = events / seconds;
    const double side = qMin(size.width(), size.height());
    const double aspect = qMax(size.width(), size.height()) / side;
    const double scale = side / 1080.0 * layoutScale / miacode::preview_video::kLayoutSquareScaleDefault;
    // Dense patterns reuse pixels. A wider canvas adds less motion than a larger playfield.
    return profile.tap * density / (1.0 + 0.045 * density)
        * std::pow(scale, 1.35) * std::pow(aspect, 0.22);
}

}  // namespace

VideoEncodingSettings normalizedVideoEncodingSettings(VideoEncodingSettings settings)
{
    settings.sizeLimitMb = qBound(kVideoSizeLimitMinMb, settings.sizeLimitMb, kVideoSizeLimitMaxMb);
    settings.videoBitrateKbps = qBound(kVideoBitrateMinKbps, settings.videoBitrateKbps, kVideoBitrateMaxKbps);
    return settings;
}

QString videoRateModeToken(VideoRateMode mode)
{
    switch (mode) {
    case VideoRateMode::FileSize:
        return QStringLiteral("file_size");
    case VideoRateMode::CappedBitrate:
        return QStringLiteral("capped_bitrate");
    case VideoRateMode::Bitrate:
        return QStringLiteral("bitrate");
    case VideoRateMode::Quality:
    default:
        return QStringLiteral("quality");
    }
}

VideoRateMode videoRateModeFromToken(const QString& token, VideoRateMode fallback)
{
    for (const VideoRateMode mode : {VideoRateMode::Quality, VideoRateMode::FileSize, VideoRateMode::Bitrate, VideoRateMode::CappedBitrate}) {
        if (token.compare(videoRateModeToken(mode), Qt::CaseInsensitive) == 0) {
            return mode;
        }
    }
    return fallback;
}

QString videoQualityLevelToken(VideoQualityLevel level)
{
    switch (level) {
    case VideoQualityLevel::High:
        return QStringLiteral("high");
    case VideoQualityLevel::Small:
        return QStringLiteral("small");
    case VideoQualityLevel::Standard:
    default:
        return QStringLiteral("standard");
    }
}

VideoQualityLevel videoQualityLevelFromToken(const QString& token, VideoQualityLevel fallback)
{
    for (const VideoQualityLevel level :
         {VideoQualityLevel::High, VideoQualityLevel::Standard, VideoQualityLevel::Small}) {
        if (token.compare(videoQualityLevelToken(level), Qt::CaseInsensitive) == 0) {
            return level;
        }
    }
    return fallback;
}

QString videoRateControlToken(VideoRateControl control)
{
    switch (control) {
    case VideoRateControl::AverageBitrate:
        return QStringLiteral("abr");
    case VideoRateControl::CappedBitrate:
        return QStringLiteral("capped");
    case VideoRateControl::ConstantQuality:
    default:
        return QStringLiteral("cq");
    }
}

qint64 qualityLevelReferenceKbps(
    VideoQualityLevel level, int width, int height, int fps, const QString& encoder)
{
    const double* table = encoder.endsWith(QLatin1String("_amf"))
        ? kAmfBitsPerPixel
        : (encoder.endsWith(QLatin1String("_mf")) ? kMediaFoundationBitsPerPixel : kX264BitsPerPixel);
    const double bitsPerPixel = table[static_cast<int>(level)];
    const double pixelsPerSecond =
        static_cast<double>(qMax(1, width)) * qMax(1, height) * qMax(1, fps);
    return qMax<qint64>(1, qRound64(bitsPerPixel * pixelsPerSecond / 1000.0));
}

QString plannedVideoEncoder()
{
    const auto cache = encoderProbeCache();
    const QString preferred = cache ? cache->preferredHardwareEncoder().trimmed().toLower() : QString();
    if (!preferred.isEmpty()) return preferred;
#ifdef Q_OS_WIN
    // Before the first export, follow Windows probe order without running FFmpeg on the UI thread.
    static const bool hasNvidia = [] {
        for (const auto& adapter : miacode::gpu::enumerateHighPerformanceAdapters())
            if (adapter.vendorId == 0x10de && !adapter.software) return true;
        return false;
    }();
    if (hasNvidia) return QStringLiteral("h264_nvenc");
#endif
    return QStringLiteral("libx264");
}

qint64 qualityEstimateKbps(const VideoExportTask& task, const VideoExportTiming& timing, const QString& encoder)
{
    const bool hevc = encoder == QLatin1String("hevc_nvenc");
    if (task.encoding.mode != VideoRateMode::Quality || (!hevc && encoder != QLatin1String("h264_nvenc"))
        || timing.outputFrameCount <= 0 || task.fps <= 0 || task.outputWidth <= 0 || task.outputHeight <= 0)
        return 0;

    const auto& profile = kNvencProfiles[static_cast<int>(task.encoding.quality)];
    const int frames = timing.outputFrameCount;
    const int intro = qMin(frames, timing.introFrameCount);
    const int lead = qMin(frames - intro, qRound(timing.leadInSeconds * task.fps));
    const int body = frames - intro - lead;
    const QSize canvas(task.outputWidth, task.outputHeight);
    const double area = double(canvas.width()) * canvas.height() / (1080.0 * 1080.0);
    const double mediaScale = std::pow(area, 0.8);
    const bool video = task.includePv && miacode::chart_assets::isVideoBackgroundPath(task.backgroundMediaPath);
    const bool normal = usesBackgroundMedia(backgroundPolicyForRenderMode(task.muriRenderOptions.renderMode));
    double pv = video ? profile.pv * mediaScale : 0.0;
    if (video && body > 0) {
        // A nearly static MP4 needs far less than the moving-background reference.
        // Use the whole file as a conservative proxy for the selected segment,
        // allowing 2x for transcoding. Never probe or decode media on the UI thread.
        const qint64 bytes = QFileInfo(task.backgroundMediaPath).size();
        if (bytes > 0) {
            const double sourceKbps = double(bytes) * task.fps / (125.0 * body);
            pv = qMin(pv, 2.0 * sourceKbps);
        }
    }
    const double still = profile.still * std::sqrt(area);
    const double layout = miacode::preview_video::normalizedLayoutSquareScale(task.layoutSquareScale);
    const auto motion = [&](double start, int count, bool split) {
        const double seconds = double(count) / task.fps;
        if (!task.secondChart) {
            const QSize panel = split ? QSize(canvas.width() / 2, canvas.height()) : canvas;
            return chartMotion(task, start, seconds, panel, layout, profile);
        }
        const auto pair = chartPairLayout(canvas, split);
        return chartMotion(task, start, seconds, pair.first.size(), layout, profile)
            + chartMotion(*task.secondChart, start, seconds, pair.second.size(), layout, profile);
    };
    double total = (lead + body) * still + body * (motion(task.exportStartSeconds, body, false) + (normal ? pv : 0));
    if (intro > 0) {
        // The card and wipe have a fixed motion cost. Only the selected preview
        // segment carries moving media and (in chart mode) the right-hand chart.
        const int preview = task.intro.pvPreview
            ? qMin(intro, qRound(introPreviewMusicSeconds(task.intro) * task.fps)) : 0;
        const bool chart = task.intro.chartPreview && preview > 0;
        const double card = task.intro.pvPreview ? 1.45 : 2.0;
        total += intro * profile.tap * card * mediaScale;
        if (normal || chart) total += preview * pv;
        if (chart) total += preview * motion(task.intro.pvPreviewStartSeconds, preview, true);
    }
    const double frameScale = std::pow(task.fps / 60.0, 0.75);
    return qMax<qint64>(1, qRound64(total / frames * frameScale * (hevc ? 0.76 : 1.0)));
}

VideoRateInputs videoRateInputsForTask(const VideoExportTask& task, const VideoExportTiming& timing)
{
    VideoRateInputs inputs;
    inputs.width = task.outputWidth;
    inputs.height = task.outputHeight;
    inputs.fps = task.fps;
    inputs.videoFrameCount = timing.outputFrameCount;
    inputs.seconds = timing.outputSeconds;
    inputs.audioKbps = normalizedVideoExportAudioBitrateKbps(task.audioBitrateKbps);
    inputs.encoder = plannedVideoEncoder();
    const auto forced = qEnvironmentVariable("MIACODE_EXPORT_FORCE_ENCODER").trimmed().toLower();
    inputs.qualityEstimateKbps = qualityEstimateKbps(task, timing, forced.isEmpty() ? inputs.encoder : forced);
    return inputs;
}

qint64 estimatedMp4OverheadBytes(int videoFrameCount, double seconds)
{
    const double audioFrames = std::ceil(
        qMax(0.0, seconds) * miacode::preview_audio::kMixSampleRate / kAacSamplesPerFrame);
    return kMp4FixedOverheadBytes
        + kMp4BytesPerSample * (qMax(0, videoFrameCount) + static_cast<qint64>(audioFrames));
}

VideoRatePlan planVideoRate(const VideoEncodingSettings& requested, const VideoRateInputs& inputs)
{
    const VideoEncodingSettings settings = normalizedVideoEncodingSettings(requested);
    const double seconds = qMax(0.001, inputs.seconds);
    const qint64 audioBytes = inputs.audioBytes >= 0 ? inputs.audioBytes : bytesForKbps(inputs.audioKbps, seconds);
    const qint64 overheadBytes = estimatedMp4OverheadBytes(inputs.videoFrameCount, seconds);

    VideoRatePlan plan;
    plan.mode = settings.mode;
    plan.quality = settings.quality;
    plan.audioKbps = inputs.audioKbps;
    switch (settings.mode) {
    case VideoRateMode::FileSize: {
        plan.control = VideoRateControl::CappedBitrate;
        plan.sizeLimitBytes = static_cast<qint64>(settings.sizeLimitMb) * 1000 * 1000;
        // With maxrate = bufsize = T the encoder writes at most T x (seconds + 1) bits.
        const qint64 videoBytes = plan.sizeLimitBytes - audioBytes - overheadBytes;
        plan.videoKbps = videoBytes > 0
            ? static_cast<qint64>(std::floor(static_cast<double>(videoBytes) * 8.0 / 1000.0 / (seconds + 1.0)))
            : 0;
        plan.maxRateKbps = plan.videoKbps;
        plan.bufSizeKbps = plan.videoKbps;
        plan.valid = plan.videoKbps >= kVideoBudgetMinKbps;
        break;
    }
    case VideoRateMode::CappedBitrate: {
        plan.control = VideoRateControl::CappedBitrate;
        // Reserve 100 ms of VBV burst inside every second, not just once
        // across the whole movie. The AAC track has its own budget.
        const double window = qMin(1.0, seconds);
        plan.videoKbps = static_cast<qint64>(std::floor(settings.videoBitrateKbps * window / (window + 0.1)));
        plan.maxRateKbps = plan.videoKbps;
        plan.bufSizeKbps = plan.videoKbps / 10;
        plan.valid = plan.videoKbps >= kVideoBudgetMinKbps;
        break;
    }
    case VideoRateMode::Bitrate:
        plan.control = VideoRateControl::AverageBitrate;
        plan.videoKbps = settings.videoBitrateKbps;
        plan.maxRateKbps = qRound64(plan.videoKbps * 1.5);
        plan.bufSizeKbps = plan.videoKbps * 2;
        plan.valid = true;
        break;
    case VideoRateMode::Quality:
    default:
        plan.control = VideoRateControl::ConstantQuality;
        plan.videoKbps = qualityLevelReferenceKbps(
            settings.quality, inputs.width, inputs.height, inputs.fps, inputs.encoder);
        plan.maxRateKbps = qRound64(plan.videoKbps * 1.5);
        plan.bufSizeKbps = plan.videoKbps * 2;
        plan.valid = true;
        break;
    }
    if (plan.valid) {
        const qint64 estimate = settings.mode == VideoRateMode::Quality && inputs.qualityEstimateKbps > 0
            ? inputs.qualityEstimateKbps : plan.videoKbps;
        plan.estimatedBytes = bytesForKbps(estimate, seconds) + audioBytes + overheadBytes;
    }
    return plan;
}

}  // namespace miacode::video_export
