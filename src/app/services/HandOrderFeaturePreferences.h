#pragma once

#include "app/services/PreferenceDocument.h"
#include "core/analysis/MuriRenderOptions.h"

namespace miacode::hand_order_features {

inline bool enabled(const QJsonObject& root)
{
    return root.value("app").toObject().value("public_manual_hand_order_enabled").toBool(false);
}

inline bool enabled() { return enabled(PreferenceDocument::loadPreferencesObject()); }

inline bool watermark(const QJsonObject& root)
{
    return root.value("app").toObject().value("public_manual_hand_order_watermark_enabled").toBool(false);
}

inline bool watermark() { return watermark(PreferenceDocument::loadPreferencesObject()); }

template<class Task>
void applyExportPolicy(Task& task)
{
    const auto preferences = PreferenceDocument::loadPreferencesObject();
    const bool authorized = enabled(preferences);
    if (!authorized) {
        task.showHandOrderAnnotations = false;
        if (renderModeShowsHandOrder(task.muriRenderOptions.renderMode))
            task.muriRenderOptions.renderMode = RenderMode::Native;
    }
    task.showHandOrderWatermark = authorized && watermark(preferences)
        && task.showHandOrderAnnotations;
}

} // namespace miacode::hand_order_features
