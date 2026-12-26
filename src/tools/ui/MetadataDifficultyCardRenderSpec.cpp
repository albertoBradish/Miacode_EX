#include "tools/RenderSpecPlatform.h"
#include "app/ui/document/DifficultyCardImage.h"

#include <QBuffer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QTextStream>
#include <memory>

class CardCapture final : public QObject
{
    Q_OBJECT
public:
    int selected = 0;
    QImage image;
    Q_INVOKABLE void receive(int difficulty, const QImage& rendered)
    {
        selected = difficulty;
        image = rendered;
    }
};

int main(int argc, char** argv)
{
    if (!miacode::testing::prepareRenderPlatform(false)) return 2;
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QGuiApplication app(argc, argv);
    QFile file(QStringLiteral(":/intro/templates/maimai_banner.json"));
    if (!file.open(QIODevice::ReadOnly)) return 2;
    QImage jacket(40, 40, QImage::Format_RGB32);
    jacket.fill(Qt::green);
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly) || !jacket.save(&buffer, "PNG")) return 2;
    CardCapture capture;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(MIACODE_QML_SPEC_IMPORT_ROOT));
    QQmlComponent fixture(&engine);
    fixture.setData(R"QML(
        import QtQuick
        import MiaCode.UI
        Window {
            id: demo
            width: 280; height: 260; visible: true
            required property var sink
            required property var difficultyCardTemplate
            required property url metadataCoverSource
            property int currentDifficultyId: 5
            property int documentRevision: 0
            property int documentOpenGeneration: 1
            property var difficulties: [{ id: 4, name: "EXPERT" }, { id: 5, name: "MASTER" }]
            signal documentReplaced()
            function finishPendingEdits() { ++documentRevision; return true }
            function difficultyCardTrack(id) {
                return { difficulty: id === 4 ? "EXPERT" : "MASTER", mode: "DX", level: "13+",
                    version: "PRiSM", title: "Test " + documentRevision, artist: "Artist", designer: "Designer", bpm: "150" }
            }
            function requestDifficultyCardSave(id, image) { sink.receive(id, image) }
            function difficultyCardRenderFailed() { console.error("Card failed to render") }
            MetadataDifficultyCard {
                id: card
                width: parent.width
                preferredCardHeight: 120
                documentSession: demo
                Component.onCompleted: Qt.callLater(() => card.selectedDifficultyId = 4)
            }
        }
    )QML", QUrl());
    const auto banner = QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
    std::unique_ptr<QObject> object(fixture.createWithInitialProperties({
        {"sink", QVariant::fromValue(&capture)},
        {"difficultyCardTemplate", banner},
        {"metadataCoverSource", QUrl(QStringLiteral("data:image/png;base64,") + QString::fromLatin1(buffer.data().toBase64()))}
    }));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window || !QTest::qWaitForWindowExposed(window)) {
        QTextStream(stderr) << fixture.errorString() << Qt::endl;
        return 1;
    }
    auto* button = window->findChild<QQuickItem*>("metadataCardExport");
    if (!button || !button->isEnabled()) return 1;
    QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene(button->boundingRect().center()).toPoint());
    if (!QTest::qWaitFor([&] { return !capture.image.isNull(); }, 5500)) return 1;
    const auto png = miacode::ui::difficultyCardImage(capture.image, banner);
    QBuffer encoded;
    if (png.devicePixelRatio() != 1 || !encoded.open(QIODevice::WriteOnly) || !png.save(&encoded, "PNG")) return 1;
    const auto image = QImage::fromData(encoded.data(), "PNG");
    if (capture.selected != 4 || image.size() != QSize(420, 690) || !image.hasAlphaChannel()
        || image.pixelColor(419, 0).alpha() != 0 || image.pixelColor(210, 210).green() < 230
        || image.pixelColor(210, 210).alpha() < 240) return 1;
    // Even a legacy track override with a version must leave the achievement bar blank.
    const auto layout = banner.value("layout").toMap();
    const auto bar = layout.value("uiAchievement").toMap();
    const int top = layout.value("mbaseTab").toMap().value("y").toInt();
    const QRect interior = QRect(bar.value("x").toInt(), bar.value("y").toInt() - top,
        bar.value("w").toInt(), bar.value("h").toInt()).adjusted(6, 6, -6, -6);
    for (int y = interior.top(); y <= interior.bottom(); ++y) {
        for (int x = interior.left(); x <= interior.right(); ++x) {
            if (image.pixel(x, y) != image.pixel(interior.topLeft())) {
                QTextStream(stderr) << "Unexpected text on the achievement bar" << Qt::endl;
                return 1;
            }
        }
    }
    for (int y = 0; y < 54; ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixelColor(x, y).alpha() > 220) return 0;
        }
    }
    QTextStream(stderr) << "The projecting tab is missing" << Qt::endl;
    return 1;
}

#include "MetadataDifficultyCardRenderSpec.moc"
