#pragma once

#include "app/services/PreferenceDocument.h"
#include "core/analysis/MuriRenderOptions.h"

namespace miacode::hand_order_features {

inline constexpr bool enabled() { return true; }

inline bool watermark(const QJsonObject& root)
{
    return root.value("app").toObject().value("hand_order_watermark_enabled").toBool(false);
}

inline bool watermark() { return watermark(PreferenceDocument::loadPreferencesObject()); }

inline QString designer(const QJsonObject& root)
{
    return root.value("app").toObject().value("sticking_designer")
        .toString().simplified();
}

inline QString designer() { return designer(PreferenceDocument::loadPreferencesObject()); }

template<class Task>
void applyExportPolicy(Task& task)
{
    const auto preferences = PreferenceDocument::loadPreferencesObject();
    task.showHandOrderWatermark = task.allowHandOrderWatermark && watermark(preferences);
}

} // namespace miacode::hand_order_features
