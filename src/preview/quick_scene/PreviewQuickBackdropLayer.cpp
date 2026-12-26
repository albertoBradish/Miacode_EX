#include "preview/quick_scene/PreviewQuickBackdropLayer.h"

#include "preview/quick_scene/PreviewTextureRepository.h"
#include "preview/quick_scene/PreviewVideoHud.h"
#include "core/scene/AudioSpectrum.h"
#include "core/scene/BeatEvents.h"
#include "core/scene/PreviewSceneGeometry.h"

#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>
#include <QSGNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <algorithm>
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

QSGGeometryNode* effectGeometryNode(QSGNode* oldNode)
{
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
    return node;
}

} // namespace

QSGNode* PreviewQuickBackdropLayer::updateDropNode(
    QSGNode* oldNode, const miacode::preview::scene::PreviewFrameState& state, const QSize& renderSize,
    qreal leftExtension) const
{
    using namespace miacode::preview::scene;
    const auto sample = sampleDropEffects(state);
    const bool flash = sample.flash > 0.0;
    bool bars = false;
    AudioSpectrum::Bands levels{};
    if (sample.spectrum > 0.0 && state.spectrum) {
        levels = state.spectrum->at(state.playheadSeconds);
        for (auto& level : levels) {
            level = std::isfinite(level) ? qBound(0.0f, level, 1.0f) : 0.0f;
            bars |= level > 0.0f;
        }
    }
    if (!flash && !bars) return nullptr;

    // The intro shares a backdrop with the card. Keep the skin exclusion in chart coordinates.
    const auto chart = stageRectForSize(renderSize);
    const auto field = playfieldRectForStage(chart, state.render.layoutSquareScale);
    const auto stage = chart.adjusted(-leftExtension, 0, 0, 0);
    const auto [primary, secondary] = miacode::preview::hud::videoHudThemeColors(
        state.render.videoHudVersion.value_or(miacode::chart_version::Version{}));
    constexpr int columns = AudioSpectrum::kBands * 2;
    const double step = stage.width() / columns;
    const double side = qMin(stage.width(), stage.height());
    const double radius = field.width() * 0.5 + qMax(2.0, side / 270.0);
    auto* node = effectGeometryNode(oldNode);
    auto* geometry = node->geometry();
    const int count = columns * 2 * (int(flash) + int(bars)) * 6;
    if (geometry->vertexCount() != count) geometry->allocate(count);
    // One batch, in painter order. The spectrum sits directly on the dimmed BGA.
    auto* vertex = geometry->vertexDataAsColoredPoint2D();
    const auto strip = [&](double left, double right, double edge, double leftDepth, double rightDepth,
                           const QColor& color, double outer, double inner) {
        const auto put = [&](double x, double y, double a) {
            (vertex++)->set(float(stage.left() + x), float(y), qRound(color.red() * a), qRound(color.green() * a),
                qRound(color.blue() * a), qRound(255 * a));
        };
        put(left, edge, outer); put(right, edge, outer); put(left, edge + leftDepth, inner);
        put(left, edge + leftDepth, inner); put(right, edge, outer); put(right, edge + rightDepth, inner);
    };
    std::array<double, columns> room;
    for (int i = 0; i < columns; ++i) {
        // Clip each whole strip at its nearest point to the skin, including the AA fringe.
        const double dx = std::max(0.0, std::abs(stage.left() + (i + 0.5) * step - field.center().x()) - step * 0.5);
        room[i] = std::max(0.0, field.center().y() - std::sqrt(std::max(0.0, radius * radius - dx * dx)));
    }
    if (bars) {
        using miacode::preview_video::PreviewEffects;
        const int style = state.render.effects.dropSpectrum.style;
        const auto bin = [](int i) { return qMin(i, columns - 1 - i); };
        const auto ribbonDepth = [&](int left, int right) {
            // Both adjacent strips share this edge and its most restrictive clearance.
            return std::min({room[left], room[right],
                side * 0.036 * (levels[bin(left)] + levels[bin(right)])});
        };
        for (int i = 0; i < columns; ++i) {
            const double x = i * step;
            const double level = levels[bin(i)];
            const double alpha = sample.spectrum * std::sqrt(level);
            const double depth = qMin(room[i], side * 0.085 * level);
            const QColor& accent = bin(i) % 7 == 0 ? secondary : primary;
            for (int sign : {1, -1}) {
                const double edge = sign > 0 ? 0.0 : stage.height();
                if (style == PreviewEffects::Ribbon) {
                    const double a = ribbonDepth(qMax(0, i - 1), i);
                    const double b = ribbonDepth(i, qMin(columns - 1, i + 1));
                    strip(x, x + step, edge, sign * a, sign * b, primary,
                        0.10 * sample.spectrum, 0.42 * sample.spectrum);
                } else if (style == PreviewEffects::Peaks) {
                    const double cap = qMin(depth, qMax(1.0, side / 270.0));
                    strip(x + step * 0.09, x + step * 0.91, edge + sign * (depth - cap),
                        sign * cap, sign * cap, accent, 0.46 * alpha, 0.58 * alpha);
                } else {
                    strip(x + step * 0.14, x + step * 0.86, edge, sign * depth, sign * depth,
                        accent, 0.52 * alpha, 0.20 * alpha);
                }
            }
        }
    }
    if (flash) {
        const QColor light(233, 247, 255);
        for (int i = 0; i < columns; ++i) {
            const double depth = qMin(room[i], side * 0.36);
            const double alpha = 0.26 * sample.flash * qMin(1.0, depth / (side * 0.14));
            strip(i * step, (i + 1) * step, 0.0, depth, depth, light, alpha, 0.0);
            strip(i * step, (i + 1) * step, stage.height(), -depth, -depth, light, alpha, 0.0);
        }
    }
    Q_ASSERT(vertex == geometry->vertexDataAsColoredPoint2D() + count);
    geometry->markVertexDataDirty();
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

PreviewIntroDropItem* PreviewIntroDropItem::attach(QObject* overlay)
{
    auto* slot = overlay ? overlay->findChild<QQuickItem*>(QStringLiteral("introDropSlot")) : nullptr;
    return slot ? new PreviewIntroDropItem(slot) : nullptr;
}

PreviewIntroDropItem::PreviewIntroDropItem(QQuickItem* slot) : QQuickItem(slot)
{
    setFlag(ItemHasContents);
    const auto resize = [this, slot] { setSize(QSizeF(slot->width(), slot->height())); };
    connect(slot, &QQuickItem::widthChanged, this, resize);
    connect(slot, &QQuickItem::heightChanged, this, resize);
    resize();
}

void PreviewIntroDropItem::sync(const miacode::preview::scene::PreviewFrameState& frame)
{
    if (!frame.render.effects.hasDropEffects() && !state_.render.effects.hasDropEffects()) return;
    state_.render.effects = frame.render.effects;
    state_.render.videoHudVersion = frame.render.videoHudVersion;
    state_.beatDrops = frame.beatDrops;
    state_.spectrum = frame.spectrum;
    state_.playheadSeconds = frame.playheadSeconds;
    update();
}

QSGNode* PreviewIntroDropItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*)
{
    auto* node = PreviewQuickBackdropLayer{}.updateDropNode(oldNode, state_, boundingRect().size().toSize());
    if (!node) delete oldNode;
    return node;
}

