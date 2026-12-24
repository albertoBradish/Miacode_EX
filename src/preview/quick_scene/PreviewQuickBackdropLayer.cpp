#include "preview/quick_scene/PreviewQuickBackdropLayer.h"

#include "preview/quick_scene/PreviewTextureRepository.h"
#include "preview/quick_scene/PreviewVideoHud.h"
#include "core/chart/ChartTiming.h"
#include "core/scene/PreviewSceneGeometry.h"

#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>
#include <QSGNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <array>
#include <cmath>
#include <numbers>

namespace {

constexpr int kSegments = 224;
constexpr double kTurn = 2.0 * std::numbers::pi;

const auto& circleDirections()
{
    static const auto directions = [] {
        std::array<QPointF, kSegments + 1> points;
        for (int i = 0; i <= kSegments; ++i) {
            const double a = kTurn * i / kSegments;
            points[i] = {std::sin(a), -std::cos(a)};
        }
        return points;
    }();
    return directions;
}

} // namespace

QSGNode* PreviewQuickBackdropLayer::updateBeatNode(
    QSGNode* oldNode, const miacode::preview::scene::PreviewFrameState& state, const QSize& renderSize) const
{
    using namespace miacode::preview::scene;
    const auto& setting = state.render.effects.beat;
    if (!setting.active() || state.timingPoints.isEmpty() || !std::isfinite(state.playheadSeconds)) return nullptr;
    const auto timing = miacode::chart::timingAt(state.timingPoints, state.playheadSeconds);
    if (!std::isfinite(timing.quarterBeat) || !(timing.bpm > 0)) return nullptr;
    const double phase = timing.quarterBeat - std::floor(timing.quarterBeat);
    const double fade = std::pow(0.5 + 0.5 * std::cos(kTurn * phase), 1.8);
    const auto [primary, secondary] = miacode::preview::hud::videoHudThemeColors(
        state.render.videoHudVersion.value_or(miacode::chart_version::Version{}));
    const auto field = playfieldRectForStage(stageRectForSize(renderSize), state.render.layoutSquareScale);
    const double unit = field.width() / 1080.0;
    // Even the inner chords stay outside the complete skin circle and its AA fringe.
    // Geometry has no sampled alpha or filtering footprint inside this boundary.
    const double radius = (field.width() * 0.5 + qMax(2.0, 4.0 * unit)) / std::cos(std::numbers::pi / kSegments);
    const auto& dirs = circleDirections();
    const double strength = setting.strength();
    auto* node = static_cast<QSGGeometryNode*>(oldNode);
    if (!node) {
        node = new QSGGeometryNode;
        auto* geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
        geometry->setVertexDataPattern(QSGGeometry::DynamicPattern);
        node->setGeometry(geometry);
        node->setFlag(QSGNode::OwnsGeometry);
        node->setMaterial(new QSGVertexColorMaterial);
        node->setFlag(QSGNode::OwnsMaterial);
    }
    auto* geometry = node->geometry();
    const bool bars = setting.style == 2;
    const bool waves = setting.style == 1;
    const int count = bars ? kSegments / 2 : kSegments * (waves ? 4 : 2);
    if (geometry->vertexCount() != count * 6) geometry->allocate(count * 6);
    auto* vertex = geometry->vertexDataAsColoredPoint2D();
    const auto quad = [&](QPointF a, QPointF b, QPointF c, QPointF d,
                          const QColor& color, double from, double to) {
        const auto put = [&](QPointF point, double opacity) {
            const double alpha = strength * opacity;
            point += field.center();
            (vertex++)->set(static_cast<float>(point.x()), static_cast<float>(point.y()),
                qRound(color.red() * alpha), qRound(color.green() * alpha),
                qRound(color.blue() * alpha), qRound(255 * alpha));
        };
        put(a, from); put(b, from); put(c, to);
        put(c, to); put(b, from); put(d, to);
    };
    const auto band = [&](double start, double peak, double end, const QColor& color, double alpha) {
        const double a = radius + start * unit;
        const double b = radius + peak * unit;
        const double c = radius + end * unit;
        for (int i = 0; i < kSegments; ++i) {
            const auto& left = dirs[i];
            const auto& right = dirs[i + 1];
            quad(left * a, right * a, left * b, right * b, color, 0, alpha);
            quad(left * b, right * b, left * c, right * c, color, alpha, 0);
        }
    };
    if (bars) {
        for (int i = 0; i < kSegments; i += 2) {
            const auto& dir = dirs[i];
            const bool accent = (i % 14) == 0;
            const double wave = 0.5 + 0.5 * std::cos(kTurn * (8.0 * i / kSegments + timing.quarterBeat / 4.0));
            const double height = (accent ? 14.0 : 6.0) + fade * (18 + 32 * wave);
            const QPointF side = QPointF(-dir.y(), dir.x()) * qMax(0.6, (accent ? 3.0 : 2.2) * unit);
            const QPointF base = dir * radius;
            const QPointF tip = dir * (radius + height * unit);
            quad(base - side, base + side, tip - side, tip + side,
                 accent ? secondary : primary, 0.36 + fade * 0.59, 0.22 + fade * 0.55);
        }
    } else if (waves) {
        for (int i = 0; i < 2; ++i) {
            const double t = phase - i * 0.16;
            const double offset = qMax(0.0, t) * 108;
            const double alpha = t < 0 ? 0 : std::pow(1 - phase, 1.5) * (i ? 0.69 : 1.0);
            const double width = qMax(8.0, 1.8 / unit);
            band(offset, offset + width * 0.375, offset + width, i ? secondary : primary, alpha);
        }
    } else {
        band(0, 12 + fade * 6, 52 + fade * 46, primary, 0.10 + 0.56 * fade);
    }
    geometry->markVertexDataDirty();
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

QSGNode* PreviewQuickBackdropLayer::updateNode(
    QSGNode* oldNode,
    const miacode::preview::scene::PreviewFrameState& state,
    const QSize& renderSize,
    QQuickWindow* window,
    PreviewTextureRepository* textures
) const
{
    if (state.assets.outlineImage.isNull() || window == nullptr || textures == nullptr) {
        return nullptr;
    }

    QSGTexture* texture = textures->textureForImage(state.assets.outlineImage);
    if (texture == nullptr) {
        return nullptr;
    }
    texture->setFiltering(QSGTexture::Linear);

    auto* node = dynamic_cast<QSGSimpleTextureNode*>(oldNode);
    if (node == nullptr) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(false);
    }

    node->setTexture(texture);
    node->setRect(
        miacode::preview::scene::playfieldRectForStage(
            miacode::preview::scene::stageRectForSize(renderSize),
            state.render.layoutSquareScale
        )
    );
    node->setFiltering(QSGTexture::Linear);
    return node;
}
