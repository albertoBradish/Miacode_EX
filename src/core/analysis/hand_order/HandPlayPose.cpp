#include "core/analysis/hand_order/HandPlayPose.h"

#include "core/analysis/hand_order/HandPlayContacts.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace miacode::hand_order {
namespace {
constexpr double epsilon = 1e-6;
constexpr double armExtensionTarget = 0.88;
constexpr double fingertipRadius = 0.038;
constexpr double wristClearance = 0.21;
constexpr double raisedWristClearance = 0.36;
constexpr double highWristClearance = 0.49;
constexpr double tilt = playCabinetTiltDegrees * std::numbers::pi / 180.0;
const double verticalProjection = std::cos(tilt);
const double normalProjection = std::sin(tilt);

double upperArmLength(const PlayProfile& profile)
{
    return profile.heightCm * PlayProfile::upperArmRatio * (profile.armReachPercent / 100.0) / playCabinetFieldRadiusCm;
}

double forearmLength(const PlayProfile& profile)
{
    return profile.heightCm * 0.15 * (profile.armReachPercent / 100.0) / playCabinetFieldRadiusCm;
}

QVector3D shoulderPosition(int hand, const PlayProfile& profile, double offsetCm, double depthCm = 0.0,
                           double lateralCm = 0.0)
{
    const double overCenter = profile.shoulderHeightCm() + offsetCm - playCabinetCenterCm;
    const double distance = profile.standingDistanceCm + depthCm;
    const double horizontal = (hand == 0 ? -1.0 : 1.0) * profile.heightCm * 0.115 + lateralCm;
    return QVector3D(horizontal / playCabinetFieldRadiusCm,
        (distance * normalProjection - overCenter * verticalProjection) / playCabinetFieldRadiusCm,
        (distance * verticalProjection + overCenter * normalProjection) / playCabinetFieldRadiusCm);
}

QVector3D interpolate(const QVector3D& a, const QVector3D& b, double t)
{
    return a + (b - a) * static_cast<float>(t);
}

struct ArmAdjustment {
    double wristDepth = wristClearance;
    double wristAngle = 0.0;
    double elbowAngle = 0.0;
};

double contactDepth(const PlayHandMotion& motion)
{
    return motion.buttonLane > 0 && !motion.screen ? playButtonDepth : 0.0;
}

QVector3D wristPosition(const QVector3D& palm, const QVector3D& shoulder, const ArmAdjustment& adjustment)
{
    // The wrist trails towards the elbow rather than pointing exactly at
    // the shoulder projection. Passing under a shoulder must not reverse
    // the glove by 180 degrees at a single point.
    auto towardBody = shoulder.toVector2D() - palm.toVector2D();
    const double y = towardBody.y() + 0.33;
    towardBody.setY(static_cast<float>(0.14 + 0.5 * (y + std::hypot(y, 0.12))));
    const auto along = towardBody.normalized();
    const QVector2D across(-along.y(), along.x());
    const double pitch = (adjustment.wristDepth - wristClearance) / (highWristClearance - wristClearance);
    const auto offset = (along * std::cos(adjustment.wristAngle) + across * std::sin(adjustment.wristAngle))
        * (playPalmLength * (1.0 - 0.48 * pitch));
    return palm + QVector3D(offset, adjustment.wristDepth);
}

PlayArmPose armPose(int hand, const PlayHandMotion& motion, double palmRadius,
                   const PlayProfile& profile, double bodyOffsetCm, double distanceOffsetCm,
                   double lateralOffsetCm, const ArmAdjustment& adjustment, double outerGrip)
{
    const double side = hand == 0 ? -1 : 1;
    PlayArmPose arm;
    arm.shoulder = shoulderPosition(hand, profile, bodyOffsetCm, distanceOffsetCm, lateralOffsetCm);
    arm.palmRadius = motion.palmRadius > 0.0 ? motion.palmRadius : palmRadius;
    auto pose = adjustment;
    pose.wristDepth = qMax(pose.wristDepth, std::lerp(wristClearance, 0.42, motion.wristLift));
    arm.lifted = pose.wristDepth > wristClearance + 0.07;
    arm.spread = adjustment.wristAngle != 0.0 || adjustment.elbowAngle != 0.0;
    // Only a fingertip reaches the input plane. A raised wrist can keep the
    // same ground contact while the other hand passes at a different depth.
    const double freeDepth = adjustment.wristDepth > wristClearance ? qMax(0.28, motion.freeDepth) : motion.freeDepth;
    arm.palm = QVector3D(motion.contact.x(), motion.contact.y(),
        motion.touching ? contactDepth(motion) : freeDepth);
    if (outerGrip > 0.0) {
        // Press across the key instead of covering the tracing fingers
        // immediately inside it. Keep the fingertip fixed on the key.
        const auto neutral = (wristPosition(arm.palm, arm.shoulder, {}) - arm.palm).toVector2D().normalized();
        auto tangent = QVector2D(-arm.palm.y(), arm.palm.x()).normalized();
        const double preference = side * tangent.x() + 0.72 * tangent.y();
        const double rotation = neutral.x() * tangent.y() - neutral.y() * tangent.x();
        pose.wristAngle += outerGrip * qBound(-1.0, preference / 0.28, 1.0)
            * std::asin(qBound(-0.94, rotation, 0.94));
    }
    arm.wrist = wristPosition(arm.palm, arm.shoulder, pose);

    const QVector3D axis = arm.wrist - arm.shoulder;
    const double actualReach = axis.length();
    const double upper = upperArmLength(profile), lower = forearmLength(profile);
    const double reach = qBound(std::abs(upper - lower) + epsilon, actualReach, upper + lower - epsilon);
    const QVector3D direction = actualReach > epsilon ? axis.normalized() : QVector3D(0, -1, 0);
    arm.reachable = actualReach >= std::abs(upper - lower) - epsilon && actualReach <= upper + lower + epsilon;
    if (!arm.reachable) {
        const QVector3D change = arm.shoulder + direction * static_cast<float>(reach) - arm.wrist;
        arm.wrist += change;
        arm.palm += change;
    }
    const double along = (upper * upper - lower * lower + reach * reach) / (2 * reach);
    const double bend = std::sqrt(qMax(0.0, upper * upper - along * along));
    // Keep the elbow's reference vector away from the shoulder-to-wrist
    // axis. A fixed z pole flips the elbow on high diagonal reaches.
    const QVector3D outward(0.63 * side, 0.72, -0.55 * direction.z());
    auto bendDirection = outward - direction * QVector3D::dotProduct(direction, outward);
    if (bendDirection.lengthSquared() < epsilon)
        bendDirection = QVector3D::crossProduct(direction, QVector3D(1, 0, 0));
    bendDirection.normalize();
    if (adjustment.elbowAngle != 0.0) {
        const auto perpendicular = QVector3D::crossProduct(direction, bendDirection);
        bendDirection = bendDirection * static_cast<float>(std::cos(adjustment.elbowAngle))
            + perpendicular * static_cast<float>(std::sin(adjustment.elbowAngle));
    }
    const auto jointCenter = arm.shoulder + direction * static_cast<float>(along);
    arm.elbow = jointCenter + bendDirection * static_cast<float>(bend);
    constexpr double minimumDepth = playUpperArmRadius + 0.025;
    if (arm.elbow.z() < minimumDepth) {
        // Rotate only as far as the cabinet clearance requires, preserving
        // both bone lengths instead of flipping to the far side of the arc.
        const QVector3D normal(0, 0, 1);
        const auto towardPlayer = (normal - direction * direction.z()).normalized();
        const double span = towardPlayer.z() * bend;
        const double tiltAmount = qBound(-1.0, (minimumDepth - jointCenter.z()) / qMax(epsilon, span), 1.0);
        auto tangent = QVector3D::crossProduct(direction, towardPlayer);
        if (QVector3D::dotProduct(tangent, bendDirection) < 0.0) tangent = -tangent;
        arm.elbow = jointCenter + towardPlayer * static_cast<float>(bend * tiltAmount)
            + tangent * static_cast<float>(bend * std::sqrt(1.0 - tiltAmount * tiltAmount));
        arm.reachable &= arm.elbow.z() >= minimumDepth - epsilon;
    }
    return arm;
}

struct Capsule {
    QVector3D start;
    QVector3D end;
    double radius;
};

std::array<Capsule, 5> armVolumes(const PlayArmPose& arm)
{
    const auto lowerForearm = interpolate(arm.elbow, arm.wrist, 0.68);
    const auto knuckles = interpolate(arm.palm, arm.wrist, 0.36);
    return {{{arm.shoulder, arm.elbow, playUpperArmRadius},
             {arm.elbow, lowerForearm, playForearmRadius},
             {lowerForearm, arm.wrist, 0.053},
             {arm.wrist, knuckles, 0.066},
             {knuckles, arm.palm, fingertipRadius}}};
}

std::pair<QVector3D, QVector3D> closestPoints(const Capsule& a, const Capsule& b)
{
    const auto u = a.end - a.start;
    const auto v = b.end - b.start;
    const auto w = a.start - b.start;
    const double aa = QVector3D::dotProduct(u, u), bb = QVector3D::dotProduct(u, v);
    const double cc = QVector3D::dotProduct(v, v), dd = QVector3D::dotProduct(u, w);
    const double ee = QVector3D::dotProduct(v, w);
    const double determinant = aa * cc - bb * bb;
    double s = determinant > epsilon ? qBound(0.0, (bb * ee - cc * dd) / determinant, 1.0) : 0.0;
    double t = cc > epsilon ? (bb * s + ee) / cc : 0.0;
    if (t < 0.0 || t > 1.0 || cc <= epsilon) {
        t = qBound(0.0, t, 1.0);
        s = aa > epsilon ? qBound(0.0, (bb * t - dd) / aa, 1.0) : 0.0;
    }
    return {interpolate(a.start, a.end, s), interpolate(b.start, b.end, t)};
}

struct Clearance {
    double gap = std::numeric_limits<double>::infinity();
    QPointF point;
};

Clearance armClearance(const std::array<PlayArmPose, 2>& arms)
{
    Clearance result;
    const auto leftVolumes = armVolumes(arms[0]);
    const auto rightVolumes = armVolumes(arms[1]);
    for (const auto& left : leftVolumes) for (const auto& right : rightVolumes) {
        const auto [a, b] = closestPoints(left, right);
        const double gap = (a - b).length() - left.radius - right.radius;
        if (gap < result.gap) {
            result.gap = gap;
            result.point = ((a + b) * 0.5f).toVector2D().toPointF();
        }
    }
    return result;
}

} // namespace

