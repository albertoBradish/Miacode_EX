#pragma once

#include "export/video_export/EncoderProbeCache.h"
#include "common/DebugLog.h"
#include "common/RuntimePaths.h"
#include <QDir>
#include <QSettings>

#include <mutex>

namespace miacode::runtime {

// Encoder probing is a machine cache, separate from portable user preferences.
class SettingsEncoderProbeCache final : public miacode::video_export::EncoderProbeCache {
public:
    void invalidate() override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        loaded_ = false;
    }

    QString preferredHardwareEncoder() const override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (loaded_) {
            return cachedCodec_;
        }
        const QString path = cachePath();
        if (path.isEmpty()) return {};
        QSettings settings(path, QSettings::IniFormat);
        const QString codec = settings.value(key()).toString().trimmed();
        if (settings.status() != QSettings::NoError) {
            miacode::debug_log::appendLine(miacode::debug_log::Channel::Export,
                QStringLiteral("encoder_probe_cache"),
                QStringLiteral("encoder_probe_cache_read_failed path=%1 status=%2")
                    .arg(settings.fileName()).arg(static_cast<int>(settings.status())),
                true, miacode::debug_log::Level::Error);
            cachedCodec_.clear();
            loaded_ = true;
            return {};
        }
        cachedCodec_ = codec;
        loaded_ = true;
        return cachedCodec_;
    }
    void rememberPreferredHardwareEncoder(const QString& codec) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const QString normalized = codec.trimmed();
        const QString path = cachePath();
        if (path.isEmpty()) return;
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue(key(), normalized);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            miacode::debug_log::appendLine(miacode::debug_log::Channel::Export,
                QStringLiteral("encoder_probe_cache"), QStringLiteral("encoder_probe_cache_write_failed path=%1 status=%2")
                                .arg(settings.fileName()).arg(static_cast<int>(settings.status())),
                true, miacode::debug_log::Level::Error);
            return;
        }
        cachedCodec_ = normalized;
        loaded_ = true;
    }
private:
    static QString cachePath()
    {
        const QString root = miacode::runtime_paths::cacheDirectory();
        return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("video_export_runtime.ini"));
    }
    static QString key()
    {
        return QStringLiteral("video_export/runtime_probe/preferred_hardware_encoder");
    }

    mutable std::mutex mutex_;
    mutable bool loaded_ = false;
    mutable QString cachedCodec_;
};

} // namespace miacode::runtime
