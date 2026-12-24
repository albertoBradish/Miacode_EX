#include "app/ui/theme/ThemeVariantResolver.h"

#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QJSEngine>
#include <QQuickItem>

namespace {

using miacode::ui::ThemeVariant;
using miacode::ui::ThemeVariantResolver;

// Execute the production QML geometry functions with fixed layout measurements.
QString qmlFunction(const QString& path, const QString& name)
{
    QFile file(QStringLiteral(MIACODE_SOURCE_ROOT "/src/app/ui/") + path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    const auto source = QString::fromUtf8(file.readAll());
    const auto start = source.indexOf(QStringLiteral("function ") + name + '(');
    if (start < 0) return {};
    int depth = 0;
    for (auto i = start; i < source.size(); ++i) {
        if (source.at(i) == '{') ++depth;
        if (source.at(i) == '}' && --depth == 0) return source.mid(start, i - start + 1);
    }
    return {};
}

bool expectPoint(const char* name, const QPoint& actual, const QPoint& expected)
{
    if (actual == expected) {
        return true;
    }
    qCritical().nospace() << name << ": expected " << expected << ", got " << actual;
    return false;
}

bool expectAppearance(
    const char* name,
    ThemeVariant actual,
    ThemeVariant expected)
{
    if (actual == expected) {
        return true;
    }
    qCritical().nospace() << name << ": appearance mismatch";
    return false;
}

}  // namespace

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    bool ok = true;

    QQuickItem surface;
    surface.setPosition(QPointF(160, 125));
    const QRect actionScreenRect = surface.mapRectToScene(QRectF(20, 0, 60, 30)).toRect();
    if (actionScreenRect != QRect(180, 125, 60, 30)) {
        qCritical() << "surface-local action rect did not include adopted window origin"
                    << actionScreenRect;
        ok = false;
    }
    QJSEngine engine;
    const QString openMenu = qmlFunction("chrome/MainMenu.qml", "openAnchoredMenu");
    const QString placeMenu = qmlFunction("editor/SourceEditor.qml", "placeAt");
    if (openMenu.isEmpty() || placeMenu.isEmpty()) {
        qCritical() << "missing QML menu placement functions";
        return 1;
    }
    const auto opened = engine.evaluate(openMenu + QStringLiteral(R"(
        const root = {}, Popup = {CloseOnEscape: 1, CloseOnPressOutsideParent: 2};
        const anchor = {x: 400, y: 200, width: 80, height: 24};
        let position;
        const menu = {enter: {}, popup: function(item, x, y) {
            if (item === anchor) position = [item.x + x, item.y + y];
        }};
        openAnchoredMenu(menu, anchor);
        position;
    )"));
    ok &= expectPoint("opens below action",
        QPoint(opened.property(0).toInt(), opened.property(1).toInt()), QPoint(400, 224));

    auto place = engine.evaluate(QStringLiteral(R"(
        (function(x, y, lineHeight, width, height, padding) {
            const parent = {width: 1440, height: 900}, Theme = {menuPadding: padding};
            const contentItem = {forceLayout: function() {}}, implicitWidth = width;
            const Qt = {rect: function(x, y, w, h) { return [x, y, w, h] }};
            function measuredHeight() { return height }
            let placement;
    )") + placeMenu + QStringLiteral(R"(
            placeAt({x: x, y: y}, {y: y, height: lineHeight});
            return placement;
        })
    )"));
    const auto popup = [&](int x, int y, int h, int width, int height, int padding = 0) {
        const auto rect = place.call({x, y, h, width, height, padding});
        if (!rect.isArray()) { qCritical() << rect.toString(); ok = false; }
        return QRect(rect.property(0).toInt(), rect.property(1).toInt(),
                     rect.property(2).toInt(), rect.property(3).toInt());
    };
    ok &= expectPoint(
        "clamps at right edge",
        popup(1380, 200, 24, 180, 120).topLeft(),
        QPoint(1260, 224));
    ok &= expectPoint("uses available space to the right at the bottom edge",
        popup(400, 850, 24, 180, 120).topLeft(), QPoint(400, 780));
    ok &= expectPoint(
        "flips above action at bottom edge",
        popup(1380, 850, 24, 180, 120).topLeft(),
        QPoint(1260, 730));
    ok &= expectPoint("flipped popup respects menu padding",
        popup(1380, 850, 24, 180, 120, 6).topLeft(), QPoint(1260, 724));
    const auto oversized = popup(-20, -10, 20, 1600, 1000);
    ok &= expectPoint(
        "clamps oversized popup to available origin",
        oversized.topLeft(),
        QPoint(0, 0));
    ok &= oversized.size() == QSize(1440, 900);

    using Preference = PreferenceDocument::ThemePreference;
    for (auto scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark, Qt::ColorScheme::Unknown}) {
        ok &= expectAppearance("system appearance", ThemeVariantResolver::resolve(Preference::System, scheme),
            scheme == Qt::ColorScheme::Light ? ThemeVariant::Light : ThemeVariant::Dark);
        ok &= expectAppearance("light appearance", ThemeVariantResolver::resolve(Preference::Light, scheme),
            ThemeVariant::Light);
        ok &= expectAppearance("dark appearance", ThemeVariantResolver::resolve(Preference::Dark, scheme),
            ThemeVariant::Dark);
        ok &= expectAppearance("legacy appearance", ThemeVariantResolver::resolve(Preference::Legacy, scheme),
            ThemeVariant::Dark);
    }

    return ok ? 0 : 1;
}
