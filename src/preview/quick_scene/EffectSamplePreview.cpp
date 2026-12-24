#include "preview/quick_scene/EffectSamplePreview.h"

#include "core/chart/parser/SimaiParser.h"
#include "preview/runtime/PreviewRuntime.h"

using namespace miacode::preview::scene;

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
    if (effects.trail.enabled) state_.playheadSeconds = phase_ < 0 ? 0.80 : 0.54 + phase_ * 0.46;
    else if (effects.judge.enabled) state_.playheadSeconds = phase_ < 0 ? 0.075 : phase_ * 0.46;
    else state_.playheadSeconds = phase_ < 0 ? 0.045 : phase_ * 0.5;
    update();
}
