#pragma once

#include <optional>

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringView>
#include <QTransform>
#include <QVector>

namespace miacode::timeline {

enum class TimelineAxisMode {
    Horizontal,
    Falling,
    Rising,
};

inline TimelineAxisMode timelineAxisModeForToken(QStringView token)
{
    if (token == u"falling") return TimelineAxisMode::Falling;
    if (token == u"rising") return TimelineAxisMode::Rising;
    return TimelineAxisMode::Horizontal;
}

inline qreal timelinePlayheadAnchor(TimelineAxisMode mode, qreal timeExtent, qreal timelineLeft)
{
    // Both vertical modes start time at the judgement edge. Falling mirrors Y.
    if (mode == TimelineAxisMode::Horizontal) return timeExtent * 0.5;
    return qMin(timeExtent, qMax(timelineLeft + 8.0, timeExtent * 0.12));
}

// Scene layers use (time, lane) coordinates. The projection maps them to the
// item without changing source time or moving the surrounding QML controls.
struct TimelineAxisProjection {
    TimelineAxisMode mode = TimelineAxisMode::Horizontal;
    qreal timeExtent = 0.0;

    bool vertical() const { return mode != TimelineAxisMode::Horizontal; }
    int direction() const { return mode == TimelineAxisMode::Falling ? -1 : 1; }

    QSize axisSize(QSize screenSize) const
    {
        return vertical() ? screenSize.transposed() : screenSize;
    }

    QPointF toAxis(const QPointF& position) const
    {
        if (!vertical()) return position;
        return QPointF(mode == TimelineAxisMode::Falling ? timeExtent - position.y() : position.y(), position.x());
    }

    QTransform toScreenTransform() const
    {
        if (!vertical()) return {};
        return QTransform(0, direction(), 1, 0, 0, mode == TimelineAxisMode::Falling ? timeExtent : 0.0);
    }
};

struct TimelineDropRegion {
    double start = -1.0;
    double end = -1.0;
    QString label;

