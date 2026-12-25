#pragma once

#include <QImage>
#include <QVariantMap>

namespace miacode::ui {

// grabToImage returns device pixels. The saved PNG uses the template's
// native pixel grid, including the part of the tab above the frame.
inline QImage difficultyCardImage(const QImage& image, const QVariantMap& banner)
{
    const auto card = banner.value("card").toMap();
    const int top = banner.value("layout").toMap().value("mbaseTab").toMap().value("y").toInt();
    const QSize size(card.value("nativeWidth").toInt(), card.value("nativeHeight").toInt() - qMin(0, top));
    if (size.isEmpty() || image.isNull() || !image.hasAlphaChannel()) return {};
    QImage png = image.size() == size ? image : image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    png.setDevicePixelRatio(1);
    return png;
}

} // namespace miacode::ui
