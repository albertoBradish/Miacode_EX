#pragma once

#include "core/scene/PreviewFrameState.h"
#include "core/scene/PreviewLayerOrder.h"

#include "core/video/ChartPairLayout.h"

#include <QQuickItem>

class ExportQuickBackgroundItem;
class PreviewQuickHudLayer;
class PreviewQuickSceneRoot;

// Mounted only for a paired export, in the original render control's tree.
// The existing scene hosts A. This clipped item hosts B in local coordinates.
class ExportQuickChartPair final : public QQuickItem
{
public:
    explicit ExportQuickChartPair(QQuickItem* parent);
    void setFrameState(const miacode::preview::scene::PreviewFrameState& state);
    void applyGeometry(QSize output, bool chartPreview, bool fullBackground,
                       ExportQuickBackgroundItem* firstBackground, PreviewQuickSceneRoot* firstScene,
                       PreviewQuickHudLayer* firstHud);
    void sync(miacode::preview::scene::PreviewFrameState& first,
              miacode::preview::scene::PreviewRenderLayerFlags layers,
              bool backgroundVisible, bool fullBackground, qreal brightness);

private:
    miacode::preview::scene::PreviewFrameState state_;
    ExportQuickBackgroundItem* background_;
    PreviewQuickSceneRoot* scene_;
    PreviewQuickHudLayer* hud_;
};
