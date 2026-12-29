#include "preview/quick_scene/PreviewVideoHud.h"

#include "common/RuntimePaths.h"
#include "core/chart/ChartTiming.h"
#include "core/scene/PreviewFrameState.h"
#include "core/scene/PreviewSceneGeometry.h"

#include <QCache>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImageReader>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QPainterStateGuard>
#include <QTextLayout>

#include <algorithm>
#include <array>
#include <cmath>

namespace {

using miacode::chart_version::Family;
using miacode::chart_version::Version;
using miacode::preview::scene::DuoAchievementMode;
using miacode::preview::scene::PreviewFrameState;
using miacode::preview::scene::PreviewHudFontArea;

const QColor kInk(255, 252, 245);
const QColor kSecondaryInk(230, 231, 239);
constexpr qreal kColumnWidth = 341;
constexpr qreal kCompactCountsWidth = 244;
constexpr qreal kCompactCountsHeight = 248;
constexpr qreal kCompactCountsHeaderWidth = 170;
constexpr qreal kCompactCountsRowsTop = 65;
constexpr qreal kCompactTimingRowHeight = 78;
constexpr qreal kTimestampHeight = 82;
constexpr QPointF kCornerInset(22, 24);
constexpr qreal kCreditHeight = 28;

struct Palette {
    QColor primary;
    QColor secondary;
    QColor jewel;
    QColor paper;
};

struct VersionPalette {
    Family family;
    bool plus;
    QRgb primary;
    QRgb secondary;
    QRgb jewel;
    QRgb paper;
};

constexpr VersionPalette kPalettes[] = {
    {Family::Dx,       false, 0x34BFFF, 0xFFD231, 0xFF8039, 0xF5FCFF},
    {Family::Dx,       true,  0x21C3EE, 0x83E440, 0xFFC735, 0xECFFF8},
    {Family::Splash,   false, 0xD9EC43, 0x1FD5B7, 0xFFE85E, 0xF5FFDD},
    {Family::Splash,   true,  0x25A7FF, 0x5FF6C5, 0xFFBE50, 0xE9FBFF},
    {Family::Universe, false, 0x0EAEEF, 0x245BDF, 0xFFCB48, 0xE2F8FF},
    {Family::Universe, true,  0x32D6FB, 0xFF6FB0, 0xFFC847, 0xE5F8FF},
    {Family::Festival, false, 0xFF9C38, 0xFFDE5B, 0xC686F6, 0xFFF4D2},
    {Family::Festival, true,  0x4779EE, 0xB17CFF, 0xFFD78A, 0xF3EBFF},
    {Family::Buddies,  false, 0xFFBE28, 0xF67B36, 0x48C9FF, 0xFFFAE0},
    {Family::Buddies,  true,  0xFB5D93, 0x22CCF5, 0xFEE446, 0xFFF4F7},
    {Family::Prism,    false, 0x6DCFF7, 0x9EC6FF, 0xFFE3B2, 0xF1FAFF},
    {Family::Prism,    true,  0x97ADFF, 0xF4A6DD, 0x80EEEF, 0xF6F3FF},
    {Family::Circle,   false, 0xFF4C98, 0xFEBA38, 0x38DCFF, 0xFFF1F8},
    {Family::Circle,   true,  0x1BBEF0, 0xF84DA6, 0xFFD643, 0xEEF9FF},
    {Family::Magical,  false, 0x44C8A2, 0xE7B963, 0x9BE8F9, 0xF9F5D9},
};

Palette paletteFor(Version version)
{
    for (const auto& row : kPalettes) {
        if (row.family == version.family && row.plus == version.plus) {
            return {QColor::fromRgb(row.primary), QColor::fromRgb(row.secondary),
                    QColor::fromRgb(row.jewel), QColor::fromRgb(row.paper)};
        }
    }
    return {QColor(149, 187, 224), QColor(171, 178, 219), QColor(212, 218, 231), kInk};
}

QColor mix(const QColor& a, const QColor& b, qreal t)
{
    return QColor(qRound(a.red() * (1 - t) + b.red() * t),
        qRound(a.green() * (1 - t) + b.green() * t),
        qRound(a.blue() * (1 - t) + b.blue() * t));
}

QColor labelInk(const QColor& color)
{
    return mix(color, kInk, 0.18);
}

enum class Shadow { Label, Count, Heading, Hero };

struct ShadowStyle {
    int radius;
    QPointF offset;
    int opacity;
};

ShadowStyle shadowStyle(Shadow shadow)
{
    switch (shadow) {
    case Shadow::Count: return {1, {0.35, 1.0}, 209};
    case Shadow::Heading: return {3, {1.2, 3.4}, 87};
    case Shadow::Hero: return {4, {1.8, 5.0}, 87};
    default: return {2, {0.4, 1.3}, 148};
    }
}

struct TextShadow {
    QImage image;
    QPointF origin;
};

TextShadow rasterizeShadow(const QFont& font, const QString& text, Shadow kind)
{
    const auto style = shadowStyle(kind);
    const int radius = style.radius;
    const QRect bounds = QFontMetricsF(font).boundingRect(text).toAlignedRect()
        .adjusted(-radius - 2, -radius - 2, radius + 2, radius + 2);
    QImage mask(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    {
        QPainter glyphPainter(&mask);
        glyphPainter.setFont(font);
        glyphPainter.setPen(Qt::white);
        glyphPainter.drawText(QPointF(-bounds.topLeft()), text);
    }

    // Two separable passes, cached by the text run and its design-size font.
    const int width = mask.width();
    const int height = mask.height();
    QVector<quint16> horizontal(width * height);
    for (int y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(mask.constScanLine(y));
        int sum = 0;
        for (int x = 0; x < radius; ++x) sum += qAlpha(row[x]);
        for (int x = 0; x < width; ++x) {
            if (x + radius < width) sum += qAlpha(row[x + radius]);
            if (x > radius) sum -= qAlpha(row[x - radius - 1]);
            horizontal[y * width + x] = static_cast<quint16>(sum);
        }
    }
    const int diameter = 2 * radius + 1;
    const int denominator = 255 * diameter * diameter;
    for (int y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<QRgb*>(mask.scanLine(y));
        const int first = qMax(0, y - radius);
        const int end = qMin(height, y + radius + 1);
        for (int x = 0; x < width; ++x) {
            int sum = 0;
            for (int sy = first; sy < end; ++sy) sum += horizontal[sy * width + x];
            const int alpha = (sum * style.opacity + denominator / 2) / denominator;
            row[x] = qPremultiply(qRgba(11, 16, 29, alpha));
        }
    }
    return {std::move(mask), QPointF(bounds.topLeft()) + style.offset};
}

void drawText(QPainter& painter, const QPointF& baseline, const QString& text,
    const QFont& font, const QColor& ink, Shadow kind = Shadow::Label)
{
    if (text.isEmpty()) return;
    thread_local QCache<QString, TextShadow> shadows(4 * 1024 * 1024);
    const QString key = font.key() + QLatin1Char(':') + QString::number(static_cast<int>(kind))
        + QLatin1Char(':') + text;
    const TextShadow* shadow = shadows.object(key);
    if (!shadow) {
        auto result = rasterizeShadow(font, text, kind);
        const auto cost = result.image.sizeInBytes();
        shadows.insert(key, new TextShadow(std::move(result)), cost);
        shadow = shadows.object(key);
    }
    if (shadow) painter.drawImage(baseline + shadow->origin, shadow->image);
    painter.setFont(font);
    painter.setPen(ink);
    painter.drawText(baseline, text);
}

QFont fontFor(const PreviewFrameState& state, PreviewHudFontArea area, int size,
    QFont::Weight weight, bool tabular = false)
{
    QFont font = miacode::preview::scene::previewHudTimestampFontForArea(
        state.hudFontSettings, area, size, weight);
    font.setPixelSize(size);
    if (state.hudFontSettings.path(area).isEmpty() && font.family() == QLatin1String("Alibaba PuHuiTi 3.0")) {
        static const auto availableStyles = QFontDatabase::styles(font.family());
        const QString style = weight == QFont::Black ? QStringLiteral("115 Black")
            : weight == QFont::Normal ? QStringLiteral("55 Regular") : QString();
        if (!style.isEmpty() && availableStyles.contains(style)) font.setStyleName(style);
    }
    if (tabular) font.setFeature(QFont::Tag("tnum"), 1);
    return font;
}

QFont fittedFont(QFont font, const QString& text, qreal width, int minimumSize = 8)
{
    while (font.pixelSize() > minimumSize && QFontMetricsF(font).horizontalAdvance(text) > width) {
        font.setPixelSize(font.pixelSize() - 1);
    }
    return font;
}

void drawCell(QPainter& painter, qreal right, qreal baseline, const QString& text,
    const QFont& font, const QColor& ink, qreal maxWidth, Shadow shadow = Shadow::Count)
{
    const auto fitted = fittedFont(font, text, maxWidth);
    drawText(painter, {right - QFontMetricsF(fitted).horizontalAdvance(text), baseline},
        text, fitted, ink, shadow);
}

struct Placement {
    QPointF origin;
    qreal scale = 1.0;
    bool compact = false;

    void apply(QPainter& painter) const
    {
        painter.translate(origin);
        painter.scale(scale, scale);
    }
};

struct Layout {
    Placement chart;
    Placement timing;
    Placement stamp;
    Placement score;
    Placement counts;
};

Placement placeInCorner(const QRectF& stage, const QRectF& playfield,
    const QSizeF& size, const QPointF& inset, bool right, bool bottom,
    const QSizeF& nearCenter = {}, qreal fullWidthStartsAt = 0)
{
    const qreal radius = playfield.width() / 2.0 + 14;
    qreal minScale = 0;
    qreal maxScale = 1;
    // Test each band's edge nearest the centre. The count table can use a
    // narrower header before its full-width rows reach the wider corner.
    const auto fits = [&](qreal width, qreal depth, qreal scale) {
        const qreal inwardY = inset.y() + depth * scale;
        const qreal offset = qMax(0.0, stage.height() / 2 - inwardY);
        const qreal circleHalfWidth = std::sqrt(qMax(0.0, radius * radius - offset * offset));
        const qreal freeWidth = stage.width() / 2 - circleHalfWidth - inset.x();
        return inwardY <= stage.height() / 2 && (width + 6) * scale <= freeWidth;
    };
    for (int iteration = 0; iteration < 12; ++iteration) {
        const qreal scale = (minScale + maxScale) / 2;
        if (fits(size.width(), size.height() - fullWidthStartsAt, scale)
            && (nearCenter.isEmpty() || fits(nearCenter.width(), nearCenter.height(), scale)))
            minScale = scale;
        else
            maxScale = scale;
    }
    const qreal x = right ? stage.right() - inset.x() - size.width() * minScale : stage.left() + inset.x();
    const qreal y = bottom ? stage.bottom() - inset.y() - size.height() * minScale : stage.top() + inset.y();
    return {{x, y}, minScale, true};
}

Layout layoutFor(const QRectF& stage, const QRectF& playfield, const PreviewFrameState& state,
    bool deluxe)
{
    const qreal gutter = playfield.left();
    if (stage.width() >= 1.55 * stage.height() && gutter >= 240) {
        const qreal margin = 58;
        const qreal scale = qMin(1.0, (gutter - margin - 12) / kColumnWidth);
        const qreal right = stage.right() - margin - kColumnWidth * scale;
        return {{{margin, 166}, scale}, {{margin, 442}, scale}, {{margin, 885}, scale},
            {{right, 184}, scale}, {{right, 463}, scale}};
    }

    const auto stampInset = kCornerInset + QPointF(0, kCreditHeight + 12);
    const auto stamp = placeInCorner(stage, playfield, {246, kTimestampHeight}, stampInset, false, true);
    const auto timingInset = stampInset + QPointF(0, state.render.showTimestamp ? stamp.scale * kTimestampHeight + 18 : 0);
    const bool twoTimingRows = (state.render.showBpmHud || state.render.showMeterHud)
        && (state.render.showCpsHud || state.render.showModsHud);
    const qreal timingHeight = 74 + (twoTimingRows ? kCompactTimingRowHeight : 0);
    const bool bothRates = state.render.showObjectStatsHud && state.render.duoAchievement != DuoAchievementMode::Combined
        && resolvedCompletionDisplay(state.render.completionDisplay, deluxe) == CompletionDisplay::Both;
    return {
        placeInCorner(stage, playfield, {kColumnWidth, 251}, kCornerInset, false, false),
        placeInCorner(stage, playfield, {246, timingHeight}, timingInset, false, true),
        stamp,
        placeInCorner(stage, playfield, {kColumnWidth, bothRates ? 282.0 : 214.0}, kCornerInset, true, false),
        placeInCorner(stage, playfield, {kCompactCountsWidth, kCompactCountsHeight}, kCornerInset, true, true,
            {kCompactCountsHeaderWidth, kCompactCountsHeight}, kCompactCountsRowsTop),
    };
}

QString elide(const QFont& font, const QString& text, qreal width = kColumnWidth)
{
    return QFontMetricsF(font).elidedText(text, Qt::ElideRight, width);
}

struct ChartTextBlock {
    QFont font;
    QStringList lines;
    bool complete = false;
};

ChartTextBlock wrapChartText(const QString& text, const QFont& font, int maxLines)
{
    ChartTextBlock block{font, {}, false};
    QTextLayout shaping(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    shaping.setTextOption(option);
    shaping.beginLayout();
    while (block.lines.size() < maxLines) {
        auto line = shaping.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(kColumnWidth);
        const auto start = line.textStart();
        const auto length = line.textLength();
        block.complete = start + length >= text.size();
        const bool last = block.lines.size() + 1 == maxLines;
        block.lines.append(last && !block.complete
            ? elide(font, text.mid(start).trimmed())
            : text.mid(start, length).trimmed());
        if (block.complete) break;
    }
    shaping.endLayout();
    return block;
}

ChartTextBlock fitChartText(const QString& text, QFont candidate, int minimumSize, int maximumSize,
    int maxLines, qreal heightAboveBaseline = 0)
{
    // The final title baseline is fixed above the difficulty. Check the first
    // line's ink, including the line advances back from that baseline.
    const auto fits = [heightAboveBaseline](const ChartTextBlock& block) {
        if (!block.complete) return false;
        if (heightAboveBaseline <= 0 || block.lines.isEmpty()) return true;
        const QFontMetricsF metrics(block.font);
        return (block.lines.size() - 1) * metrics.height()
            - metrics.tightBoundingRect(block.lines.first()).top() <= heightAboveBaseline;
    };
    candidate.setPixelSize(maximumSize);
    auto best = wrapChartText(text, candidate, maxLines);
    if (fits(best)) return best;
    candidate.setPixelSize(minimumSize);
    best = wrapChartText(text, candidate, maxLines);
    int low = minimumSize + 1;
    int high = maximumSize - 1;
    while (low <= high) {
        const int size = (low + high) / 2;
        candidate.setPixelSize(size);
        auto block = wrapChartText(text, candidate, maxLines);
        if (fits(block)) {
            best = std::move(block);
            low = size + 1;
        } else {
            high = size - 1;
        }
    }
    return best;
}

void drawChart(QPainter& painter, const PreviewFrameState& state, const Palette& palette,
    const Placement& placement)
{
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    const auto title = fontFor(state, PreviewHudFontArea::ChartInfo, 62, QFont::Bold);
    const auto detail = fontFor(state, PreviewHudFontArea::ChartInfo, 25, QFont::Normal);
    const auto difficulty = fontFor(state, PreviewHudFontArea::ChartInfo, 23, QFont::Bold);
    qreal baseline = 82;
    if (!state.chartTitle.isEmpty()) {
        const QString name = state.chartTitle.trimmed();
        const QFont single = fittedFont(title, name, kColumnWidth, placement.compact ? 30 : 36);
        const qreal titleHeight = placement.compact ? 56 : 0;
        auto block = QFontMetricsF(single).horizontalAdvance(name) <= kColumnWidth
            ? ChartTextBlock{single, {name}, true}
            : fitChartText(name, title, 20, 42, 2, titleHeight);
        if (!block.complete) block = fitChartText(name, title, 17, 23, 3, titleHeight);
        const QFontMetricsF metrics(block.font);
        const qreal lineHeight = metrics.height();
        qreal titleY = baseline - (block.lines.size() - 1) * lineHeight;
        for (const QString& line : block.lines) {
            const qreal leftBearing = metrics.tightBoundingRect(line).left();
            drawText(painter, {-leftBearing, titleY}, line, block.font, kInk, Shadow::Hero);
            titleY += lineHeight;
        }
        baseline += 38;
    }
    if (!state.chartDifficultyLabel.isEmpty()) {
        drawText(painter, {0, baseline}, elide(difficulty, state.chartDifficultyLabel),
            difficulty, labelInk(palette.jewel));
        baseline += 38;
    }
    const QString artist = state.chartArtist.simplified();
    if (!artist.isEmpty()) {
        const auto block = fitChartText(artist, detail, 18, detail.pixelSize(), 2);
        const qreal lineHeight = qMax(32.0, QFontMetricsF(block.font).height());
        for (const QString& line : block.lines) {
            drawText(painter, {0, baseline}, line, block.font, kSecondaryInk);
            baseline += lineHeight;
        }
    }
    // Artist text has a two-line budget. The designer keeps its own line below it.
    if (!state.chartDesigner.isEmpty()) {
        const QFont designer = fittedFont(detail, state.chartDesigner, kColumnWidth, 18);
        drawText(painter, {0, baseline}, elide(designer, state.chartDesigner), designer, kSecondaryInk);
    }
}

QString bpmText(const TimelineTimingPoint& timing)
{
    // A decimal in the chart can have more significant digits than a double.
    QString text = timing.bpmLiteral;
    if (text.isEmpty() || text.contains(u'e', Qt::CaseInsensitive))
        text = QString::number(timing.bpm, 'f', QLocale::FloatingPointShortest);
    qsizetype start = text.startsWith(u'+') ? 1 : 0;
    while (start + 1 < text.size() && text.at(start) == u'0' && text.at(start + 1).isDigit()) ++start;
    if (start) text.remove(0, start);
    if (text.startsWith(u'.')) text.prepend(u'0');

    const auto dot = text.indexOf(u'.');
    if (dot < 0) return text + QStringLiteral(".00");
    const auto minimumLength = dot + 3;
    while (text.size() > minimumLength && text.endsWith(u'0')) text.chop(1);
    return text.leftJustified(minimumLength, u'0');
}

void drawBpmValue(QPainter& painter, qreal baseline, const TimelineTimingPoint& timing,
    const QFont& value, qreal width)
{
    constexpr int minimumSize = 8;
    QString text = bpmText(timing);
    auto font = fittedFont(value, text, width, minimumSize);
    if (font.pixelSize() == minimumSize && QFontMetricsF(font).horizontalAdvance(text) > width) {
        // Fall back to the shortest round-trip value only when the literal cannot fit.
        text = QString::number(timing.bpm, 'g', QLocale::FloatingPointShortest);
        font = fittedFont(value, text, width, 1);
    }
    drawText(painter, {0, baseline}, text, font, kInk, Shadow::Heading);
}

void drawTiming(QPainter& painter, const PreviewFrameState& state, const Palette& palette,
    const Placement& placement, double second)
{
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    const auto label = fontFor(state, PreviewHudFontArea::ExtraInfo, 22, QFont::Bold);
    const auto value = fontFor(state, PreviewHudFontArea::ExtraInfo, placement.compact ? 34 : 44, QFont::Bold, true);
    const auto timing = miacode::chart::timingAt(state.timingPoints, second);
    const QColor ink = labelInk(palette.primary);
    const qreal columnTwo = placement.compact ? 136 : 210;
    const qreal firstY = placement.compact ? 23 : 29;
    const bool firstRow = state.render.showBpmHud || state.render.showMeterHud;
    const qreal secondY = placement.compact ? firstY + (firstRow ? kCompactTimingRowHeight : 0) : 172;
    const qreal leftWidth = placement.compact ? 124 : 194;
    const qreal rowWidth = placement.compact ? 246 : kColumnWidth;
    const qreal rightWidth = rowWidth - columnTwo;
    const auto cell = [&](qreal x, qreal y, const QString& title, const QString& text, qreal width, int size) {
        QFont number = value;
        size = qMin(size, value.pixelSize());
        number.setPixelSize(size);
        drawText(painter, {x, y}, title, label, ink);
        drawText(painter, {x, y + 15 + size}, text, fittedFont(number, text, width), kInk, Shadow::Heading);
    };
    if (state.render.showBpmHud) {
        drawText(painter, {0, firstY}, QStringLiteral("BPM"), label, ink);
        drawBpmValue(painter, firstY + 15 + value.pixelSize(), timing, value,
            state.render.showMeterHud ? leftWidth : rowWidth);
    }
    if (state.render.showMeterHud)
        cell(columnTwo, firstY, QStringLiteral("METER"),
            QStringLiteral("%1/%2").arg(timing.meterNumerator).arg(timing.meterDenominator), rightWidth, 44);
    if (state.render.showCpsHud)
        cell(0, secondY, QStringLiteral("CPS"),
            QString::number(state.progressStatsCache ? state.progressStatsCache->cpsAt(second) : 0), leftWidth, 36);
    if (state.render.showModsHud)
        cell(columnTwo, secondY, QStringLiteral("MODS"), state.muriRenderOptions.renderMode == RenderMode::MaimuriDxStyle
            ? QStringLiteral("MaiMuriDX") : QStringLiteral("NONE"), rightWidth, 28);
}

void drawTimestamp(QPainter& painter, const PreviewFrameState& state, const Palette& palette,
    const Placement& placement, double second)
{
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    const auto label = fontFor(state, PreviewHudFontArea::Timestamp, 18, QFont::Bold);
    const auto value = fontFor(state, PreviewHudFontArea::Timestamp, 40, QFont::Bold, true);
    const QString time = miacode::preview::scene::formatPreviewHudTimeLabel(second);
    drawText(painter, {0, 26}, QStringLiteral("TIME"), label, labelInk(palette.secondary));
    drawText(painter, {0, 72}, time, fittedFont(value, time, placement.compact ? 246 : kColumnWidth), kInk, Shadow::Heading);
}

void drawSquareTiming(QPainter& painter, const PreviewFrameState& state, const Palette& palette,
    const QRectF& stage, const QRectF& playfield, double second)
{
    const bool bpm = state.render.showBpmHud;
    const bool time = state.render.showTimestamp;
    if (!bpm && !time) return;
    constexpr qreal width = 223;
    constexpr qreal rowHeight = 74;
    const auto placement = placeInCorner(stage, playfield, {width, bpm && time ? 2 * rowHeight : rowHeight},
        kCornerInset, false, true);
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    if (bpm) {
        const auto timing = miacode::chart::timingAt(state.timingPoints, second);
        const auto label = fontFor(state, PreviewHudFontArea::ExtraInfo, 22, QFont::Bold);
        const auto value = fontFor(state, PreviewHudFontArea::ExtraInfo, 37, QFont::Bold, true);
        drawText(painter, {0, 23}, QStringLiteral("BPM"), label, labelInk(palette.primary));
        drawBpmValue(painter, 65, timing, value, width);
    }
    if (time) {
        const qreal top = bpm ? rowHeight : 0;
        const auto label = fontFor(state, PreviewHudFontArea::Timestamp, 22, QFont::Bold);
        const auto value = fontFor(state, PreviewHudFontArea::Timestamp, 37, QFont::Bold, true);
        const auto text = miacode::preview::scene::formatPreviewHudTimeLabel(second);
        drawText(painter, {0, top + 23}, QStringLiteral("TIME"), label, labelInk(palette.primary));
        drawText(painter, {0, top + 65}, text, fittedFont(value, text, width), kInk, Shadow::Heading);
    }
}

void drawCredit(QPainter& painter, const PreviewFrameState& state, const QRectF& stage,
    const QRectF& playfield, bool right, qreal horizontalInset)
{
    const QString credit = QStringLiteral("Designed by albertoBradish");
    const auto font = fontFor(state, PreviewHudFontArea::Timestamp, 22, QFont::Normal);
    const auto bounds = QFontMetricsF(font).tightBoundingRect(credit);
    const auto placement = placeInCorner(stage, playfield, {bounds.width(), kCreditHeight},
        {horizontalInset, kCornerInset.y()}, right, true);
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    drawText(painter, {-bounds.left(), 22}, credit, font, QColor(230, 231, 239, 215));
}

void drawMotif(QPainter& painter, const QPointF& origin, Version version, const Palette& colors)
{
    QPainterStateGuard guard(&painter);
    painter.translate(origin);
    painter.setPen(Qt::NoPen);
    const auto polygon = [&](std::initializer_list<QPointF> points, const QColor& fill) {
        painter.setBrush(fill);
        painter.drawPolygon(QPolygonF(points));
    };
    const auto diamond = [&](qreal x, qreal y, qreal w, qreal h, const QColor& fill) {
        polygon({{x, y - h / 2}, {x + w / 2, y}, {x, y + h / 2}, {x - w / 2, y}}, fill);
    };
    const auto disk = [&](qreal x, qreal y, qreal d, const QColor& fill) {
        painter.setBrush(fill);
        painter.drawEllipse(QRectF(x, y, d, d));
    };
    const std::array accents{colors.primary, colors.secondary, colors.jewel};
    switch (version.family) {
    case Family::Dx:
        for (int i = 0; i < 3; ++i) {
            const qreal x = 11 * i;
            polygon({{x, 5}, {x + 8, 5}, {x + 14, -7}, {x + 6, -7}}, accents[i]);
        }
        break;
    case Family::Splash:
        disk(0, -7, 13, colors.primary);
        disk(13, -12, 20, colors.secondary);
        disk(19, -6, 8, colors.paper);
        disk(31, 5, 7, colors.jewel);
        break;
    case Family::Universe:
        polygon({{0, -2}, {38, -9}, {37, -3}, {0, 3}}, colors.primary);
        diamond(31, -9, 11, 16, colors.jewel);
        break;
    case Family::Festival:
    case Family::Buddies:
        for (int i = 0; i < 3; ++i) {
            const qreal x = 13 * i;
            const QColor& fill = accents[i == 0 ? 0 : 3 - i];
            if (version.family == Family::Festival)
                polygon({{x, -9}, {x + 12, -9}, {x + 7, 7}}, fill);
            else
                polygon({{x, -9}, {x + 9, -9}, {x + 16, 0}, {x + 9, 9}, {x, 9}, {x + 7, 0}}, fill);
        }
        break;
    case Family::Prism:
        diamond(8, 2, 15, 17, colors.primary);
        diamond(21, -4, 20, 26, colors.secondary);
        diamond(32, 4, 13, 17, colors.jewel);
        break;
    case Family::Circle:
        for (int i = 0; i < 3; ++i) {
            disk(12 * i, -7, 14, accents[i]);
            disk(4 + 12 * i, -3, 6, colors.paper);
        }
        break;
    case Family::Magical:
        diamond(18, 0, 22, 24, colors.secondary);
        diamond(18, 0, 12, 15, colors.primary);
        diamond(2, 0, 7, 10, colors.jewel);
        diamond(34, 0, 7, 10, colors.jewel);
        break;
    default:
        break;
    }
}

void drawVersionBadge(QPainter& painter, const PreviewFrameState& state, Version version,
    const Palette& palette, qreal width, bool alignRight)
{
    if (!state.videoHudLogo.isNull()) {
        const QSizeF size = QSizeF(state.videoHudLogo.size()).scaled(QSizeF(216, 74), Qt::KeepAspectRatio);
        const qreal x = alignRight ? width - size.width() : 0.0;
        painter.drawImage(QRectF(x, 79 - size.height(), size.width(), size.height()), state.videoHudLogo);
    } else if (version.officialSortKey()) {
        const auto font = fontFor(state, PreviewHudFontArea::ObjectStats, 27, QFont::Bold);
        const auto name = elide(font, version.name(), width);
        const qreal x = alignRight ? width - QFontMetricsF(font).tightBoundingRect(name).right() : 0.0;
        drawText(painter, {x, 77}, name, font, labelInk(palette.primary));
    }
}

void drawCompletion(QPainter& painter, const PreviewFrameState& state, Version version,
    const Palette& palette, const Placement& placement)
{
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    const auto area = PreviewHudFontArea::ObjectStats;
    const QColor ink = labelInk(palette.jewel);
    if (state.render.showObjectStatsHud)
        drawVersionBadge(painter, state, version, palette, kColumnWidth, placement.compact);
    if (state.render.duoAchievement == DuoAchievementMode::Combined && !state.hudStatsSnapshot.combinedAchievement) return;
    const auto display = state.render.showObjectStatsHud
        ? resolvedCompletionDisplay(state.render.completionDisplay, version.deluxe()) : CompletionDisplay::Modern;
    const bool both = state.render.duoAchievement != DuoAchievementMode::Combined && display == CompletionDisplay::Both;
    const auto title = fontFor(state, area, both ? 23 : 25, QFont::Bold);
    const auto integerFont = fontFor(state, area, both ? 51 : 67, QFont::Black);
    const auto decimalFont = fontFor(state, area, both ? 35 : 46, QFont::Black);
    const auto unitFont = fontFor(state, area, both ? 23 : 30, QFont::Black);
    const auto rate = [&](const QString& label, double value, int precision, qreal headerY) {
        const qreal baseline = headerY + (both ? 53 : 76);
        const QString number = QString::number(value, 'f', precision);
        const auto dot = number.indexOf(QLatin1Char('.'));
        const QString integer = dot < 0 ? number : number.left(dot);
        const QString fraction = dot < 0 ? QString() : number.mid(dot);
        const qreal titleX = placement.compact ? kColumnWidth - QFontMetricsF(title).tightBoundingRect(label).right() : 0.0;
        drawText(painter, {titleX, headerY}, label, title, ink, Shadow::Heading);
        const qreal motifX = placement.compact ? titleX - 54
            : qMax(184.0, QFontMetricsF(title).horizontalAdvance(label) + 18);
        drawMotif(painter, {motifX, headerY - 8}, version, palette);
        const qreal x = QFontMetricsF(integerFont).horizontalAdvance(integer) + 1.5;
        const qreal unitX = x + QFontMetricsF(decimalFont).horizontalAdvance(fraction) + 12;
        const QString unit = QStringLiteral("%");
        const qreal startX = placement.compact
            ? kColumnWidth - unitX - QFontMetricsF(unitFont).tightBoundingRect(unit).right() : 0.0;
        drawText(painter, {startX, baseline}, integer, integerFont, kInk, Shadow::Hero);
        drawText(painter, {startX + x, baseline}, fraction, decimalFont, kInk, Shadow::Hero);
        drawText(painter, {startX + unitX, baseline}, unit, unitFont, ink);
    };

    const auto& stats = state.hudStatsSnapshot;
    if (stats.combinedAchievement) {
        rate(QStringLiteral("A+B"), *stats.combinedAchievement, 4, state.render.showObjectStatsHud ? 123 : 32);
        return;
    }
    const qreal firstHeaderY = !state.render.showObjectStatsHud ? 32 : (both ? 117 : 123);
    if (display != CompletionDisplay::Standard)
        rate(QStringLiteral("DELUXE RATE"), stats.deluxeRate, 4, firstHeaderY);
    if (display != CompletionDisplay::Modern)
        rate(QStringLiteral("FiNALE RATE"), stats.finaleRate, 2, firstHeaderY + (both ? 94 : 0));
}

void drawCounts(QPainter& painter, const PreviewFrameState& state, const Palette& palette,
    const Placement& placement)
{
    QPainterStateGuard guard(&painter);
    placement.apply(painter);
    const auto area = PreviewHudFontArea::ObjectStats;
    const bool compact = placement.compact;
    const qreal width = compact ? kCompactCountsWidth : kColumnWidth;
    const qreal playedRight = compact ? 156 : 229;
    const qreal slashCenter = compact ? 169 : 248;
    const qreal playedWidth = compact ? 72 : 101;
    const qreal totalWidth = compact ? 63 : 86;
    const auto heading = fontFor(state, area, compact ? 30 : 36, QFont::Black);
    const auto caption = fontFor(state, area, compact ? 16 : 17, QFont::DemiBold);
    const auto label = fontFor(state, area, compact ? 20 : 22, QFont::DemiBold);
    const auto number = fontFor(state, area, compact ? 24 : 27, QFont::Bold, true);
    const auto divider = fontFor(state, area, compact ? 19 : 21, QFont::Normal);
    const QColor accent = mix(palette.primary, kInk, 0.31);
    const QString headingText = QStringLiteral("NOTE COUNT");
    if (compact) {
        drawCell(painter, width, 33, headingText, heading, accent, kCompactCountsHeaderWidth, Shadow::Heading);
    } else {
        drawText(painter, {0, 45}, headingText, fittedFont(heading, headingText, width), accent, Shadow::Heading);
    }
    const qreal accentX = compact ? width - 52 : 0;
    QLinearGradient accentRule(accentX, 0, accentX + 52, 0);
    QColor fadedAccent = accent;
    fadedAccent.setAlphaF(0.3);
    accentRule.setColorAt(0.0, accent);
    accentRule.setColorAt(1.0, fadedAccent);
    painter.fillRect(QRectF(accentX, compact ? 43 : 58, 52, 3), QBrush(accentRule));
    const qreal captionY = compact ? 63 : 87;
    drawCell(painter, playedRight, captionY, QStringLiteral("PLAYED"), caption, kSecondaryInk,
        compact ? playedWidth : 98, Shadow::Label);
    drawCell(painter, width, captionY, QStringLiteral("TOTAL"), caption, kSecondaryInk,
        compact ? totalWidth : 84, Shadow::Label);

    const auto& stats = state.hudStatsSnapshot;
    struct CountRow { const char* label; int played; int total; };
    const std::array rows = {
        CountRow{"TAP", stats.tapPlayed, stats.tapTotal},
        CountRow{"HOLD", stats.holdPlayed, stats.holdTotal},
        CountRow{"SLIDE", stats.slidePlayed, stats.slideTotal},
        CountRow{"TOUCH", stats.touchPlayed, stats.touchTotal},
        CountRow{"BREAK", stats.breakPlayed, stats.breakTotal},
    };
    static const QLocale countLocale(QLocale::English, QLocale::UnitedStates);
    const QString slash = QStringLiteral("/");
    const qreal slashX = slashCenter - QFontMetricsF(divider).horizontalAdvance(slash) / 2;
    for (size_t i = 0; i < rows.size(); ++i) {
        const qreal baseline = compact ? 91 + 26 * i : 133 + 48 * i;
        const QString name = QString::fromLatin1(rows[i].label);
        drawText(painter, {0, baseline - 1}, name, compact ? fittedFont(label, name, 76) : label,
            kSecondaryInk, Shadow::Count);
        drawCell(painter, playedRight, baseline, countLocale.toString(rows[i].played), number, kInk, playedWidth);
        drawText(painter, {slashX, baseline - 1}, slash, divider, kSecondaryInk);
        drawCell(painter, width, baseline, countLocale.toString(rows[i].total), number, kInk, totalWidth);
    }

    QColor totalInk = labelInk(palette.secondary);
    QColor faint = totalInk;
    faint.setAlphaF(0.06);
    QColor start = totalInk;
    start.setAlphaF(0.56);
    QLinearGradient totalRule(0, 0, width, 0);
    totalRule.setColorAt(0, start);
    totalRule.setColorAt(1, faint);
    painter.fillRect(QRectF(0, compact ? 212 : 356, width, 2), QBrush(totalRule));
    const auto allTitle = fontFor(state, area, compact ? 23 : 26, QFont::Bold);
    const auto allNumber = fontFor(state, area, compact ? 26 : 30, QFont::Bold, true);
    const qreal totalY = compact ? 239 : 392;
    drawText(painter, {0, totalY - 1}, QStringLiteral("ALL"), allTitle, totalInk, Shadow::Heading);
    drawCell(painter, playedRight, totalY, countLocale.toString(stats.combo), allNumber, kInk, playedWidth, Shadow::Heading);
    drawText(painter, {slashX, totalY - 1}, slash, divider, totalInk);
    drawCell(painter, width, totalY, countLocale.toString(stats.totalNotes), allNumber, kInk, totalWidth, Shadow::Heading);
}

}  // namespace

namespace miacode::preview::hud {

std::pair<QColor, QColor> videoHudThemeColors(Version version)
{
    const auto colors = paletteFor(version);
    return {colors.primary, colors.secondary};
}

namespace {
QImage makeMagicalBadge()
{
    constexpr int scale = 4;
    QImage image(216 * scale, 58 * scale, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);
    const Version version{Family::Magical};
    const Palette colors = paletteFor(version);
    QLinearGradient edge(0, 0, 216, 0);
    edge.setColorAt(0, colors.secondary);
    edge.setColorAt(0.45, colors.primary);
    edge.setColorAt(1, colors.jewel);
    painter.setBrush(QColor(19, 43, 64, 235));
    painter.setPen(QPen(QBrush(edge), 2));
    painter.drawPolygon(QPolygonF{{2, 29}, {26, 3}, {202, 3}, {214, 15}, {214, 43}, {202, 55}, {26, 55}});
    drawMotif(painter, {10, 29}, version, colors);

    // A geometric wordmark keeps the same strokes in the editor and headless worker.
    painter.setPen(QPen(colors.paper, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const auto stroke = [&](std::initializer_list<QPointF> points) {
        painter.drawPolyline(QPolygonF(points));
    };
    const auto letterA = [&](qreal x) {
        stroke({{x, 41}, {x + 9, 17}, {x + 18, 41}});
        stroke({{x + 4, 33}, {x + 14, 33}});
    };
    stroke({{54, 41}, {54, 17}, {64, 32}, {74, 17}, {74, 41}});
    letterA(81);
    stroke({{122, 20}, {119, 17}, {111, 17}, {106, 22}, {106, 36}, {111, 41},
            {122, 41}, {122, 30}, {116, 30}});
    stroke({{131, 26}, {131, 41}});
    stroke({{156, 20}, {153, 17}, {145, 17}, {140, 22}, {140, 36}, {145, 41}, {153, 41}, {156, 38}});
    letterA(162);
    stroke({{187, 17}, {187, 41}, {201, 41}});
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.secondary);
    painter.drawPolygon(QPolygonF{{131, 13}, {135, 18}, {131, 23}, {127, 18}});
    painter.end();
    return image;
}

QImage loadLocalLogo(Version version)
{
    const QString dataRoot = miacode::runtime_paths::dataDirectory();
    if (dataRoot.isEmpty() || !version.officialSortKey()) return {};
    const QDir directory(QDir(dataRoot).filePath(QStringLiteral("video-hud-logos")));
    const QString path = directory.filePath(version.name() + QStringLiteral(".png"));
    if (!QFileInfo::exists(path)) return {};
    QImageReader reader(path, "png");
    const QSize size = reader.size();
    if (!size.isValid() || size.width() > 4096 || size.height() > 4096) return {};
    const QImage image = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};

    int left = image.width();
    int right = -1;
    int top = image.height();
    int bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (!qAlpha(row[x])) continue;
            left = qMin(left, x);
            right = qMax(right, x);
            top = qMin(top, y);
            bottom = y;
        }
    }
    return right >= left ? image.copy(QRect(QPoint(left, top), QPoint(right, bottom))) : QImage();
}

} // namespace

QImage loadVideoHudLogo(Version version)
{
    const QImage local = loadLocalLogo(version);
    if (!local.isNull() || version != Version{Family::Magical}) return local;
    static const QImage badge = makeMagicalBadge();
    return badge;
}

void paintVideoHud(QPainter& painter, const scene::PreviewFrameState& state, const QRectF& stage)
{
    QPainterStateGuard guard(&painter);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    const Version version = *state.render.videoHudVersion;
    const auto palette = paletteFor(version);
    const auto playfield = scene::playfieldRectForStage(stage, state.render.layoutSquareScale);
    const double second = scene::previewFrameStateHudPlayheadSeconds(state);
    const bool showDuoRate = state.render.duoAchievement == DuoAchievementMode::Separate
        || state.hudStatsSnapshot.combinedAchievement.has_value();
    if (stage.width() == stage.height()) {
        drawSquareTiming(painter, state, palette, stage, playfield, second);
        const bool showBadge = state.render.showObjectStatsHud
            && (!state.videoHudLogo.isNull() || version.officialSortKey());
        if (showDuoRate) {
            drawCompletion(painter, state, version, palette, layoutFor(stage, playfield, state, version.deluxe()).score);
        } else if (showBadge) {
            constexpr qreal badgeWidth = 216;
            const auto badge = placeInCorner(stage, playfield, {badgeWidth, 82}, kCornerInset, true, false);
            QPainterStateGuard badgeGuard(&painter);
            badge.apply(painter);
            drawVersionBadge(painter, state, version, palette, badgeWidth, true);
        }
        if (showBadge || state.render.showBpmHud || state.render.showTimestamp)
            drawCredit(painter, state, stage, playfield, true, kCornerInset.x());
        return;
    }
    const auto layout = layoutFor(stage, playfield, state, version.deluxe());
    if (state.render.showChartInfoHud && !state.render.showDebugInfo) drawChart(painter, state, palette, layout.chart);
    const bool timing = state.render.showBpmHud || state.render.showMeterHud
        || state.render.showCpsHud || state.render.showModsHud;
    if (timing)
        drawTiming(painter, state, palette, layout.timing, second);
    if (state.render.showTimestamp) drawTimestamp(painter, state, palette, layout.stamp, second);
    if (state.render.showObjectStatsHud || showDuoRate)
        drawCompletion(painter, state, version, palette, layout.score);
    if (state.render.showObjectStatsHud) {
        drawCounts(painter, state, palette, layout.counts);
    }
    if (state.render.showChartInfoHud || timing || state.render.showTimestamp || state.render.showObjectStatsHud)
        drawCredit(painter, state, stage, playfield, false, layout.stamp.origin.x() - stage.left());
}

}  // namespace miacode::preview::hud