QSGNode* PreviewQuickBackdropLayer::updateBeatNode(
    QSGNode* oldNode, const miacode::preview::scene::PreviewFrameState& state, const QSize& renderSize) const
{
    using namespace miacode::preview::scene;
    const auto& setting = state.render.effects.beat;
    if (!setting.active() || !std::isfinite(state.playheadSeconds)) return nullptr;
    const bool bars = setting.style == 2;
    const bool waves = setting.style == 1;
    AudioSpectrum::Bands levels{};
    int barCount = 0;
    BeatPulse pulse{};
    if (bars) {
        // Audio time is independent of chart tempo, trigger selection and Drop.
        if (!state.spectrum) return nullptr;
        levels = state.spectrum->at(state.playheadSeconds);
        for (float& level : levels) {
            level = std::isfinite(level) ? qBound(0.0f, level, 1.0f) : 0.0f;
            if (level > 0) barCount += 2;
        }
        if (!barCount) return nullptr;
    } else {
        const auto sample = sampleBeatPulse(state);
        if (!sample) return nullptr;
        pulse = *sample;
    }
    const auto [primary, secondary] = miacode::preview::hud::videoHudThemeColors(
        state.render.videoHudVersion.value_or(miacode::chart_version::Version{}));
    const auto field = playfieldRectForStage(stageRectForSize(renderSize), state.render.layoutSquareScale);
    const double unit = field.width() / 1080.0;
    // Even the inner chords stay outside the complete skin circle and its AA fringe.
    // Geometry has no sampled alpha or filtering footprint inside this boundary.
    const double radius = (field.width() * 0.5 + qMax(2.0, 4.0 * unit)) / std::cos(std::numbers::pi / kSegments);
    const auto& dirs = circleDirections();
    const double strength = setting.strength() * pulse.strength;
    auto* node = effectGeometryNode(oldNode);
    auto* geometry = node->geometry();
    const int count = bars ? barCount : kSegments * (waves ? 4 : 2);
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
        static_assert(AudioSpectrum::kBands * 4 == kSegments);
        for (int i = 0; i < AudioSpectrum::kBands; ++i) {
            const double level = levels[i];
            if (level <= 0) continue;
            const bool accent = i % 7 == 0;
            // Half-bin offset keeps both ends of the mirrored spectrum distinct.
            const auto& direction = dirs[2 * i + 1];
            for (const auto dir : {direction, QPointF(-direction.x(), direction.y())}) {
                const QPointF side = QPointF(-dir.y(), dir.x()) * qMax(0.6, (accent ? 3.0 : 2.2) * unit);
                const QPointF base = dir * radius;
                const QPointF tip = dir * (radius + 76 * level * unit);
                quad(base - side, base + side, tip - side, tip + side,
                     accent ? secondary : primary, std::sqrt(level), 0.85 * level);
            }
        }
    } else if (waves) {
        for (int i = 0; i < 2; ++i) {
            const double t = pulse.phase - i * 0.16;
            const double offset = qMax(0.0, t) * 108;
            const double alpha = t < 0 ? 0 : std::pow(1 - pulse.phase, 1.5) * (i ? 0.69 : 1.0);
            const double width = qMax(8.0, 1.8 / unit);
            band(offset, offset + width * 0.375, offset + width, i ? secondary : primary, alpha);
        }
    } else {
        // A single hit only decays. The continuous envelope rises again into the next beat.
        const double angle = kTurn * pulse.phase * (pulse.oneShot ? 0.5 : 1.0);
        const double fade = std::pow(0.5 + 0.5 * std::cos(angle), 1.8);
        band(0, 12 + fade * 6, 52 + fade * 46, primary, pulse.oneShot ? 0.66 * fade : 0.10 + 0.56 * fade);
    }
    Q_ASSERT(vertex == geometry->vertexDataAsColoredPoint2D() + geometry->vertexCount());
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
