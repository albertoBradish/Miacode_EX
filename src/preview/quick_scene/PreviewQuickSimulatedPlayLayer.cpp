#include "preview/quick_scene/PreviewQuickSimulatedPlayLayer.h"

#include "core/analysis/hand_order/HandPlaySimulation.h"
#include "core/scene/PreviewSceneConstants.h"
#include "core/scene/PreviewSceneMath.h"

#include <QColor>
#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {
using namespace miacode::hand_order;

const QColor leftColor(78, 179, 255);
const QColor rightColor(255, 104, 134);
const QColor unknownColor(232, 232, 232);
const QColor conflictColor(255, 200, 58);
const QColor liftColor(117, 233, 219);
const QColor shadow(11, 20, 34, 216);

QColor faded(QColor color, double alpha)
{
    color.setAlphaF(color.alphaF() * qBound(0.0, alpha, 1.0));
    return color;
}

class PlayGeometry
{
public:
    explicit PlayGeometry(const QRectF& playfield)
        : center_(playfield.center()), scale_(playfield.width() * playFieldRadius / miacode::preview::scene::kLogicalCanvasSize)
    {
        vertices.reserve(7168);
    }

    void disk(const QPointF& center, double radius, const QColor& color)
    {
        constexpr int segments = 24;
        QPointF prior = center + QPointF(radius, 0);
        for (int i = 1; i <= segments; ++i) {
            const QPointF next = center + polar(radius, i, segments);
            triangle(center, prior, next, color);
            prior = next;
        }
    }

    void ring(const QPointF& center, double radius, double width, const QColor& color, bool dashed = false)
    {
        constexpr int segments = 32;
        const double inner = qMax(0.0, radius - width);
        for (int i = 0; i < segments; ++i) {
            if (dashed && (i / 2) % 2) continue;
            const QPointF a = center + polar(radius, i, segments);
            const QPointF b = center + polar(radius, i + 1, segments);
            const QPointF c = center + polar(inner, i, segments);
            const QPointF d = center + polar(inner, i + 1, segments);
            triangle(a, b, c, color);
            triangle(c, b, d, color);
        }
    }

    void taper(const QPointF& from, const QPointF& to, double startRadius, double endRadius, const QColor& color)
    {
        const auto delta = to - from;
        const double length = std::hypot(delta.x(), delta.y());
        if (length < 1e-6) return;
        const QPointF normal(-delta.y() / length, delta.x() / length);
        triangle(from + normal * startRadius, from - normal * startRadius, to + normal * endRadius, color);
        triangle(to + normal * endRadius, from - normal * startRadius, to - normal * endRadius, color);
    }

    void stroke(const QPointF& from, const QPointF& to, double radius, const QColor& color)
    {
        taper(from, to, radius, radius, color);
    }

