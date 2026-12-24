#include "preview/quick_scene/EffectSamplePreview.h"

#include "core/chart/parser/SimaiParser.h"
#include "core/scene/AudioSpectrum.h"
#include "preview/runtime/PreviewRuntime.h"

using namespace miacode::preview::scene;

namespace {
// A visual swatch for the picker only. It never enters a playback or export scene.
std::shared_ptr<const AudioSpectrum> spectrumSwatch()
{
    static const auto sample = [] {
        auto result = std::make_shared<AudioSpectrum>();
        result->durationSeconds = 1.0;
        constexpr float pattern[] = {0.75f, 0.91f, 0.52f, 0.36f, 0.62f, 0.98f, 0.80f,
                                     0.42f, 0.31f, 0.53f, 0.65f, 0.36f, 0.41f, 0.60f};
        for (int step = 0; step < AudioSpectrum::kFramesPerSecond; ++step) {
            AudioSpectrum::Bands bands{};
            for (int i = 0; i < AudioSpectrum::kBands; ++i) {
                const float t = float(step) / AudioSpectrum::kFramesPerSecond;
                bands[i] = pattern[i % std::size(pattern)] * (0.72f + 0.28f * std::cos(6.283185f * (t + i * 0.19f)));
            }
            result->frames.push_back(bands);
        }
        return result;
    }();
    return sample;
}
}

EffectSamplePreview::EffectSamplePreview(QQuickItem* parent) : PreviewQuickSceneRoot(parent)
{
    setAcceptedMouseButtons(Qt::NoButton);
    setAcceptHoverEvents(false);
    state_.render.showHandOrderAnnotations = false;
    state_.render.showTimestamp = false;
    state_.render.layoutSquareScale = 1.0;
    setFrameState(&state_);
    setLayerFlags(BackdropLayer | GuideLayer | JudgeFireworkLayer | TrackLayer
                  | SlideMotionLayer | HeadLayer | JudgeLayer);
}

QObject* EffectSamplePreview::sourceRuntime() const { return source_; }

void EffectSamplePreview::setSourceRuntime(QObject* value)
{
    auto* runtime = qobject_cast<PreviewRuntime*>(value);
    if (runtime == source_) return;
    disconnect(assetConnection_);
    source_ = runtime;
    if (source_) {
        assetConnection_ = connect(source_, &PreviewRuntime::frameStateChanged,
                                   this, &EffectSamplePreview::refreshAssets);
        refreshAssets();
    }
    emit sourceRuntimeChanged();
}

void EffectSamplePreview::refreshAssets()
{
    if (!source_) return;
    const auto& frame = source_->frameState();
    if (state_.render.effects.beat.style == 2 && state_.render.effects.beat.enabled) {
        const auto spectrum = frame.spectrum ? frame.spectrum : spectrumSwatch();
        if (spectrum != state_.spectrum || (frame.spectrum && frame.playheadSeconds != state_.playheadSeconds)) {
            state_.spectrum = spectrum;
            updateTime();
        }
    }
    if (frame.skin.starImage.cacheKey() == state_.skin.starImage.cacheKey()
        && frame.assets.outlineImage.cacheKey() == state_.assets.outlineImage.cacheKey()
        && frame.judgeEffect.tapImage.cacheKey() == state_.judgeEffect.tapImage.cacheKey()
        && frame.render.judgeEffectStyle == state_.render.judgeEffectStyle
        && frame.render.videoHudVersion == state_.render.videoHudVersion) return;
    state_.skin = frame.skin;
    state_.assets = frame.assets;
    state_.judgeEffect = frame.judgeEffect;
    state_.render.judgeEffectStyle = frame.render.judgeEffectStyle;
    state_.render.videoHudVersion = frame.render.videoHudVersion;
    update();
}

void EffectSamplePreview::setSample(const QVariantMap& value)
{
    if (sample_ == value) return;
    const auto group = value.value(QStringLiteral("group")).toString();
    if (sample_.value(QStringLiteral("group")).toString() != group) {
        static const auto slide = SimaiParser::parseForTimeline(QStringLiteral("(120){4}2-6[4:1],,,E"));
        static const auto hit = SimaiParser::parseForTimeline(QStringLiteral("(120){4}1/8,,,E"));
        static const auto pulse = SimaiParser::parseForTimeline(QStringLiteral("(120){4},,,,E"));
        const auto& chart = group == "trail" ? slide : group == "judge" ? hit : pulse;
        state_.noteMarkers = chart.noteMarkers;
        state_.timingPoints = chart.timingPoints;
        ++state_.sceneContentRevision;
        ++state_.sceneStorageGeneration;
    }
    sample_ = value;
    state_.render.effects = {};
    auto& effects = state_.render.effects;
    auto& setting = group == "trail" ? effects.trail : group == "judge" ? effects.judge : effects.beat;
    setting.enabled = true;
    setting.style = value.value(QStringLiteral("style")).toInt();
    setting.intensity = qBound(0, value.value(QStringLiteral("intensity"), 70).toInt(), 100);
    if (group == "beat" && setting.style == 2)
        state_.spectrum = source_ && source_->frameState().spectrum ? source_->frameState().spectrum : spectrumSwatch();
    else state_.spectrum.reset();
    if (group == "beat") effects.beatInterval = value.value(QStringLiteral("interval"), 1.0).toDouble();
    updateTime();
    emit sampleChanged();
}

void EffectSamplePreview::setPhase(double value)
{
    if (!qIsFinite(value) || value == phase_) return;
    phase_ = value;
    updateTime();
    emit phaseChanged();
}

void EffectSamplePreview::updateTime()
{
    // Fixed, characteristic frames when idle. Hover only moves the sample.
    const auto& effects = state_.render.effects;
    if (state_.spectrum) {
        state_.playheadSeconds = source_ && source_->frameState().spectrum
            ? source_->frameState().playheadSeconds : (phase_ < 0 ? 0.2 : phase_ * 0.98);
    } else if (effects.trail.enabled) state_.playheadSeconds = phase_ < 0 ? 0.80 : 0.54 + phase_ * 0.46;
    else if (effects.judge.enabled) state_.playheadSeconds = phase_ < 0 ? 0.075 : phase_ * 0.46;
    else state_.playheadSeconds = phase_ < 0 ? 0.045 * effects.beatInterval : phase_ * 0.5;
    update();
}