    bool valid() const { return qIsFinite(start) && qIsFinite(end) && start >= 0.0 && end > start; }
    bool operator==(const TimelineDropRegion&) const = default;
};

enum class TimelineLaneOrder {
    Natural,
    Rotated,
    Reversed,
    RotatedReversed,
};

inline TimelineLaneOrder timelineLaneOrderForToken(QStringView token)
{
    if (token == u"rotated") return TimelineLaneOrder::Rotated;
    if (token == u"reversed") return TimelineLaneOrder::Reversed;
    if (token == u"rotated_reversed") return TimelineLaneOrder::RotatedReversed;
    return TimelineLaneOrder::Natural;
}

inline int timelineLaneForSlot(TimelineLaneOrder order, int slot)
{
    // The permutations are self-inverse and leave the Touch lane in place.
    if (slot < 1 || slot > 8) return slot;
    switch (order) {
    case TimelineLaneOrder::Natural: return slot;
    case TimelineLaneOrder::Rotated: return (slot + 3) % 8 + 1;
    case TimelineLaneOrder::Reversed: return 9 - slot;
    case TimelineLaneOrder::RotatedReversed: return (12 - slot) % 8 + 1;
    }
    return slot;
}

inline int timelineSlotForLane(TimelineLaneOrder order, int lane)
{
    return timelineLaneForSlot(order, lane);
}

struct Layout {
    QSize viewportSize;
    int timelineLeft = 0;
    int timelineTop = 0;
    qreal timelineHeight = 0.0;
    qreal laneHeight = 0.0;
    int laneCount = 0;
    int leadingCenteringPadding = 0;
    int trailingCenteringPadding = 0;
    int contentWidth = 0;
    double displayStartSeconds = 0.0;
    double displayEndSeconds = 0.0;
    double pixelsPerSecond = 0.0;
    double contentScale = 1.0;
    double maxNavigableSecond = 0.0;
};

enum class GlyphShape {
    Circle,
    Diamond,
    RoundedRect,
};

struct Rect {
    QRectF rect;
    QColor color;
};

struct Line {
    QPointF start;
    QPointF end;
    QColor color;
    qreal width = 1.0;
};

struct Triangle {
    QPointF a;
    QPointF b;
    QPointF c;
    QColor color;
};

struct TimelineCommentHitArea {
    QRectF rect;
    double second = 0.0;
    QString text;
};

struct TextLabel {
    QString text;
    QPointF topLeft;
    QFont font;
    QColor color;
    QSizeF logicalSize;
};

struct Glyph {
    QRectF rect;
    GlyphShape shape = GlyphShape::Circle;
    QColor fillColor;
    QColor strokeColor;
    qreal strokeWidth = 0.0;
    qreal radius = 0.0;
    quint64 locationId = 0;
    QString tooltipText;
};

struct MarkerPlacement {
    double second = 0.0;
    bool useTriggerSecond = false;
    QString tooltipText;
};

inline bool operator==(
    const MarkerPlacement& left,
    const MarkerPlacement& right)
{
    return qFuzzyCompare(left.second + 1.0, right.second + 1.0)
        && left.useTriggerSecond == right.useTriggerSecond
        && left.tooltipText == right.tooltipText;
}

struct Sprite {
    QPointF center;
    QString spriteType;
    qreal scale = 1.0;
    qreal rotationDegrees = 0.0;
    bool mirrorX = false;
    bool selected = false;
};

struct HoldSpan {
    int startX = 0;
    int endX = 0;
    qreal rowTop = 0.0;
    qreal laneHeight = 0.0;
    QString spriteType;
    qreal baseIconScale = 1.0;
    QColor fallbackColor;
    qreal fallbackWidth = 1.0;
    bool selected = false;
};

struct Scene {
    TimelineAxisMode axisMode = TimelineAxisMode::Horizontal;
    TimelineLaneOrder laneOrder = TimelineLaneOrder::Natural;
    QSize viewportSize;
    TimelineAxisProjection axisProjection() const { return {axisMode, qreal(viewportSize.width())}; }
    int timelineLeft = 0;
    int timelineTop = 0;
    qreal timelineHeight = 0.0;
    qreal laneHeight = 0.0;
    int laneCount = 0;
    // Sub-pixel — see BuildRequest::horizontalScrollValue.
    double horizontalScrollValue = 0.0;
    int headerLeftLimit = 0;
    int headerRightLimit = 0;
    int headerMarkerLeftLimit = 0;
    int headerMarkerRightLimit = 0;
    int leadingCenteringPadding = 0;
    int trailingCenteringPadding = 0;
    int contentWidth = 0;
    double displayStartSeconds = 0.0;
    double displayEndSeconds = 0.0;
    double visibleStartSecond = 0.0;
    double visibleEndSecond = 0.0;
    double pixelsPerSecond = 0.0;
    double contentScale = 1.0;
    double maxNavigableSecond = 0.0;
    int page = 0;
    quint64 appearanceRevision = 0;
    quint64 layoutRevision = 0;
    quint64 gridRevision = 0;
    quint64 waveformRevision = 0;
    quint64 headerRevision = 0;
    quint64 notesRevision = 0;
    quint64 overlayRevision = 0;
    quint64 overlayDynamicRevision = 0;
    QString skinDirectory;
    QVector<Rect> baseBackgroundRects;
    QVector<Rect> laneOverlayRects;
    QVector<Rect> waveformBars;
    QVector<Line> gridLines;
    QVector<Rect> dropRegionRects;
    std::optional<TextLabel> dropRegionLabel;
    QVector<Rect> frameRects;
    QVector<Line> frameLines;
    QVector<TextLabel> laneLabels;
    QVector<TextLabel> headerLabels;
    QVector<TimelineCommentHitArea> commentHitAreas;
    QVector<Triangle> headerMarkers;
    QVector<Rect> fireworkBands;
    QVector<Sprite> trackSprites;
    QVector<HoldSpan> holdSpans;
    QVector<Line> touchHoldLines;
    QVector<Line> selectionLines;
    QVector<Sprite> noteSprites;
    QVector<Glyph> muriDots;
    QVector<Glyph> noteHitAreas;
    bool hasEntryMarker = false;
    Triangle entryMarker;
    bool hasCursorMarker = false;
    Triangle cursorMarker;
    bool hasCursorLine = false;
    Line cursorLine;
    bool hasPlayheadLine = false;
    Line playheadLine;
    bool hasDragCenterLine = false;
    Line dragCenterLine;

};

}  // namespace miacode::timeline
