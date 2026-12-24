#pragma once

#include "core/chart/ChartVersion.h"

#include <QColor>
#include <QImage>
#include <utility>

class QPainter;
class QRectF;

namespace miacode::preview::scene {
struct PreviewFrameState;
}

namespace miacode::preview::hud {

QImage loadVideoHudLogo(miacode::chart_version::Version version);
std::pair<QColor, QColor> videoHudThemeColors(miacode::chart_version::Version version);
void paintVideoHud(QPainter& painter, const scene::PreviewFrameState& state, const QRectF& stage);

}  // namespace miacode::preview::hud
