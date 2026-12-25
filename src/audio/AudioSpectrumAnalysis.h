#pragma once

#include "audio/AudioFileDecoder.h"
#include "core/scene/AudioSpectrum.h"
#include "core/video/PreviewEffects.h"

#include <atomic>
#include <memory>

namespace miacode::audio {

inline bool needsAudioSpectrum(const preview_video::PreviewEffects& effects, bool hasDrop = true)
{
    return (hasDrop && effects.dropSpectrum.active()) || (effects.beat.active() && effects.beat.style == 2);
}

std::shared_ptr<const preview::scene::AudioSpectrum> analyzeSpectrum(
    const audio_decode::DecodedMonoAudio& audio, const std::atomic_bool* cancelled = nullptr);

} // namespace miacode::audio