double playReadyY(const PlayProfile& profile)
{
    const double offsetCm = playCabinetCenterCm - profile.readyHandHeightCm();
    return qBound(-0.84, offsetCm / (playCabinetFieldRadiusCm * verticalProjection), 0.84);
}

bool playArmCanPress(const PlayArmFrame& pose, const std::array<PlayHandMotion, 2>& hands, int hand)
{
    if (!hands[hand].touching || !pose.arms[hand].reachable) return false;
    const int other = 1 - hand;
    if (pose.interference != PlayInterference::Collision || !hands[other].touching || !pose.arms[other].reachable) return true;
    const auto priority = [](PlayContactKind kind) {
        return kind == PlayContactKind::Hold ? 2 : kind == PlayContactKind::Trace ? 1 : 0;
    };
    if (hands[hand].kind != hands[other].kind)
        return priority(hands[hand].kind) > priority(hands[other].kind);
    const double reach = (pose.arms[hand].wrist - pose.arms[hand].shoulder).length();
    const double otherReach = (pose.arms[other].wrist - pose.arms[other].shoulder).length();
    return std::abs(reach - otherReach) < epsilon ? hand == 0 : reach < otherReach;
}

PlayBodyOffset preferredBodyOffset(const std::array<PlayHandMotion, 2>& hands, const PlayProfile& profile)
{
    const double total = upperArmLength(profile) + forearmLength(profile);
    const double comfortable = armExtensionTarget * total;
    // Lower or raise the shoulders only when the current reach benefits.
    // A free hand approaching an imminent target is considered before impact.
    struct Target { double vertical; double depth; double horizontal; };
    std::array<Target, 2> targets{};
    int count = 0;
    const QVector3D vertical(0, -verticalProjection, normalProjection);
    const QVector3D depth(0, normalProjection, verticalProjection);
    for (int hand = 0; hand < 2; ++hand) {
        const auto& motion = hands[hand];
        if (motion.source < 0) continue;
        const bool grounded = motion.touching || motion.blocked || !std::isfinite(motion.targetSecond);
        const auto point = grounded ? motion.contact : motion.nextTarget;
        const auto shoulder = shoulderPosition(hand, profile, 0.0);
        const auto delta = wristPosition(QVector3D(point.x(), point.y(), contactDepth(motion)), shoulder, {}) - shoulder;
        const double along = QVector3D::dotProduct(delta, vertical);
        targets[count++] = {along, QVector3D::dotProduct(delta, depth), delta.x()};
    }
    if (count == 0) return {};
    if (std::all_of(targets.cbegin(), targets.cbegin() + count, [&](const Target& target) {
            const double squared = target.horizontal * target.horizontal + target.vertical * target.vertical
                + target.depth * target.depth;
            return squared >= 0.53 * 0.53 * total * total && squared <= comfortable * comfortable;
        })) return {};
    const auto cost = [&](PlayBodyOffset body) {
        const double offset = body.verticalCm / playCabinetFieldRadiusCm;
        const double standOff = body.distanceCm / playCabinetFieldRadiusCm;
        const double lateral = body.lateralCm / playCabinetFieldRadiusCm;
        double result = 0.22 * offset * offset + 0.49 * standOff * standOff + 0.80 * lateral * lateral;
        for (int i = 0; i < count; ++i) {
            const auto target = targets[i];
            const double gap = target.vertical - offset;
            const double forwardGap = target.depth - standOff;
            const double sideGap = target.horizontal - lateral;
            const double reach = std::hypot(sideGap, gap, forwardGap);
            const double strain = qMax(0.0, reach - comfortable);
            const double excess = qMax(0.0, reach - total);
            result += strain * strain * 2.0 + excess * excess * 40.0;
            // Leave room to bend the elbows instead of standing against the glass.
            const double cramped = qMax(0.0, 0.53 * total - reach);
            result += cramped * cramped * 3.0;
        }
        return result;
    };
    const auto minimize = [](double first, double last, const auto& evaluate) {
        for (int i = 0; i < 9; ++i) {
            const double a = (2 * first + last) / 3.0;
            const double b = (first + 2 * last) / 3.0;
            if (evaluate(a) < evaluate(b)) last = b;
            else first = a;
        }
        const double chosen = (first + last) / 2.0;
        return std::abs(chosen) < 0.5 ? 0.0 : chosen;
    };
    PlayBodyOffset result;
    for (int pass = 0; pass < 2; ++pass) {
        if (profile.automaticHeight) result.verticalCm = minimize(-profile.lowerLimitCm, profile.raiseLimitCm,
            [&](double y) { return cost({y, result.distanceCm, result.lateralCm}); });
        if (profile.automaticDistance) result.distanceCm = minimize(
            -qMin(profile.forwardLimitCm, qMax(0, profile.standingDistanceCm - 15)), profile.backwardLimitCm,
            [&](double z) { return cost({result.verticalCm, z, result.lateralCm}); });
        bool needsStep = false;
        for (int i = 0; i < count; ++i) {
            const auto& target = targets[i];
            const double reach = std::hypot(target.horizontal,
                target.vertical - result.verticalCm / playCabinetFieldRadiusCm,
                target.depth - result.distanceCm / playCabinetFieldRadiusCm);
            needsStep |= reach > 0.94 * total;
        }
        if (needsStep) result.lateralCm = minimize(-PlayProfile::lateralLimitCm, PlayProfile::lateralLimitCm,
            [&](double x) { return cost({result.verticalCm, result.distanceCm, x}); });
    }
    return result;
}

