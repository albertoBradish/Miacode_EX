#pragma once

#include <memory>
#include <atomic>

#include <QString>
#include <QVector>

#include "audio/AudioFileDecoder.h"

namespace miacode::preview::scene {
struct AudioSpectrum;
}

namespace miacode::audio_decode {

DecodedMonoAudio decodeFileToMono(
    const QString& path,
    int targetSampleRate);
DecodedMonoAudio decodeFileToMono(
    const QString& path, int targetSampleRate,
    double maximumDurationSeconds, const std::atomic_bool* cancelled);
double probeFileDurationSeconds(const QString& path);
std::shared_ptr<const preview::scene::AudioSpectrum> decodeTrackSpectrum(
    const QString& path, const std::atomic_bool* cancelled = nullptr);

// decodeFileToMono() behind the AudioFileDecoder interface ("bass").
std::shared_ptr<const AudioFileDecoder> bassAudioFileDecoder();

}  // namespace miacode::audio_decode
