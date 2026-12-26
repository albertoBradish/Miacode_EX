#include "export/session/ExportQuickChartPair.h"

#include "export/session/ExportQuickBackgroundItem.h"
#include "preview/quick_scene/PreviewQuickHudLayer.h"
#include "preview/quick_scene/PreviewQuickSceneRoot.h"

ExportQuickChartPair::ExportQuickChartPair(QQuickItem* parent)
    : QQuickItem(parent)
    , background_(new ExportQuickBackgroundItem(this))
    , scene_(new PreviewQuickSceneRoot(this))
    , hud_(new PreviewQuickHudLayer(this))
{
    setClip(true);
    background_->setZ(-1.0);
    hud_->setZ(1.0);
    hud_->setTextColor(QColor(Qt::white));
    hud_->setShadowColor(QColor(0, 0, 0, 190));
    scene_->setFrameState(&state_);
    hud_->setFrameState(&state_);
}

void ExportQuickChartPair::setFrameState(const miacode::preview::scene::PreviewFrameState& state)
{
    state_ = state;
}

void ExportQuickChartPair::applyGeometry(QSize output, bool chartPreview, bool fullBackground,
                                        ExportQuickBackgroundItem* firstBackground,
                                        PreviewQuickSceneRoot* firstScene, PreviewQuickHudLayer* firstHud)
{
    const auto [a, b] = miacode::video_export::chartPairLayout(output, chartPreview);
    // Scene, HUD and brightness mask must use the very same local rectangle.
    // A PV intro has one full-canvas background behind both chart layers.
    firstBackground->setPosition(QPointF());
    firstBackground->setSize(fullBackground ? output : a.size());
    firstBackground->setClip(true);
    firstScene->setPosition(a.topLeft());
    firstScene->setSize(a.size());
    firstScene->setClip(true);
    firstScene->setIntroBackdropExtension(0);
    firstScene->setInnerBrightnessOnly(chartPreview);
    firstHud->setPosition(a.topLeft());
    firstHud->setSize(a.size());
    firstHud->setClip(true);

    setPosition(b.topLeft());
    setSize(b.size());
    background_->setSize(b.size());
    scene_->setSize(b.size());
    scene_->setInnerBrightnessOnly(chartPreview);
    hud_->setSize(b.size());
}

void ExportQuickChartPair::sync(miacode::preview::scene::PreviewFrameState& first,
                                miacode::preview::scene::PreviewRenderLayerFlags layers,
                                bool backgroundVisible, bool fullBackground, qreal brightness)
{
    state_.playheadSeconds = first.playheadSeconds;
    state_.hudPlayheadSecondsOverride = first.hudPlayheadSecondsOverride;
    state_.render.showTimestamp = first.render.showTimestamp;
    state_.render.showObjectStatsHud = first.render.showObjectStatsHud;
    state_.media = first.media;
    miacode::preview::scene::refreshPreviewFrameStateHudStatsSnapshot(state_);
    if (first.render.duoAchievement == miacode::preview::scene::DuoAchievementMode::Combined) {
        first.hudStatsSnapshot.combinedAchievement = miacode::preview::scene::combinedDuoAchievement(
            first.hudStatsSnapshot, state_.hudStatsSnapshot);
    }
    background_->setVisible(backgroundVisible && !fullBackground);
    if (backgroundVisible && !fullBackground) background_->setFrameState(state_, false, brightness);
    scene_->setLayerFlags(layers);
    hud_->setLayerFlags(layers);
    scene_->update();
    hud_->refreshExportFrame();
}