    void arm(const PlayArmPose& arm, const PlayHandMotion& hand, QColor color, int index, bool pressing)
    {
        const QPointF shoulder = arm.shoulder.toVector2D().toPointF();
        const QPointF elbow = arm.elbow.toVector2D().toPointF();
        const QPointF wrist = arm.wrist.toVector2D().toPointF();
        const QPointF palm = arm.palm.toVector2D().toPointF();
        const double emphasis = pressing ? 1.0 : std::isfinite(hand.targetSecond) ? 0.80 : 0.46;
        const QColor sleeve = faded(color.darker(145), 0.22 * emphasis);
        const QColor forearm = faded(color, (arm.lifted ? 0.49 : 0.31) * emphasis);
        constexpr double wristRadius = 0.066;
        const auto upper = elbow - shoulder;
        const double span = std::hypot(upper.x(), upper.y());
        if (span > 1e-6) {
            const QPointF normal(-upper.y() / span, upper.x() / span);
            const auto from = normal * 0.050;
            const auto to = normal * playUpperArmRadius;
            const auto clear = faded(sleeve, 0.0);
            vertex(shoulder + from, clear); vertex(shoulder - from, clear); vertex(elbow + to, sleeve);
            vertex(elbow + to, sleeve); vertex(shoulder - from, clear); vertex(elbow - to, sleeve);
        }
        disk(elbow, playUpperArmRadius, sleeve);
        const double outline = arm.lifted ? 0.014 : 0.006;
        taper(elbow, wrist, playUpperArmRadius + outline, wristRadius + outline,
            faded(shadow, (arm.lifted ? 0.64 : 0.33) * emphasis));
        taper(elbow, wrist, playUpperArmRadius, wristRadius, forearm);
        disk(wrist, wristRadius, forearm);

        const auto delta = palm - wrist;
        const double length = std::hypot(delta.x(), delta.y());
        const QPointF along = length > 1e-6 ? delta / length : QPointF(0, -1);
        const QPointF inward = (index == 0 ? 1 : -1) * QPointF(-along.y(), along.x());
        // The sensing footprint changes between a fingertip and a spread
        // palm. Keep the glove at life size and articulate the fingers.
        constexpr double radius = 0.108;
        const auto position = [&](double across, double forward) { return palm + radius * (inward * across + along * forward); };
        const QColor glove = faded(color, pressing ? 0.96 : 0.83 * emphasis);
        const auto knuckles = position(0.0, -0.69);
        const auto cuff = position(0.0, -1.45);
        stroke(wrist, cuff, 0.056, forearm);
        const double spread = qBound(0.0, (arm.palmRadius - 0.045) / 0.14, 1.0);
        const double curl = pressing && (hand.kind == PlayContactKind::Trace || hand.sweeping)
            ? 0.32 * (1.0 - spread) : 0.0;
        const auto finger = [&](double across, double front, double base, double width) {
            const auto from = position(base, -0.78);
            const auto tip = position(across, front);
            stroke(from, tip, width + 0.005, faded(shadow, emphasis));
            disk(tip, width + 0.005, faded(shadow, emphasis));
            stroke(from, tip, width, glove);
            disk(tip, width, glove);
        };
        finger(-0.51 - spread * 0.25, -0.34 - curl, -0.45, 0.016);
        finger(-0.20 - spread * 0.15, -0.12 - curl, -0.17, 0.018);
        finger(0.12, -0.03, 0.11, 0.019);
        finger(0.45 + spread * 0.14, -0.11, 0.39, 0.018);
        finger(0.82 + spread * 0.22, -0.47 - curl, 0.20, 0.022);
        taper(cuff, knuckles, 0.063, 0.081, shadow);
        taper(cuff, knuckles, 0.057, 0.075, glove);
        stroke(position(-0.50, -1.37), position(0.50, -1.37), 0.013, faded(shadow, emphasis));
        stroke(position(-0.47, -1.37), position(0.47, -1.37), 0.006, faded(color.lighter(130), emphasis));
        if (pressing) {
            disk(palm, 0.029, shadow);
            disk(palm, 0.020, Qt::white);
        }
        if (arm.lifted) ring(wrist, 0.081, 0.008, faded(liftColor, 0.82), true);
        if (hand.blocked) ring(palm, radius + 0.034, 0.015, conflictColor);
    }

    void triangle(const QPointF& a, const QPointF& b, const QPointF& c, const QColor& color)
    {
        vertex(a, color);
        vertex(b, color);
        vertex(c, color);
    }

    void vertex(const QPointF& point, const QColor& color)
    {
        const int alpha = color.alpha();
        const QPointF mapped = map(point);
        QSGGeometry::ColoredPoint2D value;
        value.set(mapped.x(), mapped.y(), color.red() * alpha / 255,
            color.green() * alpha / 255, color.blue() * alpha / 255, alpha);
        vertices.append(value);
    }

    QVector<QSGGeometry::ColoredPoint2D> vertices;
    QPointF map(const QPointF& point) const { return center_ + scale_ * point; }

private:
    static QPointF polar(double radius, int index, int segments)
    {
        const double angle = 2 * std::numbers::pi * index / segments;
        return {radius * std::cos(angle), radius * std::sin(angle)};
    }

    QPointF center_;
    double scale_;
};

void drawTrajectory(PlayGeometry& geometry, const PlayHandMotion& hand, const QColor& color)
{
    for (int i = 1; i < hand.trail.size(); ++i) {
        const double intensity = double(i) / (hand.trail.size() - 1);
        geometry.stroke(hand.trail.at(i - 1), hand.trail.at(i), 0.008 + 0.01 * intensity, faded(color, 0.67 * intensity));
    }
    auto previous = hand.contact;
    for (const auto& point : hand.approach) {
        if (std::hypot(point.x() - previous.x(), point.y() - previous.y()) < 0.04) continue;
        geometry.disk(point, 0.0085, faded(color, 0.65));
        previous = point;
    }
}