PlayArmFrame resolvePlayArms(const std::array<PlayHandMotion, 2>& hands, double palmRadius,
                            const PlayProfile& profile, double bodyOffsetCm, double distanceOffsetCm,
                            double lateralOffsetCm)
{
    std::array<double, 2> outerGrip{};
    const auto difference = hands[0].contact - hands[1].contact;
    const double distance = std::hypot(difference.x(), difference.y());
    if (distance < 0.55) {
        const double left = std::hypot(hands[0].contact.x(), hands[0].contact.y());
        const double right = std::hypot(hands[1].contact.x(), hands[1].contact.y());
        const double weight = qBound(0.0, (0.55 - distance) / 0.26, 1.0)
            * qBound(0.0, (qMax(left, right) - 0.91) / 0.13, 1.0)
            * qBound(0.0, std::abs(left - right) / 0.22, 1.0);
        outerGrip[left > right ? 0 : 1] = weight * weight * (3.0 - 2.0 * weight);
    }
    const auto pose = [&](int hand, const ArmAdjustment& adjustment) {
        return armPose(hand, hands[hand], palmRadius, profile, bodyOffsetCm, distanceOffsetCm,
            lateralOffsetCm, adjustment, outerGrip[hand]);
    };
    constexpr double wristTurn = std::numbers::pi / 4.0;
    constexpr double elbowTurn = std::numbers::pi / 3.0;
    constexpr std::array adjustments{
        ArmAdjustment{}, ArmAdjustment{raisedWristClearance},
        ArmAdjustment{wristClearance, wristTurn}, ArmAdjustment{wristClearance, -wristTurn},
        ArmAdjustment{wristClearance, 0.0, elbowTurn}, ArmAdjustment{wristClearance, 0.0, -elbowTurn},
        ArmAdjustment{raisedWristClearance, wristTurn}, ArmAdjustment{raisedWristClearance, -wristTurn},
        ArmAdjustment{raisedWristClearance, 0.0, elbowTurn}, ArmAdjustment{raisedWristClearance, 0.0, -elbowTurn},
        ArmAdjustment{highWristClearance}, ArmAdjustment{highWristClearance, wristTurn},
        ArmAdjustment{highWristClearance, -wristTurn}
    };
    PlayArmFrame frame;
    frame.arms = {pose(0, {}), pose(1, {})};
    if (hands[0].source < 0 && hands[1].source < 0) return frame;

    for (int hand = 0; hand < 2; ++hand) {
        auto& arm = frame.arms[hand];
        if (arm.reachable || hands[hand].source < 0) continue;
        for (std::size_t i = 1; i < adjustments.size() && !arm.reachable; ++i) {
            auto alternative = pose(hand, adjustments[i]);
            if (alternative.reachable) arm = alternative;
        }
        if (!arm.reachable) {
            frame.interference = PlayInterference::OutOfReach;
            frame.interferencePoint = hands[hand].contact;
            frame.interferenceHand = hand;
            break;
        }
    }
    if (frame.interference == PlayInterference::OutOfReach) return frame;

    const bool grounded = hands[0].touching && hands[1].touching;
    if (grounded && (frame.arms[0].palm - frame.arms[1].palm).length() < 2.0 * fingertipRadius - epsilon) {
        frame.interference = PlayInterference::Collision;
        frame.interferencePoint = (hands[0].contact + hands[1].contact) * 0.5;
        return frame;
    }
    auto best = armClearance(frame.arms);
    frame.interferencePoint = best.point;
    if (best.gap >= -epsilon) {
        if (frame.arms[0].lifted || frame.arms[1].lifted) frame.interference = PlayInterference::Lifted;
        return frame;
    }

    auto preferred = frame.arms;
    const auto consider = [&](const std::array<PlayArmPose, 2>& candidate) {
        if (!candidate[0].reachable || !candidate[1].reachable) return false;
        const auto clearance = armClearance(candidate);
        if (clearance.gap > best.gap) {
            best = clearance;
            preferred = candidate;
        }
        return clearance.gap >= -epsilon;
    };
    const auto finish = [&] {
        frame.arms = preferred;
        if (best.gap < -epsilon && grounded) {
            frame.interference = PlayInterference::Collision;
            frame.interferencePoint = best.point;
        } else if (frame.arms[0].lifted || frame.arms[1].lifted) {
            frame.interference = PlayInterference::Lifted;
        }
        return frame;
    };

    std::array<std::array<PlayArmPose, adjustments.size()>, 2> alternatives;
    const int yielding = hands[1].touching && !hands[0].touching ? 0 : 1;
    const auto initial = frame.arms;
    for (int hand : {yielding, 1 - yielding}) {
        auto candidate = initial;
        for (std::size_t i = 1; i < adjustments.size(); ++i) {
            alternatives[hand][i] = candidate[hand] = pose(hand, adjustments[i]);
            if (consider(candidate)) return finish();
        }
    }
    for (std::size_t left = 1; left < adjustments.size(); ++left)
        for (std::size_t right = 1; right < adjustments.size(); ++right)
            if (consider({alternatives[0][left], alternatives[1][right]})) return finish();
    return finish();
}

} // namespace miacode::hand_order
