#pragma once

#include <algorithm>
#include <cmath>

namespace miacode::intro {

// The QML intro timeline is authored at 60 fps.
inline constexpr int kAuthoringFps = 60;
inline constexpr int kDurationFrames = 349;
inline constexpr double kDurationSeconds =
    static_cast<double>(kDurationFrames) / static_cast<double>(kAuthoringFps);  // ~5.82 s

// The cycle-2 wipe span (IntroOverlay.cycle2SpanFrames), shared by both intro
// styles. The classic intro starts it at frame 195; the PV preview starts it
// at the end of its card hold.
inline constexpr int kCycle2SpanFrames = 154;
// Frames from the cycle-2 start until the wipe fully covers the screen
// (IntroOverlay.mergeFrame).
inline constexpr int kCycle2MergeOffsetFrames = 75;

// PV-preview intro: no cycle-1 wipe and no opening SFX. The card holds over a
// PV + music excerpt. The closing wipe sweeps over the playing excerpt.
inline constexpr int kPvPreviewHoldFrames = 510;  // 8.5 s
inline constexpr double kPvPreviewHoldSeconds =
    static_cast<double>(kPvPreviewHoldFrames) / static_cast<double>(kAuthoringFps);
inline constexpr int kPvPreviewCoveredFrame = kPvPreviewHoldFrames + kCycle2MergeOffsetFrames;
inline constexpr int kPvPreviewDurationFrames = kPvPreviewHoldFrames + kCycle2SpanFrames;  // 664
// Full excerpts keep playing underneath the sweep until it closes.
inline constexpr double kPvPreviewAudioTailSeconds =
    static_cast<double>(kCycle2MergeOffsetFrames) / static_cast<double>(kAuthoringFps);  // 1.25 s
inline constexpr double kPvPreviewAudioFadeInSeconds = 0.8;
inline constexpr double kPvPreviewAudioFadeOutSeconds = 3.0;

// Short selections stop at their explicit endpoint; a full selection plays
// through the closing sweep in the preview, export and cover capture.
inline double previewSegmentSeconds(double start, double end, double mediaDuration = 0.0)
{
    const double selected = end - start;
    const double duration = selected > 0.0 && selected < kPvPreviewHoldSeconds - 1e-6
        ? selected : kPvPreviewHoldSeconds + kPvPreviewAudioTailSeconds;
    return mediaDuration > 0.0 ? std::clamp(mediaDuration - start, 0.0, duration) : duration;
}

// Express the wipe in its original animation frames. Only a selection shorter
// than the closing sweep speeds up the closing motion; the reveal keeps its pace.
struct PreviewWipeTiming {
    explicit PreviewWipeTiming(double playableSeconds)
        : coveredFrame(static_cast<int>(std::round(playableSeconds * kAuthoringFps))) {}

    int coveredFrame;
    int holdFrames() const { return std::max(0, coveredFrame - kCycle2MergeOffsetFrames); }
    int durationFrames() const { return coveredFrame + kCycle2SpanFrames - kCycle2MergeOffsetFrames; }
    int overlayFrame(int elapsedFrame) const {
        if (coveredFrame >= kCycle2MergeOffsetFrames) return elapsedFrame;
        if (elapsedFrame >= coveredFrame) return elapsedFrame + kCycle2MergeOffsetFrames - coveredFrame;
        return elapsedFrame * kCycle2MergeOffsetFrames / coveredFrame;
    }
};

// Authoring-frame length of the whole intro window for either style.
inline constexpr int introDurationFrames(bool pvPreview)
{
    return pvPreview ? kPvPreviewDurationFrames : kDurationFrames;
}

inline constexpr double introDurationSeconds(bool pvPreview)
{
    return static_cast<double>(introDurationFrames(pvPreview)) / static_cast<double>(kAuthoringFps);
}

// IntroOverlay.revealStart: the wipe starts uncovering the gameplay layers.
inline constexpr int kCycle2RevealOffsetFrames = 131;
inline constexpr int kChartPreviewHudRevealFrame = kPvPreviewHoldFrames + kCycle2RevealOffsetFrames;

// qrc locations (bundled via resources/intro.qrc + resources/app_icons.qrc).
inline constexpr char kOverlayQmlUrl[] = "qrc:/intro/qml/IntroOverlay.qml";
inline constexpr char kBannerTemplateUrl[] = "qrc:/intro/templates/maimai_banner.json";
inline constexpr char kLogoFallbackUrl[] = "qrc:/icons/app-original.png";
inline constexpr char kLogoFallbackResourcePath[] = ":/icons/app-original.png";
// Opening SFX, mixed at the FRONT of the export audio (output t=0 == intro
// start) over the silent front-pad. QFile/resource path form (no "qrc" scheme).
inline constexpr char kOpeningSfxResource[] = ":/intro/audio/track_start.wav";

// Map an export-frame index to the IntroOverlay `frame` (authored at 60 fps).
inline int authoringFrameForOutputFrame(int outputFrameIndex, int outputFps)
{
    if (outputFps <= 0) {
        return outputFrameIndex;
    }
    const double seconds = static_cast<double>(outputFrameIndex) / static_cast<double>(outputFps);
    return static_cast<int>(seconds * kAuthoringFps + 0.5);
}

// Number of export frames the intro pre-roll occupies at the given fps.
inline int introFrameCountForFps(int outputFps)
{
    const int fps = outputFps > 0 ? outputFps : kAuthoringFps;
    return static_cast<int>(kDurationSeconds * fps + 0.5);
}

}  // namespace miacode::intro