void drawCue(PlayGeometry& geometry, const PlayContactCue& cue, bool pressed)
{
    const bool unassigned = cue.hand == HandOrderHand::Unspecified;
    const QColor color = cue.block != PlayBlock::None ? conflictColor : unassigned ? unknownColor
        : cue.hand == HandOrderHand::Left ? leftColor : rightColor;
    const bool pending = cue.timeToContact > 0.0;
    const double radius = cue.kind == PlayContactKind::Trace ? 0.086
        : 0.097 + (pending ? 0.41 * cue.timeToContact : 0.19 * qMin(0.15, -cue.timeToContact));
    geometry.ring(cue.target, radius + 0.006, 0.024, faded(shadow, cue.opacity));
    geometry.ring(cue.target, radius, 0.015, faded(color, cue.opacity), unassigned || pending);
    if (cue.block != PlayBlock::None) {
        const QPointF offset(0.052, -0.082);
        geometry.disk(cue.target + offset, 0.052, shadow);
        geometry.stroke(cue.target + offset - QPointF(0.0, 0.029),
            cue.target + offset + QPointF(0.0, 0.004), 0.009, conflictColor);
        geometry.disk(cue.target + offset + QPointF(0.0, 0.024), 0.010, conflictColor);
    } else if (pressed && cue.strikes && !pending && cue.timeToContact >= -0.08)
        geometry.ring(cue.target, radius + 0.026, 0.008, faded(color, cue.opacity * 0.70));
}

void drawInterference(PlayGeometry& geometry, const PlayArmFrame& pose)
{
    if (pose.interference == PlayInterference::Clear) return;
    const auto point = pose.interferencePoint;
    if (pose.interference == PlayInterference::Lifted) return;
    geometry.disk(point, 0.10, shadow);
    geometry.ring(point, 0.102, 0.014, conflictColor);
    const QPointF a(0.041, 0.041), b(0.041, -0.041);
    geometry.stroke(point - a, point + a, 0.011, conflictColor);
    geometry.stroke(point - b, point + b, 0.011, conflictColor);
}

void drawButtons(PlayGeometry& geometry, const PlayContactFrame& frame, const PlayArmFrame& pose)
{
    for (int lane = 1; lane <= 8; ++lane) {
        const auto point = miacode::preview::scene::laneUnitVector(lane) * playExternalButtonRadius;
        QColor color(221, 222, 233, 180);
        bool pressed = false;
        for (int hand = 0; hand < 2; ++hand) {
            const auto& motion = frame.hands[hand];
            if (motion.buttonLane != lane || !playArmCanPress(pose, frame.hands, hand)) continue;
            color = hand == 0 ? leftColor : rightColor;
            pressed = true;
        }
        geometry.disk(point, 0.058, pressed ? color : shadow);
        geometry.ring(point, 0.059, pressed ? 0.012 : 0.008, color);
        if (pressed) geometry.disk(point, 0.020, faded(Qt::white, 0.85));
    }
}

} // namespace

QSGNode* updatePreviewSimulatedPlayLayer(QSGNode* oldNode, const HandPlaySimulation& simulation,
                                       double second, const QRectF& playfield)
{
    if (simulation.isEmpty() || !std::isfinite(second)) return nullptr;
    const auto [frame, pose] = simulation.sample(second);
    PlayGeometry drawing(playfield);
    drawButtons(drawing, frame, pose);
    drawTrajectory(drawing, frame.hands[0], leftColor);
    drawTrajectory(drawing, frame.hands[1], rightColor);
    const auto drawArm = [&](int hand) {
        drawing.arm(pose.arms[hand], frame.hands[hand], hand == 0 ? leftColor : rightColor, hand,
            playArmCanPress(pose, frame.hands, hand));
    };
    const auto armDepth = [&](int hand) {
        const auto& arm = pose.arms[hand];
        return arm.wrist.z() + arm.elbow.z();
    };
    const int behind = pose.arms[0].lifted != pose.arms[1].lifted
        ? (pose.arms[0].lifted ? 1 : 0) : (armDepth(0) <= armDepth(1) ? 0 : 1);
    drawArm(behind);
    drawArm(1 - behind);
    for (const auto& cue : frame.cues) {
        const int hand = cue.hand == HandOrderHand::Left ? 0 : 1;
        drawCue(drawing, cue, frame.hands[hand].source == cue.source && playArmCanPress(pose, frame.hands, hand));
    }
    drawInterference(drawing, pose);

    auto* node = static_cast<QSGGeometryNode*>(oldNode);
    if (node == nullptr) {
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
    geometry->allocate(drawing.vertices.size());
    std::copy(drawing.vertices.cbegin(), drawing.vertices.cend(), geometry->vertexDataAsColoredPoint2D());
    geometry->markVertexDataDirty();
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}
