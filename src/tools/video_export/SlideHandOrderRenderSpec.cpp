#include "core/chart/parser/SimaiParser.h"
#include "core/scene/PreviewHandOrderRendering.h"
#include "core/scene/PreviewSceneConstants.h"
#include "core/scene/PreviewSceneGeometry.h"
#include "core/scene/PreviewTrackLayerState.h"
#include "export/session/PreviewQuickExportSession.h"
#include "preview/runtime/PreviewSceneAssetLoader.h"

#include <QDir>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTextStream>

using namespace miacode::preview::scene;

int main(int argc, char** argv)
{
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    bool ok = true;
    const auto expect = [&](bool pass, const QString& name) {
        QTextStream(pass ? stdout : stderr) << (pass ? "PASS: " : "FAIL: ") << name << '\n';
        ok &= pass;
    };
    const QString output = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (!output.isEmpty()) expect(QDir().mkpath(output), QStringLiteral("render evidence directory exists"));

    TimelineNoteMarker retrace;
    retrace.slideSegmentPoints = {{{0, 0}, {100, 0}, {0, 0}, {100, 0}, {0, 0}}};
    retrace.slideTrackAreaPoints = {{{{50, 0}, {50, 0}, {50, 0}, {50, 0}}}};
    retrace.slideTrackAreaThresholds = {{0.0}};
    bool correctTurns = true;
    for (int arrow = 0; arrow < 4; ++arrow)
        correctTurns &= qAbs(previewSlideArrowSegmentProgress(retrace, 0, 0, arrow) - (0.875 - arrow * 0.25)) < 1e-12;
    expect(correctTurns, QStringLiteral("checkpoint prior disambiguates four coinciding points on different retraced turns"));
    TimelineNoteMarker bounded;
    QVector<QPointF> boundedPoints;
    for (int point = 0; point <= 5; ++point) boundedPoints.append({point * 20.0, 1.0});
    for (int point = 6; point < 15; ++point) boundedPoints.append({100.0, 100.0});
    for (int point = 15; point <= 20; ++point) boundedPoints.append({(20 - point) * 20.0, 0.0});
    bounded.slideSegmentPoints = {boundedPoints};
    bounded.slideTrackAreaPoints = {{{{50, 0}}}};
    bounded.slideTrackAreaThresholds = {{0.0, 0.25}};
    expect(qAbs(previewSlideArrowSegmentProgress(bounded, 0, 0, 0) - 0.125) < 1e-12,
        QStringLiteral("the bounded prior excludes a geometrically closer point on a distant loop turn"));
    TimelineNoteMarker straight = retrace;
    straight.slideSegmentPoints = {{{0, 0}, {10, 0}, {100, 0}}};
    straight.slideTrackAreaPoints = {{{{10, 0}}}};
    expect(qAbs(previewSlideArrowSegmentProgress(straight, 0, 0, 0) - 0.5) < 1e-12,
        QStringLiteral("projection uses native sample time rather than polyline arc length"));
    TimelineNoteMarker missing = retrace;
    missing.slideSegmentPoints.clear();
    expect(previewSlideArrowSegmentProgress(missing, 0, 0, 2) == previewSlideArrowCheckpointProgress(missing, 0, 0, 2),
        QStringLiteral("missing native samples retain the previous checkpoint fallback"));
    TimelineNoteMarker chained = retrace;
    chained.slideSegmentDurations = {1.0, 3.0};
    expect(qAbs(previewSlideMovementProgress(chained, 1, 0.5) - 0.625) < 1e-12,
        QStringLiteral("chain movement progress retains the existing duration semantics"));

    const auto assets = miacode::preview::runtime::PreviewSceneAssetLoader::load(
        QStringLiteral(MIACODE_SOURCE_ROOT "/assets/skin/skinSD"), PreviewOutlineVariant::Line);
    PreviewFrameState state;
    state.skin = assets.skinAssets;
    state.render.layoutSquareScale = 1.0;
    state.render.showHandOrderAnnotations = true;
    state.muriRenderOptions.showSlideTracks = true;
    const QRectF rect = playfieldRectForStage(QRectF(0, 0, 720, 720), 1.0);
    PreviewQuickExportSession renderer;
    renderer.setFrameSize(QSize(720, 720));
    renderer.setLayerFlags(TrackLayer);
    renderer.setFrameState(state);
    QString error;
    if (!renderer.initialize(QSurfaceFormat(), nullptr, &error)) {
        expect(false, QStringLiteral("real QSG renderer initializes: ") + error);
        return 1;
    }
    const auto render = [&](const QString& name) {
        renderer.setFrameState(state);
        const QImage image = renderer.renderFrame(&error);
        expect(!image.isNull(), name + QStringLiteral(" renders through shared QSG: ") + error);
        if (!image.isNull() && !output.isEmpty())
            expect(image.save(QDir(output).filePath(name + QStringLiteral(".png"))), name + QStringLiteral(" evidence saved"));
        return image;
    };
    const QString native = QStringLiteral("(120){4}1-3-5[1:1],E");
    const QString source = QStringLiteral("(120){4}1-3-5[1:1]~[head=l;track=0:l|0.5:r],E");
    const auto parsed = SimaiParser::validateSyntax(source);
    expect(parsed.ok && parsed.annotationErrors.isEmpty() && parsed.noteMarkers.size() == 1,
        QStringLiteral("manually annotated Slide chain parses"));
    if (parsed.noteMarkers.size() != 1) return 1;
    state.noteMarkers = parsed.noteMarkers;
    state.playheadSeconds = state.noteMarkers.constFirst().second;
    ++state.sceneContentRevision;
    auto descriptorState = state;
    descriptorState.skin.handOrderVariants.clear();
    const auto layer = buildPreviewTrackLayerState(descriptorState, PreviewActiveMarkerView(descriptorState.noteMarkers), rect);
    int leftHand = 0;
    int rightHand = 0;
    for (const auto& sprite : layer.sprites) {
        leftHand += sprite.handOrderHand == HandOrderHand::Left;
        rightHand += sprite.handOrderHand == HandOrderHand::Right;
    }
    expect(leftHand > 0 && rightHand > 0,
        QStringLiteral("shared preview/export layer uses both manually annotated hands"));
    const QImage colored = render(QStringLiteral("slide-hand-order-manual"));
    int bluePixels = 0;
    int redPixels = 0;
    for (int y = 0; y < colored.height(); ++y) {
        for (int x = 0; x < colored.width(); ++x) {
            const QColor pixel = colored.pixelColor(x, y);
            if (pixel.alpha() < 100) continue;
            bluePixels += pixel.blue() > pixel.red() + 30;
            redPixels += pixel.red() > pixel.blue() + 30;
        }
    }
    expect(bluePixels > 100 && redPixels > 100,
        QStringLiteral("real QSG raster retains both annotated hand colors"));
    state.render.showHandOrderAnnotations = false;
    const QImage hidden = render(QStringLiteral("slide-hand-order-hidden"));
    state.noteMarkers = SimaiParser::parseForTimeline(native).noteMarkers;
    ++state.sceneContentRevision;
    expect(render(QStringLiteral("slide-hand-order-native")) == hidden,
        QStringLiteral("hiding hand colors preserves native Slide rendering"));
    renderer.setLayerFlags(TouchLayer | TouchHoldLayer);
    state.render.showHandOrderAnnotations = true;
    for (const QString& suffix : {QStringLiteral("m"), QStringLiteral("w")}) {
        const QString chart = QStringLiteral("(120){4},C~%1,,,,Ch[8:1]~%1,E").arg(suffix);
        const auto parsed = SimaiParser::validateSyntax(chart);
        expect(parsed.ok && parsed.annotationErrors.isEmpty() && parsed.noteMarkers.size() == 2,
            QStringLiteral("~%1 is accepted for Touch and Touch Hold").arg(suffix));
        state.noteMarkers = parsed.noteMarkers;
        if (parsed.noteMarkers.isEmpty()) continue;
        ++state.sceneContentRevision;
        state.playheadSeconds = parsed.noteMarkers.first().second - 0.12;
        const QImage image = render(QStringLiteral("touch-either-%1").arg(suffix));
        if (image.isNull()) continue;
        int blue = 0, red = 0, wrong = 0, visible = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (pixel.alpha() < 100) continue;
                ++visible;
                const bool isBlue = pixel.blue() > pixel.red() + 36;
                const bool isRed = pixel.red() > pixel.blue() + 36;
                if (x < image.width() / 2) { blue += isBlue; wrong += isRed; }
                else { red += isRed; wrong += isBlue; }
            }
        }
        expect(visible > 200 && (suffix == QStringLiteral("m")
                ? blue > 100 && red > 100 && wrong <= 8 : blue + red + wrong <= 8),
            QStringLiteral("~%1 Touch palette (%2 blue left, %3 red right, %4 other colored pixels)")
                .arg(suffix).arg(blue).arg(red).arg(wrong));
    }
    renderer.invalidate();
    return ok ? 0 : 1;
}
