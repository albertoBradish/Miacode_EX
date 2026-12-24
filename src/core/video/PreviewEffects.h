#pragma once

#include <QJsonObject>
#include <QtGlobal>

namespace miacode::preview_video {

struct EffectSetting {
    bool enabled = false;
    int style = 0;
    int intensity = 70;

    bool operator==(const EffectSetting&) const = default;
    bool active() const { return enabled && intensity > 0; }
    qreal strength() const { return active() ? qBound(0, intensity, 100) / 100.0 : 0.0; }

    QJsonObject toJson() const
    {
        return {{QStringLiteral("enabled"), enabled}, {QStringLiteral("style"), style},
                {QStringLiteral("intensity"), intensity}};
    }
};

struct PreviewEffects {
    EffectSetting trail;
    EffectSetting judge;
    EffectSetting beat;

    bool operator==(const PreviewEffects&) const = default;
    QJsonObject toJson() const
    {
        return {{QStringLiteral("trail"), trail.toJson()}, {QStringLiteral("judge"), judge.toJson()},
                {QStringLiteral("beat"), beat.toJson()}};
    }

    // A live edit can change one field. Reject the entire update on bad input.
    bool applyJson(const QJsonObject& settings)
    {
        auto next = *this;
        const auto read = [&](const QString& key, EffectSetting& effect, int styleCount) {
            const auto value = settings.value(key);
            if (value.isUndefined()) return true;
            if (!value.isObject()) return false;
            const auto object = value.toObject();
            const auto enabled = object.value(QStringLiteral("enabled"));
            if (!enabled.isUndefined() && !enabled.isBool()) return false;
            effect.enabled = enabled.toBool(effect.enabled);
            const auto style = object.value(QStringLiteral("style"));
            const auto intensity = object.value(QStringLiteral("intensity"));
            if (!style.isUndefined()) effect.style = style.toInt(-1);
            if (!intensity.isUndefined()) effect.intensity = intensity.toInt(-1);
            return effect.style >= 0 && effect.style < styleCount
                && effect.intensity >= 0 && effect.intensity <= 100;
        };
        if (!read(QStringLiteral("trail"), next.trail, 3)
            || !read(QStringLiteral("judge"), next.judge, 2)
            || !read(QStringLiteral("beat"), next.beat, 3)) return false;
        *this = next;
        return true;
    }
};

} // namespace miacode::preview_video
