#pragma once

#include <QRect>

namespace miacode::video_export {

struct ChartPairLayout {
    QRect first;
    QRect second;
};

// The chart-preview intro reserves the left half for its banner. Partition
// the remaining pixels exactly, including odd dimensions such as 854 / 2.
inline ChartPairLayout chartPairLayout(QSize output, bool chartPreview)
{
    const int x = chartPreview ? output.width() / 2 : 0;
    const int w = output.width() - x;
    const int h = output.height();
    if (w >= h) {
        return {{x, 0, w / 2, h}, {x + w / 2, 0, w - w / 2, h}};
    }
    return {{x, 0, w, h / 2}, {x, h / 2, w, h - h / 2}};
}

} // namespace miacode::video_export
