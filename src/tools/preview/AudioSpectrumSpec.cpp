#include "audio/AudioSpectrumAnalysis.h"

#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
using miacode::preview::scene::AudioSpectrum;

bool silent(const AudioSpectrum::Bands& bands)
{
    return std::all_of(bands.begin(), bands.end(), [](float v) { return v == 0.0f; });
}

bool peakNear(const AudioSpectrum::Bands& bands, double frequency)
{
    const auto peak = std::max_element(bands.begin(), bands.end());
    const double expected = (AudioSpectrum::kBands - 1) * std::log(frequency / 50.0) / std::log(16000.0 / 50.0);
    return *peak > 0.65f && std::abs((peak - bands.begin()) - expected) <= 1.0;
}
} // namespace

int main()
{
    using namespace miacode;
    bool ok = true;
    const auto expect = [&](bool condition, const char* message) {
        if (!condition) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
        ok &= condition;
    };
    preview_video::PreviewEffects effects;
    for (int style : {0, 1, 2}) {
        effects.beat = {true, style, 80};
        for (int trigger = 0; trigger <= preview_video::PreviewEffects::Smart; ++trigger) {
            effects.beatTrigger = trigger;
            effects.beatInterval = 4.0;
            expect(audio::needsAudioSpectrum(effects) == (style == 2), "only spectral bars need audio");
        }
    }
    effects.beat.enabled = false;
    expect(!audio::needsAudioSpectrum(effects), "disabled bars skip analysis");
    effects.beat = {true, 2, 0};
    expect(!audio::needsAudioSpectrum(effects), "zero strength skips analysis");

    effects.dropFlash.enabled = true;
    expect(effects.usesDrop() && !audio::needsAudioSpectrum(effects), "entry flash needs no FFT");
    effects.dropFlash.enabled = false;
    effects.dropSpectrum.enabled = true;
    expect(effects.usesDrop() && audio::needsAudioSpectrum(effects)
        && !audio::needsAudioSpectrum(effects, false), "standalone Drop bars skip exports without Drop ranges");
    effects.dropSpectrum.intensity = 0;
    expect(!effects.usesDrop() && !audio::needsAudioSpectrum(effects), "zero Drop intensity skips analysis");

    // In-memory frequency and silence probes only. No device, file or playback.
    audio_decode::DecodedMonoAudio pcm;
    expect(!audio::analyzeSpectrum(pcm), "empty input has no spectrum");
    constexpr int rate = 48000;
    pcm.sampleRate = rate;
    pcm.samples.fill(0.0f, rate);
    for (int i = 0; i < rate / 4; ++i) {
        const double radians = 2.0 * std::numbers::pi * i / rate;
        pcm.samples[i] = static_cast<float>(0.5 * std::sin(125.0 * radians));
        pcm.samples[rate / 2 + i] = static_cast<float>(0.5 * std::sin(6000.0 * radians));
    }
    pcm.samples[rate - 1] = std::numeric_limits<float>::quiet_NaN();
    const std::atomic_bool cancelled{true};
    expect(!audio::analyzeSpectrum(pcm, &cancelled), "cancelled analysis returns no partial result");
    const auto data = audio::analyzeSpectrum(pcm);
    if (!data || data->frames.size() != AudioSpectrum::kFramesPerSecond) return 1;
    const auto low = data->at(0.15);
    expect(peakNear(low, 125.0) && peakNear(data->at(0.65), 6000.0), "log bands follow actual input frequencies");
    expect(silent(data->at(0.4)) && silent(data->at(0.92)), "silence clears all bars");
    expect(data->at(0.15) == low, "backward seeking returns the same column");
    expect(silent(data->at(-0.01)) && silent(data->at(1.0)) && silent(data->at(3.0))
        && silent(data->at(std::numeric_limits<double>::quiet_NaN())), "out-of-track requests are silent");
    for (const auto& column : data->frames)
        expect(std::all_of(column.begin(), column.end(), [](float v) { return v >= 0.0f && v <= 1.0f; }),
               "every level is finite and normalized");
    AudioSpectrum pair;
    pair.durationSeconds = 2.0 / AudioSpectrum::kFramesPerSecond;
    pair.frames.resize(2);
    pair.frames.back()[7] = 1.0f;
    expect(std::abs(pair.at(0.5 / AudioSpectrum::kFramesPerSecond)[7] - 0.5f) < 1e-6f,
           "interpolation depends on media time, not frame rate");
    return ok ? 0 : 1;
}
