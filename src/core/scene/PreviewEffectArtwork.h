#pragma once

#include "core/scene/PreviewSpriteDescriptor.h"

#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <array>

namespace miacode::preview::scene::effect_art {

enum class Shape { Ribbon, Glint, Bloom, Ring };
enum class Ink { Left, Right, Neutral, White, Gold };

inline Ink handInk(HandOrderHand hand)
{
    if (hand == HandOrderHand::Left) return Ink::Left;
    if (hand == HandOrderHand::Right) return Ink::Right;
    return Ink::Neutral;
}

inline QImage render(Shape shape, QColor color)
{
    const int size = shape == Shape::Ribbon ? 64 : shape == Shape::Glint ? 96 : 256;
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(size / 256.0, size / 256.0);
    painter.translate(128, 128);
    painter.setPen(Qt::NoPen);
    const auto alpha = [](QColor c, int a) { c.setAlpha(a); return c; };
    const QColor white(255, 255, 251);
    if (shape == Shape::Glint) {
        QPainterPath star;
        star.moveTo(0, -124);
        star.quadTo(6, -11, 102, 0);
        star.quadTo(6, 10, 0, 124);
        star.quadTo(-6, 10, -102, 0);
        star.quadTo(-6, -11, 0, -124);
        painter.fillPath(star, color);
        painter.setBrush(white);
        painter.drawEllipse(QPointF(), 18.0, 18.0);
    } else if (shape == Shape::Ring) {
        for (int i = 5; i > 0; --i) {
            painter.setPen(QPen(alpha(color, 22), i * 4.0));
            painter.drawEllipse(QPointF(), 110.0, 110.0);
        }
        painter.setPen(QPen(color, 4.7));
        painter.drawEllipse(QPointF(), 110.0, 110.0);
        painter.setPen(QPen(alpha(white, 180), 1.7));
        painter.drawEllipse(QPointF(), 110.0, 110.0);
    } else {
        QRadialGradient gradient(QPointF(), 127);
        if (shape == Shape::Ribbon) {
            // One stamp carries the white core, tinted band and diffuse edge.
            gradient.setColorAt(0, white);
            gradient.setColorAt(0.10, alpha(white, 222));
            gradient.setColorAt(0.21, alpha(color, 200));
            gradient.setColorAt(0.45, alpha(color, 70));
            gradient.setColorAt(0.65, alpha(color, 20));
        } else {
            gradient.setColorAt(0, alpha(white, 231));
            gradient.setColorAt(0.19, alpha(white, 181));
            gradient.setColorAt(0.38, alpha(color, 168));
            gradient.setColorAt(0.52, alpha(color, 113));
            gradient.setColorAt(0.73, alpha(color, 42));
        }
        gradient.setColorAt(1, alpha(color, 0));
        painter.setBrush(gradient);
        painter.drawEllipse(QPointF(), 127.0, 127.0);
    }
    painter.end();
    return image;
}

inline const QImage* imageFor(Shape shape, Ink ink)
{
    // Stable image addresses and cache keys across frames and render sessions.
    static const auto images = [] {
        constexpr std::array<QRgb, 5> colors{0x58c5ff, 0xff5677, 0x63f6ed, 0xfffbea, 0xffda69};
        std::array<std::array<QImage, colors.size()>, 4> result;
        for (size_t i = 0; i < result.size(); ++i)
            for (size_t j = 0; j < colors.size(); ++j)
                result[i][j] = render(static_cast<Shape>(i), QColor::fromRgb(colors[j]));
        return result;
    }();
    return &images[static_cast<size_t>(shape)][static_cast<size_t>(ink)];
}

inline void append(PreviewSpriteDescriptors& out, Shape shape, Ink ink, QPointF center,
                   qreal diameter, qreal opacity, qreal angle = 0.0)
{
    if (opacity < 0.002 || diameter < 0.1) return;
    PreviewSpriteDescriptor sprite;
    sprite.image = imageFor(shape, ink);
    sprite.center = center;
    sprite.width = sprite.height = diameter;
    sprite.rotationDegrees = angle;
    sprite.opacity = opacity;
    out.append(sprite);
}

}  // namespace miacode::preview::scene::effect_art
