#include "app/services/HudFontPreferences.h"
#include "core/chart/parser/SimaiParser.h"
#include "common/PreferenceProvider.h"
#include "core/video/AssetPaths.h"
#include "export/video_export/VideoExportSnapshot.h"
#include "export/session/PreviewQuickExportSession.h"
#include "export/session/PreviewQuickD3D11ExportSession.h"
#include "preview/runtime/PreviewRuntime.h"
#include "preview/quick_scene/PreviewQuickHudLayer.h"
#include "core/scene/PreviewSlideMotionLayerState.h"
#include "core/scene/PreviewTrackLayerState.h"
#include "core/scene/PreviewActiveMarkerView.h"

#include <QGuiApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QTextStream>
#include <QtMath>

using namespace miacode::preview::scene;

namespace {
bool require(bool condition, const char* message, QTextStream& err)
{
    if (!condition) err << "FAIL: " << message << Qt::endl;
    return condition;
}

class AmbientPreferences final : public miacode::preferences::PreferenceProvider {
public:
    QJsonObject values;
    QString resolvedLanguageToken() const override { return {}; }
};

QImage paint(const PreviewFrameState& state)
{
    QImage image(800, 800, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    miacode::preview::hud::paintPreviewHudOverlay(painter, state, image.size());
    return image;
}

bool verifyVigHud(QTextStream& err)
{
    bool ok = true;
    auto parsed = SimaiParser::parseForTimeline(QStringLiteral(
        "(120){4}\n||Vig\n1,2,\n||Vig\n3,4,\nE"));
    PreviewRuntime live;
    PreviewQuickHudLayer hud;
    hud.setRuntime(&live);
    live.setVisualAidChartTiming(parsed, 4, 0.25);
    live.setPlayheadSeconds(0.50);
    ok &= require(qFuzzyCompare(hud.vigOpacity(), 0.5), "live texture opacity updates between HUD repaints", err);
    live.setPlayheadSeconds(0.75);
    ok &= require(qFuzzyIsNull(hud.vigOpacity()), "live panel reaches focus", err);
    const auto focused = live.frameStateSnapshot();
    live.setShowHandOrderWatermark(true);
    ok &= require(hud.vigOpacity() == 1 && live.frameStateSnapshot()->vigOpacity() == 0,
        "shared watermark texture remains visible while chart information is suppressed", err);
    live.setShowHandOrderWatermark(false);
    ok &= require(hud.vigOpacity() == 0, "disabling attribution returns focus to the texture", err);
    parsed.vigCues.clear();
    live.setVisualAidChartTiming(parsed, 4, 0.25);
    ok &= require(hud.vigOpacity() == 1 && focused->vigOpacity() == 0,
        "cue-only changes clear focus without mutating an earlier frame", err);

    PreviewFrameState state = *focused;
    state.render.showDebugInfo = false;
    state.render.showTimestamp = true;
    state.render.showObjectStatsHud = true;
    QImage blank(800, 800, QImage::Format_ARGB32_Premultiplied);
    blank.fill(Qt::transparent);
    PreviewQuickHudLayer exported;
    exported.setFrameState(&state);
    ok &= require(exported.opacity() == 0, "export uses the same scene-time alpha", err);
    for (const bool ex : {false, true}) {
        if (ex) state.render.videoHudVersion = miacode::chart_version::Version{miacode::chart_version::Family::Prism, true};
        state.playheadSeconds = 0.75;
        ok &= require(paint(state) == blank, "focus hides normal and EX panels", err);
        state.playheadSeconds = 1.50;
        exported.refreshExportFrame();
        ok &= require(qFuzzyCompare(exported.opacity(), 0.5) && paint(state) != blank,
            "recovery starts within the selected range", err);
        state.playheadSeconds = 1.75;
        auto reference = state;
        reference.vig = {};
        ok &= require(paint(state) == paint(reference), "restored pixels match an unmarked frame", err);
    }
    state.render.showTimestamp = state.render.showObjectStatsHud = false;
    ok &= require(paint(state) == blank, "OUT never enables a disabled panel", err);
    return ok;
}

bool verifyCompletionDisplay(QTextStream& err)
{
    bool ok = true;
    for (const auto mode : {CompletionDisplay::Standard, CompletionDisplay::Modern, CompletionDisplay::Both}) {
        PreviewFrameState state;
        state.render.showObjectStatsHud = true;
        state.render.showTimestamp = false;
        state.render.centerDisplayMode = miacode::preview_gameplay::CenterDisplayMode::Off;
        state.render.completionDisplay = mode;
        state.hudStatsSnapshot.finaleRate = 12.34;
        state.hudStatsSnapshot.deluxeRate = 56.789;
        const QImage original = paint(state);
        state.hudStatsSnapshot.finaleRate = 98.76;
        ok &= require((original != paint(state)) == (mode != CompletionDisplay::Modern),
                      "FiNALE changes rendered pixels only when its rate is visible", err);
        state.hudStatsSnapshot.finaleRate = 12.34;
        state.hudStatsSnapshot.deluxeRate = 87.654;
        ok &= require((original != paint(state)) == (mode != CompletionDisplay::Standard),
                      "DELUXE changes rendered pixels only when its rate is visible", err);
    }
    return ok;
}

bool verifyDuoAchievement(QTextStream& err)
{
    using miacode::chart_version::Family;
    using miacode::chart_version::Version;
    bool ok = true;
    for (const bool ex : {false, true}) {
        for (const QSize size : {QSize(427, 480), QSize(480, 480), QSize(360, 720), QSize(640, 360)}) {
            PreviewFrameState frame;
            frame.render.showTimestamp = false;
            frame.render.showObjectStatsHud = false;
            frame.render.completionDisplay = CompletionDisplay::Standard;
            if (ex) frame.render.videoHudVersion = Version{Family::Prism, true};
            const auto render = [&] {
                QImage image(size, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                miacode::preview::hud::paintPreviewHudOverlay(painter, frame, size);
                return image;
            };
            const QImage blank = render();
            frame.render.duoAchievement = DuoAchievementMode::Separate;
            const QImage zero = render();
            frame.hudStatsSnapshot.deluxeRate = 101.0;
            const QImage played = render();
            ok &= require(zero != blank && played != zero,
                "separate achievements render and advance even with object statistics off", err);
            frame.hudStatsSnapshot.tapPlayed = 123;
            frame.hudStatsSnapshot.totalNotes = 999;
            ok &= require(render() == played, "separate achievements never enable note counts", err);
            frame.render.duoAchievement = DuoAchievementMode::Combined;
            ok &= require(render() == blank, "B omits the shared achievement", err);
            frame.hudStatsSnapshot.combinedAchievement = 202.0;
            const QImage total = render();
            ok &= require(total != blank && total != played, "A draws the shared total on its own", err);
            frame.hudStatsSnapshot.deluxeRate = 99.0;
            ok &= require(render() == total, "the total replaces the individual rate", err);
            applyChartIntroPresentation(frame);
            ok &= require(render() == blank, "a preview intro clears an already computed combined rate", err);
            frame.render.duoAchievement = DuoAchievementMode::Separate;
            frame.render.showObjectStatsHud = true;
            const QImage withStats = render();
            frame.hudStatsSnapshot.finaleRate = 83.5;
            ok &= require(withStats != render(), "separate HUDs retain the selected rate with counts on", err);
            applyChartIntroPresentation(frame);
            ok &= require(render() == blank, "a preview intro hides both the rate and counts", err);
        }
    }
    return ok;
}

bool verifyVideoHudLayout(QTextStream& err)
{
    using miacode::chart_version::Family;
    using miacode::chart_version::Version;
    PreviewFrameState state;
    state.render.videoHudVersion = Version{Family::Prism, true};
    state.render.layoutSquareScale = 1.0;
    state.render.completionDisplay = CompletionDisplay::Both;
    state.render.showChartInfoHud = state.render.showObjectStatsHud = true;
    state.render.showBpmHud = state.render.showCpsHud = true;
    state.render.showMeterHud = state.render.showModsHud = true;
    state.chartTitle = QStringLiteral("《Ж》 A long chart title to trim safely");
    state.chartArtist = QStringLiteral("LYRi “Cyanblue” WHiTE × NIKANON and additional artists");
    state.chartDifficultyLabel = QStringLiteral("MAS 14+");
    state.chartDesigner = QStringLiteral("制作团队");
    state.hudStatsSnapshot.deluxeRate = 13.3728;
    state.hudStatsSnapshot.finaleRate = 12.34;
    state.hudStatsSnapshot.combo = 228;
    state.hudStatsSnapshot.totalNotes = 1192;
    state.timingPoints = SimaiParser::parseForTimeline(
        QStringLiteral("(174.123456){4}1,(174.123457){4}2,E")).timingPoints;

    const auto render = [](const PreviewFrameState& state, QSize size,
                           PreviewRenderLayerFlags flags = kPreviewAllRenderLayers) {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        miacode::preview::hud::paintPreviewHudOverlay(painter, state, size, flags);
        return image;
    };
    bool ok = true;
    for (const QSize size : {QSize(2488, 1166), QSize(1920, 1080), QSize(1440, 1080), QSize(960, 720),
                            QSize(480, 360), QSize(1080, 1080), QSize(1080, 1920), QSize(480, 270)}) {
        const QImage frame = render(state, size);
        auto changed = state;
        changed.render.showTimestamp = false;
        const QImage firstBpm = render(changed, size);
        changed.playheadSeconds = 0.5;
        ok &= require(firstBpm != render(changed, size),
            "EX HUD shows a tempo change in the sixth decimal place", err);
        bool ringClear = true;
        int leftPixels = 0;
        int rightPixels = 0;
        int countTop = size.height();
        int countBottom = 0;
        int chartLeft = size.width();
        int creditLeft = size.width();
        const int radius = qMin(size.width(), size.height()) / 2;
        for (int y = 0; y < size.height(); ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
            const int dy = y - size.height() / 2;
            for (int x = 0; x < size.width(); ++x) {
                if (qAlpha(row[x]) == 0) continue;
                const int dx = x - size.width() / 2;
                if (dx < 0) {
                    ++leftPixels;
                    if (qAlpha(row[x]) >= 128) {
                        if (y < size.height() / 3) chartLeft = qMin(chartLeft, x);
                        if (y > size.height() * 0.95) creditLeft = qMin(creditLeft, x);
                    }
                } else {
                    ++rightPixels;
                    if (dy > 0) {
                        countTop = qMin(countTop, y);
                        countBottom = qMax(countBottom, y);
                    }
                }
                if (dx * dx + dy * dy < radius * radius) ringClear = false;
            }
        }
        ok &= require(ringClear && leftPixels > 0 && rightPixels > 0,
            "video HUD shows both sides without covering the playfield in all tested ratios", err);
        if (size.width() > size.height()) {
            ok &= require(chartLeft < size.width() && creditLeft < size.width() && qAbs(chartLeft - creditLeft) <= 3,
                "landscape design credit aligns with the chart information column", err);
        }
        if (size.width() * 3 == size.height() * 4) {
            ok &= require(countBottom - countTop >= size.height() * 0.18,
                "4:3 note counts use the available corner instead of shrinking to a thumbnail", err);
        }
        if (size.width() == size.height()) {
            auto squareOnly = state;
            squareOnly.render.showChartInfoHud = false;
            squareOnly.render.showCpsHud = squareOnly.render.showMeterHud = squareOnly.render.showModsHud = false;
            squareOnly.hudStatsSnapshot = {};
            ok &= require(frame == render(squareOnly, size),
                "square HUD omits chart info, auxiliary timing, completion rates and note counts", err);
            const int half = size.width() / 2;
            const auto blank = render(state, size, 0);
            ok &= require(frame.copy(0, 0, half, half) == blank.copy(0, 0, half, half)
                && frame.copy(half, size.height() - 60, half, 60) != blank.copy(half, size.height() - 60, half, 60),
                "square HUD leaves the upper left clear and credits the design at the lower right", err);
        }
    }

    const QSize wide(1920, 1080);
    auto precise = state;
    precise.timingPoints = SimaiParser::parseForTimeline(QStringLiteral("(174.12345678901234){4}1,E")).timingPoints;
    const auto exact = render(precise, wide);
    precise.timingPoints = SimaiParser::parseForTimeline(QStringLiteral("(174.12345678901235){4}1,E")).timingPoints;
    ok &= require(exact != render(precise, wide),
        "EX HUD retains the last chart digit even when both decimals map to the same double", err);
    const QRect badge(1519, 184, 218, 81);
    const QRect countHeader(1519, 464, 310, 68);
    const QImage fallback = render(state, wide);
    state.videoHudLogo = QImage(120, 45, QImage::Format_ARGB32_Premultiplied);
    state.videoHudLogo.fill(QColor(206, 45, 103));
    const QImage official = render(state, wide);
    ok &= require(official.copy(badge) != fallback.copy(badge)
        && official.pixelColor(1540, 225) == QColor(206, 45, 103),
        "a local color logo appears directly above the completion labels", err);
    const QImage narrow = render(state, QSize(1440, 1080));
    int badgeRight = -1;
    int scoreRight = -1;
    for (int y = 24; y < 260; ++y) {
        for (int x = 1200; x < narrow.width(); ++x) {
            const auto pixel = narrow.pixelColor(x, y);
            if (pixel == QColor(206, 45, 103)) badgeRight = qMax(badgeRight, x);
            else if (pixel.alpha() >= 220) scoreRight = qMax(scoreRight, x);
        }
    }
    ok &= require(badgeRight >= narrow.width() - 25 && qAbs(badgeRight - scoreRight) <= 4,
        "4:3 aligns the logo and completion block to the same right edge", err);
    auto compact = state;
    compact.render.layoutSquareScale = 0.95;
    compact.render.showTimestamp = true;
    compact.render.showCpsHud = compact.render.showModsHud = false;
    compact.chartTitle = QStringLiteral("Manifold Hypothesis");
    const auto sample = render(compact, narrow.size());
    const auto blank = render(compact, narrow.size(), 0);
    const auto hasInk = [&](const QImage& image, QRect area) {
        return image.copy(area) != blank.copy(area);
    };
    ok &= require(!hasInk(sample, {0, 0, 320, 48}) && hasInk(sample, {200, 55, 110, 42}),
        "4:3 keeps a medium title on one line inside the title slot", err);
    compact.chartTitle = QStringLiteral("Manifold Hypothesis Extended Mix");
    const auto wrapped = render(compact, narrow.size());
    ok &= require(!hasInk(wrapped, {0, 0, 320, 36}) && hasInk(wrapped, {0, 40, 320, 25}),
        "4:3 wrapped title respects the top margin", err);
    ok &= require(!hasInk(sample, {0, 760, 260, 70}) && hasInk(sample, {0, 870, 260, 52}),
        "4:3 does not reserve a missing timing row above the timestamp", err);
    state.render.videoHudVersion = Version{Family::Prism, false};
    ok &= require(official.copy(countHeader) != render(state, wide).copy(countHeader),
        "base and PLUS versions use different accent colors", err);
    state.render.showObjectStatsHud = false;
    const QImage withoutStats = render(state, wide);
    ok &= require(withoutStats.copy(QRect(1500, 180, 390, 700)) == render(state, wide, 0).copy(
        QRect(1500, 180, 390, 700)), "object-stats switch also hides the logo and note count", err);

    state.chartTitle = QStringLiteral("A Long Song Title With Several Words And A Final Letter W");
    const QRect titleArea(45, 160, 370, 100);
    const auto title = render(state, wide).copy(titleArea);
    state.chartTitle.back() = QChar('X');
    ok &= require(title != render(state, wide).copy(titleArea),
        "the end of a long song title is visible", err);
    state.chartArtist = QStringLiteral("Artist and collaborator names beyond the available space ").repeated(8);
    state.chartDesigner = QStringLiteral("First Designer");
    const QRect designerArea(45, 362, 370, 45);
    const auto designer = render(state, wide).copy(designerArea);
    state.chartDesigner = QStringLiteral("Second Designer");
    ok &= require(designer != render(state, wide).copy(designerArea),
        "long artist text leaves a separate visible line for the chart designer", err);
    return ok;
}

bool verifyHudViewportConsistency(QTextStream& err)
{
    PreviewFrameState state;
    state.render.showTimestamp = true;
    state.render.showChartInfoHud = true;
    state.render.showObjectStatsHud = true;
    state.render.showDebugInfo = true;
    state.render.showBpmHud = true;
    state.render.showCpsHud = true;
    state.render.showModsHud = true;
    state.render.centerDisplayMode = miacode::preview_gameplay::CenterDisplayMode::AchievementDxPlus;
    state.chartTitle = QStringLiteral("愛の残滓");
    state.chartArtist = QStringLiteral("藍月なくる");
    state.chartDifficultyLabel = QStringLiteral("MASTER 13+");
    state.chartDesigner = QStringLiteral("テスト譜師 Agjp");
    state.playheadSeconds = 103.262;
    state.hudStatsSnapshot.combo = 320;
    state.hudStatsSnapshot.totalNotes = 567;
    state.hudStatsSnapshot.tapPlayed = 133;
    state.hudStatsSnapshot.tapTotal = 289;
    state.hudStatsSnapshot.finaleRate = 59.83;
    state.hudStatsSnapshot.deluxeRate = 59.522;
    bool ok = true;
    const auto render = [&](const QSize& logicalSize, const QSize& referenceSize, int dpi) {
        QImage image(referenceSize, QImage::Format_ARGB32_Premultiplied);
        image.setDotsPerMeterX(qRound(dpi / 0.0254));
        image.setDotsPerMeterY(qRound(dpi / 0.0254));
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            // Compare layout at the same raster resolution, removing only the
            // viewport scale. A narrow pane must retain the export's layout.
            painter.scale(qreal(referenceSize.width()) / logicalSize.width(),
                qreal(referenceSize.height()) / logicalSize.height());
            const auto transform = painter.worldTransform();
            miacode::preview::hud::paintPreviewHudOverlay(painter, state, logicalSize);
            miacode::preview::hud::paintCenterDisplay(painter, state, logicalSize);
            ok &= require(painter.worldTransform() == transform, "HUD restores caller's transform", err);
        }
        image.setDotsPerMeterX(qRound(96 / 0.0254));
        image.setDotsPerMeterY(qRound(96 / 0.0254));
        return image;
    };
    for (const QString& font : {QString(), QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/MapleMonoNormalNL-CN-Regular.ttf")}) {
        state.hudFontSettings.paths.fill(font);
        for (const QSize& aspect : {QSize(16, 9), QSize(4, 3), QSize(1, 1), QSize(9, 16), QSize(3, 5)}) {
            const QSize referenceSize = aspect * (1080 / qMin(aspect.width(), aspect.height()));
            const QImage exported = render(referenceSize, referenceSize, 96);
            for (qreal scale : {1.0 / 3.0, 2.0 / 3.0, 2.0}) {
                const QSize viewport = referenceSize * scale;
                for (int dpi : {96, 120, 144}) {
                    const bool matches = render(viewport, referenceSize, dpi) == exported;
                    if (!matches) err << "viewport=" << viewport.width() << "x" << viewport.height()
                        << " dpi=" << dpi << " font=" << font << Qt::endl;
                    ok &= require(matches, "preview HUD layout matches export across viewport sizes and DPI", err);
                }
            }
        }
    }
    return ok;
}

bool verifyHudAspectComposition(QTextStream& err)
{
    bool ok = true;
    for (const QSize& size : {QSize(640, 360), QSize(480, 360), QSize(360, 360),
                              QSize(360, 640), QSize(300, 500), QSize(240, 240)}) {
        PreviewFrameState state;
        state.render.showTimestamp = false;
        state.render.showDebugInfo = false;
        state.render.showBpmHud = false;
        state.render.showCpsHud = false;
        state.render.showMeterHud = false;
        state.render.showModsHud = false;
        state.render.showChartInfoHud = false;
        state.render.showObjectStatsHud = false;
        state.chartTitle = QStringLiteral("Test chart");
        state.chartArtist = QStringLiteral("Artist");
        state.chartDifficultyLabel = QStringLiteral("MASTER 13+");
        state.chartDesigner = QStringLiteral("Designer");
        TimelineTimingPoint timing;
        timing.bpm = 195.5;
        timing.meterExplicit = true;
        timing.meterNumerator = 7;
        timing.meterDenominator = 8;
        state.timingPoints.append(timing);
        state.hudStatsSnapshot.totalNotes = 1234;
        const auto render = [&] {
            QImage image(size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            miacode::preview::hud::paintPreviewHudOverlay(painter, state, size);
            return image;
        };
        QImage previous = render();
        QVector<QRect> blocks;
        for (int section = 0; section < 5; ++section) {
            if (section == 0) state.render.showDebugInfo = true;
            if (section == 1) state.render.showTimestamp = true;
            if (section == 2) {
                state.render.showBpmHud = true;
                state.render.showCpsHud = true;
                state.render.showMeterHud = true;
                state.render.showModsHud = true;
            }
            if (section == 3) state.render.showChartInfoHud = true;
            if (section == 4) state.render.showObjectStatsHud = true;
            const QImage image = render();
            QRect bounds;
            for (int y = 0; y < size.height(); ++y) {
                for (int x = 0; x < size.width(); ++x) {
                    if (image.pixel(x, y) != previous.pixel(x, y))
                        bounds = bounds.united(QRect(x, y, 1, 1));
                }
            }
            if (bounds.isEmpty()) err << "empty HUD section=" << section << " size="
                << size.width() << "x" << size.height() << Qt::endl;
            ok &= require(!bounds.isEmpty(), "each enabled HUD section renders at every aspect ratio", err);
            ok &= require(QRect(QPoint(1, 1), size - QSize(2, 2)).contains(bounds),
                "HUD retains viewport margins without clipping", err);
            for (const auto& occupied : blocks)
                ok &= require(!occupied.intersects(bounds), "HUD sections do not overlap", err);
            blocks.append(bounds);
            previous = image;
        }
    }
    return ok;
}

bool verifyHudSpacing(QTextStream& err)
{
    struct Canvas { QSize size; qreal scale; };
    const Canvas canvases[] = {{{1920, 1080}, 1}, {{1280, 720}, 1.5},
        {{1280, 720}, 1}, {{854, 480}, 1.25}, {{1440, 1080}, 1}};
    QStringList fonts = {QString(),
        QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/MapleMonoNormalNL-CN-Regular.ttf")};
#ifdef Q_OS_WIN
    const QString systemFonts = qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts/");
    for (const auto* name : {"simhei.ttf", "simsun.ttc", "bahnschrift.ttf", "Gabriola.ttf", "javatext.ttf"}) {
        const QString path = systemFonts + QString::fromLatin1(name);
        if (QFileInfo::exists(path)) fonts.append(path);
    }
#endif
    const QString outputDir = qEnvironmentVariable("MIACODE_HUD_SPEC_OUTPUT");
    if (!outputDir.isEmpty()) QDir().mkpath(outputDir);
    bool ok = true;
    for (int f = 0; f < fonts.size(); ++f) {
        for (int c = 0; c < 5; ++c) {
            for (int area = 0; area < 4; ++area) {
                PreviewFrameState frame;
                frame.render.showTimestamp = false;
                frame.render.showChartInfoHud = area == 0;
                frame.render.showObjectStatsHud = area == 1;
                frame.render.showDebugInfo = area >= 2;
                if (area == 3) {
                    frame.media.presentationMode = PreviewStageMediaPresentationMode::ExternalQuickMediaItem;
                    frame.media.externalMediaType = PreviewExternalStageMediaType::Video;
                }
                frame.chartTitle = QStringLiteral("测试谱面 Agjp");
                frame.chartArtist = QStringLiteral("测试曲师 Agjp");
                frame.chartDifficultyLabel = QStringLiteral("MASTER 12+");
                frame.chartDesigner = QStringLiteral("测试谱师 Agjp");
                frame.hudFontSettings.paths.fill(fonts[f]);
                QImage image(canvases[c].size * canvases[c].scale, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                {
                    QPainter painter(&image);
                    painter.scale(canvases[c].scale, canvases[c].scale);
                    miacode::preview::hud::paintPreviewHudOverlay(painter, frame, canvases[c].size);
                }
                QVector<QPair<int, int>> bands;
                for (int y = 0; y < image.height(); ++y) {
                    const auto* pixels = reinterpret_cast<const QRgb*>(image.constScanLine(y));
                    int left = 0;
                    int right = image.width();
                    int inkThreshold = 16;
                    if (frame.render.showDebugInfo) {
                        // The card fill, border and divider span whole scanlines.
                        // Sample the clear space between columns and apply the
                        // same 16/255 glyph coverage over that translucent base.
                        while (left < right && !qAlpha(pixels[left])) ++left;
                        while (left < right && !qAlpha(pixels[right - 1])) --right;
                        const int inset = qCeil(9.0 * image.height() / 1080.0);
                        if (right - left <= 2 * inset) continue;
                        const int quarter = (right - left) / 4;
                        int base = 255;
                        for (int x = left + quarter; x < right - quarter; ++x)
                            base = qMin(base, qAlpha(pixels[x]));
                        inkThreshold = base + qMax(1, qRound(16.0 * (255 - base) / 255.0));
                        left += inset;
                        right -= inset;
                    }
                    bool ink = false;
                    for (int x = left; x < right; ++x) {
                        if (qAlpha(pixels[x]) >= inkThreshold) { ink = true; break; }
                    }
                    if (!ink) continue;
                    if (bands.isEmpty() || y > bands.last().second + 1) bands.append({y, y});
                    else bands.last().second = y;
                }
                const int expected = area == 0 ? 4 : area == 1 ? 10 : area == 2 ? 7 : 12;
                // At 4:3 the designer may wrap onto its permitted second row;
                // statistics can pair the six note counts below the four rate rows.
                const bool rowCountOk = bands.size() == expected
                    || (area == 0 && c == 4 && bands.size() == 5)
                    || (area == 1 && bands.size() == 7);
                if (!rowCountOk) {
                    err << "font=" << fonts[f] << " canvas=" << c << " area=" << area
                        << " ink bands=" << bands.size() << " expected=" << expected << Qt::endl;
                }
                ok &= require(rowCountOk, "HUD rows remain separated in rendered pixels", err);
                int minimumGap = image.height();
                for (int i = 1; i < bands.size(); ++i) {
                    minimumGap = qMin(minimumGap, bands[i].first - bands[i - 1].second - 1);
                }
                ok &= require(minimumGap >= 2, "HUD preserves visible spacing including shadows", err);
                if (area == 1 && bands.size() == 10) {
                    const int groupGap = bands[2].first - bands[1].second - 1;
                    const int ordinaryGap = bands[6].first - bands[5].second - 1;
                    ok &= require(groupGap > ordinaryGap, "statistics retain distinct group spacing", err);
                }
                if (!outputDir.isEmpty()) {
                    image.save(outputDir + QStringLiteral("/font%1-canvas%2-area%3.png").arg(f).arg(c).arg(area));
                }
            }
        }
    }
    return ok;
}

}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    Q_INIT_RESOURCE(fonts);
    QTextStream err(stderr);
    bool ok = verifyHudSpacing(err);
    ok &= verifyCompletionDisplay(err);
    ok &= verifyVigHud(err);
    ok &= verifyDuoAchievement(err);
    ok &= verifyVideoHudLayout(err);
    ok &= require(previewHudDefaultFontForArea(PreviewHudFontArea::Timestamp, 14).family().contains(
        QStringLiteral("PuHuiTi"), Qt::CaseInsensitive), "default HUD resolves the bundled Alibaba font", err);
    PreviewHudFontSettings chosen;
    chosen.paths[static_cast<int>(PreviewHudFontArea::ExtraInfo)] = QStringLiteral(":/fonts/xiaolai_mono.ttf");
    ok &= require(previewHudTimestampFontForArea(chosen, PreviewHudFontArea::ExtraInfo, 14).family()
                      != previewHudTimestampFontForArea(chosen, PreviewHudFontArea::ObjectStats, 14).family(),
                  "upper-right HUD can independently select the former bundled font", err);
    ok &= verifyHudViewportConsistency(err);
    ok &= verifyHudAspectComposition(err);
    VideoExportSnapshot source;
    source.chartTextUtf8 = QStringLiteral("&title=HUD Spec\n&version=PRiSM PLUS\n&first=0\n&lv_5=12\n&inote_5=(120){4}1,\n");
    using namespace miacode::chart_version;
    const Version detected{Family::Prism, true};
    const auto styles = videoHudStyleNames();
    ok &= require(styles.size() == 15 && !resolveVideoHudStyle(source.infoStyle, detected)
        && resolveVideoHudStyle(QStringLiteral("auto"), detected) == detected,
        "default uses the original HUD and auto follows the chart", err);
    for (const auto& style : styles) {
        const auto resolved = resolveVideoHudStyle(style, detected);
        ok &= require(resolved && resolved->name() == style, "manual style overrides chart version", err);
    }
    source.infoStyle = QStringLiteral("Splash PLUS");
    source.completionDisplay = CompletionDisplay::Automatic;
    source.difficultyId = 5;
    source.originalChartPath = QStringLiteral("C:/charts/hud/maidata.txt");
    source.outputPath = QStringLiteral("C:/charts/hud/out.mp4");
    source.contentDurationSeconds = 1.0;
    source.showHandOrderAnnotations = false;
    for (int area = 0; area < static_cast<int>(source.hudFontSettings.paths.size()); ++area)
        source.hudFontSettings.paths[area] = QStringLiteral("C:/fonts/area-%1.ttf").arg(area);
    VideoExportSnapshot restored;
    QString error;
    const bool restoredOk = VideoExportSnapshot::fromJson(source.toJson(), &restored, &error);
    if (!restoredOk) err << "snapshot error: " << error << Qt::endl;
    ok &= require(restoredOk, "snapshot restores", err);
    ok &= require(!source.toJson().value(QStringLiteral("render")).toObject()
        .contains(QStringLiteral("fix_hud_text_layout")), "new snapshots omit obsolete HUD layout flag", err);
    ok &= require(restored.hudFontSettings == source.hudFontSettings, "all HUD area paths round-trip", err);
    ok &= require(!restored.showHandOrderAnnotations, "resolved hand-order mode round-trips", err);
    VideoExportTask task;
    const bool taskOk = buildVideoExportTaskFromSnapshot(restored, &task, &error);
    if (!taskOk) err << "worker task error: " << error << Qt::endl;
    ok &= require(taskOk, "worker task reconstructs", err);
    ok &= require(task.chartVersion == miacode::chart_version::Version{miacode::chart_version::Family::Prism, true}
        && task.completionDisplay == CompletionDisplay::Modern,
        "worker derives the exact PLUS version and automatic completion mode from captured chart text", err);
    ok &= require(task.infoStyle == source.infoStyle, "worker receives the manual HUD choice", err);
    ok &= require(task.hudFontSettings == source.hudFontSettings, "worker receives captured fonts", err);
    ok &= require(!task.showHandOrderAnnotations, "worker receives resolved hand-order mode", err);

    VideoExportSnapshot magical = source;
    magical.infoStyle = QStringLiteral("MAGiCAL");
    magical.outlineImagePath = miacode::assets::kGeneratedMagicalOutline;
    ok &= require(VideoExportSnapshot::fromJson(magical.toJson(), &restored, &error)
        && buildVideoExportTaskFromSnapshot(restored, &task, &error)
        && task.chartVersion == detected && task.outlineImagePath == magical.outlineImagePath
        && resolveVideoHudStyle(task.infoStyle, task.chartVersion) == Version{Family::Magical},
        "worker preserves the manual MAGiCAL badge and generated outline on a PRiSM PLUS chart", err);

    VideoExportSnapshot invalidHandOrder = source;
    invalidHandOrder.chartTextUtf8 = QStringLiteral(
        "&title=HUD Spec\n&first=0\n&lv_5=12\n&inote_5=(120){4}1~z,\n");
    invalidHandOrder.showHandOrderAnnotations = true;
    ok &= require(!buildVideoExportTaskFromSnapshot(invalidHandOrder, &task, &error)
                      && error.contains(QStringLiteral("hand-order annotation")),
                  "worker rejects invalid hand-order output", err);
    invalidHandOrder.showHandOrderAnnotations = false;
    ok &= require(buildVideoExportTaskFromSnapshot(invalidHandOrder, &task, &error),
                  "original output can ignore invalid hand-order annotation", err);

    VideoExportSnapshot wifiSnapshot = source;
    wifiSnapshot.showHandOrderAnnotations = true;
    wifiSnapshot.chartTextUtf8 = QStringLiteral("&title=Wifi Spec\n&first=0\n&lv_5=12\n&inote_5=(120){4}"
        "1w5[4:1]~[track=split:0:l|0.5:r&0:r|0.75:l],2w6[4:1]~[track=single:0:m],\n");
    ok &= require(VideoExportSnapshot::fromJson(wifiSnapshot.toJson(), &restored, &error)
        && buildVideoExportTaskFromSnapshot(restored, &task, &error)
        && task.noteMarkers.size() == 2
        && task.noteMarkers.at(0).handOrderWifiMode == HandOrderWifiMode::Split
        && task.noteMarkers.at(0).handOrderWifiSectorStops.size() == 2
        && task.noteMarkers.at(1).handOrderWifiMode == HandOrderWifiMode::Single
        && task.noteMarkers.at(1).handOrderTrackStops.constFirst().hand == HandOrderHand::Either,
        "snapshot worker rebuilds native Wifi sectors and explicit single-hand mode from source text", err);
    wifiSnapshot.chartTextUtf8.replace(QStringLiteral("single:0:m"), QStringLiteral("single:0:m|0.5:l"));
    ok &= require(!buildVideoExportTaskFromSnapshot(wifiSnapshot, &task, &error),
        "worker refuses a single-hand Wifi that changes hand", err);

    AmbientPreferences ambient;
    miacode::preferences::installPreferenceProvider(&ambient);
    ambient.values.insert(QStringLiteral("hud_font_path"), QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/MapleMonoNormalNL-CN-Regular.ttf"));
    QJsonObject legacyJson = source.toJson();
    legacyJson.remove(QStringLiteral("hud_fonts"));
    QJsonObject oldRender = legacyJson.value(QStringLiteral("render")).toObject();
    oldRender.remove(QStringLiteral("info_style"));
    oldRender.remove(QStringLiteral("show_hand_order_annotations"));
    oldRender.insert(QStringLiteral("fix_hud_text_layout"), true);
    legacyJson.insert(QStringLiteral("render"), oldRender);
    VideoExportSnapshot legacy;
    const bool legacyOk = VideoExportSnapshot::fromJson(legacyJson, &legacy, &error);
    if (!legacyOk) err << "old snapshot error: " << error << Qt::endl;
    ok &= require(legacy.infoStyle == QStringLiteral("auto"), "previous snapshots retain automatic video HUD", err);
    ok &= require(legacyOk, "old snapshot restores", err);
    ok &= require(legacy.hudFontSettings == PreviewHudFontSettings{}, "old snapshot uses bundled defaults regardless of ambient preferences", err);
    ok &= require(legacy.showHandOrderAnnotations, "old snapshot keeps hand-order display default", err);

    const QString fontA = QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/XiaolaiMono-Regular.subset.ttf");
    const QString fontB = QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/MapleMonoNormalNL-CN-Regular.ttf");
    PreviewFrameState frame;
    frame.render.showTimestamp = true;
    frame.playheadSeconds = 12.345;
    frame.hudFontSettings.paths[static_cast<int>(PreviewHudFontArea::Timestamp)] = fontA;
    PreviewQuickExportSession gl;
    PreviewQuickD3D11ExportSession d3d;
    gl.setFrameState(frame);
    d3d.setFrameState(frame);
    const QImage before = paint(gl.frameState());
    const QFont fontBefore = previewHudTimestampFontForArea(frame.hudFontSettings, PreviewHudFontArea::Timestamp, 20);
    PreviewRuntime live;
    const auto version = miacode::chart_version::Version{miacode::chart_version::Family::Prism, true};
    live.setVideoHudVersion(version);
    live.setShowObjectStatsHud(true);
    const auto ex = live.frameStateSnapshot();
    ok &= require(ex->render.videoHudVersion == version && ex->render.showObjectStatsHud,
        "live EX preview publishes the selected palette and count panel", err);
    live.setShowObjectStatsHud(false);
    ok &= require(!live.frameStateSnapshot()->render.showObjectStatsHud && ex->render.showObjectStatsHud,
        "switching HUD contexts preserves earlier frame snapshots", err);
    live.setHudFontSettings(frame.hudFontSettings);
    const auto oldLive = live.frameStateSnapshot();
    frame.hudFontSettings.paths[static_cast<int>(PreviewHudFontArea::Timestamp)] = fontB;
    live.setHudFontSettings(frame.hudFontSettings);
    ambient.values.insert(QStringLiteral("hud_font_paths"), QJsonObject{{QStringLiteral("timestamp"), fontB}});
    gl.applyExportFrameTick(12.345, true, false, false, 0, 60);
    d3d.applyExportFrameTick(12.345, true, false, false, 0, 60);
    ok &= require(gl.frameState().hudFontSettings == oldLive->hudFontSettings
        && d3d.frameState().hudFontSettings == oldLive->hudFontSettings, "both render sessions retain captured fonts after live changes and frame ticks", err);
    ok &= require(live.frameStateSnapshot()->hudFontSettings == frame.hudFontSettings, "live preview accepts new settings independently", err);
    ok &= require(paint(gl.frameState()) == before && paint(d3d.frameState()) == before, "HUD output ignores ambient preference and live scene changes", err);
    ok &= require(fontBefore.family() != previewHudTimestampFontForArea(frame.hudFontSettings, PreviewHudFontArea::Timestamp, 20).family(), "different explicit font configurations resolve independently", err);
    ok &= require(paint(frame) != before, "explicit font changes affect rendered HUD", err);
    miacode::preferences::installPreferenceProvider(nullptr);
    if (ok) QTextStream(stdout) << "video_export_hud_font_snapshot_spec ok" << Qt::endl;
    return ok ? 0 : 1;
}
