#pragma once

#include "core/scene/PreviewFrameState.h"
#include "core/scene/PreviewLayerOrder.h"

#include <QQuickItem>

class ExportQuickBackgroundItem;
class PreviewQuickHudLayer;
class PreviewQuickSceneRoot;

namespace miacode::video_export {

struct ChartPairLayout {
    QRect first;
    QRect second;
};

// The chart-preview intro reserves the left half for its banner. Partition
// the remaining pixels exactly, including odd dimensions such as 854 / 2.
inline ChartPairLayout chartPairLayout(QSize output, bool chartPreview)
{
    const int x = chartPreview ? output.width() / 2 : 0;
    const int w = output.width() - x;
    const int h = output.height();
    if (w >= h) {
        return {{x, 0, w / 2, h}, {x + w / 2, 0, w - w / 2, h}};
    }
    return {{x, 0, w, h / 2}, {x, h / 2, w, h - h / 2}};
}

} // namespace miacode::video_export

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
    void sync(const miacode::preview::scene::PreviewFrameState& first,
              miacode::preview::scene::PreviewRenderLayerFlags layers,
              bool backgroundVisible, bool fullBackground, qreal brightness);

private:
    miacode::preview::scene::PreviewFrameState state_;
    ExportQuickBackgroundItem* background_;
    PreviewQuickSceneRoot* scene_;
    PreviewQuickHudLayer* hud_;
};
