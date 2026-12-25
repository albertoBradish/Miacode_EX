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
    // Stable template values. Spectral bars use neither setting.
    enum Trigger { Continuous, Break, Drop, Chart, Smart };
    int beatTrigger = Smart;
    double beatInterval = 1.0;
    // Stable IDs shared with preview preferences, templates and worker snapshots.
    enum DropSpectrumStyle { Bars = 0, Ribbon = 1, Peaks = 2 };
    EffectSetting dropSpectrum;
    EffectSetting dropFlash;

    bool usesBeatEvents() const
    {
        return beat.active() && beat.style != 2 && (beatTrigger == Break || beatTrigger == Chart || beatTrigger == Smart);
    }
    bool hasDropEffects() const { return dropSpectrum.active() || dropFlash.active(); }
    bool usesDrop() const
    {
        return hasDropEffects()
            || (beat.active() && beat.style != 2 && (beatTrigger == Drop || beatTrigger == Smart));
    }

    bool operator==(const PreviewEffects&) const = default;
    QJsonObject toJson() const
    {
        auto background = beat.toJson();
        background.insert(QStringLiteral("trigger"), beatTrigger);
        background.insert(QStringLiteral("interval"), beatInterval);
        return {{QStringLiteral("trail"), trail.toJson()}, {QStringLiteral("judge"), judge.toJson()},
                {QStringLiteral("beat"), background},
                {QStringLiteral("dropSpectrum"), dropSpectrum.toJson()},
                {QStringLiteral("dropFlash"), dropFlash.toJson()}};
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
            || !read(QStringLiteral("beat"), next.beat, 3)
            || !read(QStringLiteral("dropSpectrum"), next.dropSpectrum, Peaks + 1)
            || !read(QStringLiteral("dropFlash"), next.dropFlash, 1)) return false;
        const auto background = settings.value(QStringLiteral("beat")).toObject();
        const auto trigger = background.value(QStringLiteral("trigger"));
        const auto interval = background.value(QStringLiteral("interval"));
        if (!trigger.isUndefined()) next.beatTrigger = trigger.toInt(-1);
        if (!interval.isUndefined()) next.beatInterval = interval.toDouble(-1.0);
        if (next.beatTrigger < Continuous || next.beatTrigger > Smart
            || (next.beatInterval != 0.5 && next.beatInterval != 1.0
                && next.beatInterval != 2.0 && next.beatInterval != 4.0)) return false;
        *this = next;
        return true;
    }
};

} // namespace miacode::preview_video
