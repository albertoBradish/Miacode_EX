#pragma once

#include <QString>

namespace miacode::ui {

struct ChartTextChange {
    int start;
    int oldEnd;
    int newEnd;
};

inline ChartTextChange changedChartRange(const QString& original, const QString& edited)
{
    int start = 0;
    int oldEnd = original.size(), newEnd = edited.size();
    while (start < oldEnd && start < newEnd && original[start] == edited[start]) ++start;
    while (oldEnd > start && newEnd > start && original[oldEnd - 1] == edited[newEnd - 1]) {
        --oldEnd;
        --newEnd;
    }
    return {start, oldEnd, newEnd};
}

} // namespace miacode::ui
