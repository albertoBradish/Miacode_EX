#include "audio/AudioSpectrumAnalysis.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace miacode::audio {
namespace {

using preview::scene::AudioSpectrum;
constexpr int kSize = 4096;
using Complex = std::complex<float>;
using Window = std::array<Complex, kSize>;

// Precompute the window, bit reversal and roots once for all time columns.
struct Transform {
    std::array<float, kSize> hann;
    std::array<int, kSize> reversed{};
    std::array<Complex, kSize / 2> roots;

    Transform()
    {
        for (int i = 0; i < kSize; ++i) {
            const float angle = 2.0f * std::numbers::pi_v<float> * i / kSize;
            hann[i] = 0.5f - 0.5f * std::cos(angle);
            reversed[i] = (reversed[i / 2] >> 1) | ((i & 1) * (kSize / 2));
            if (i < kSize / 2) roots[i] = std::polar(1.0f, -angle);
        }
    }

    void fft(Window& bins) const
    {
        for (int span = 2; span <= kSize; span *= 2) {
            const int stride = kSize / span;
            for (int start = 0; start < kSize; start += span) {
                for (int i = 0; i < span / 2; ++i) {
                    const Complex even = bins[start + i];
                    const Complex odd = bins[start + i + span / 2] * roots[i * stride];
                    bins[start + i] = even + odd;
                    bins[start + i + span / 2] = even - odd;
                }
            }
        }
    }
};

struct Filter {
    int first = 0;
    std::vector<float> weights;
};

// Triangular filters on logarithmic centres. At low frequencies use at
// least one FFT bin on either side so that no bar falls between bins.
std::array<Filter, AudioSpectrum::kBands> makeFilters(int sampleRate)
{
    std::array<Filter, AudioSpectrum::kBands> filters;
    const double step = std::pow(16000.0 / 50.0, 1.0 / (AudioSpectrum::kBands - 1));
    double center = 50.0 * kSize / sampleRate;
    for (auto& filter : filters) {
        const double left = std::min(center / step, center - 1.0);
        const double right = std::max(center * step, center + 1.0);
        filter.first = std::max(1, static_cast<int>(std::ceil(left)));
        for (int bin = filter.first; bin < kSize / 2 && bin < right; ++bin) {
            const double weight = bin < center ? (bin - left) / (center - left)
                                               : (right - bin) / (right - center);
            filter.weights.push_back(static_cast<float>(weight));
        }
        center *= step;
    }
    return filters;
}

} // namespace

std::shared_ptr<const AudioSpectrum> analyzeSpectrum(
    const audio_decode::DecodedMonoAudio& audio, const std::atomic_bool* cancelled)
{
    if (audio.isEmpty() || (cancelled && cancelled->load(std::memory_order_relaxed))) return {};
    static const Transform transform;
    const auto filters = makeFilters(audio.sampleRate);
    auto result = std::make_shared<AudioSpectrum>();
    result->durationSeconds = static_cast<double>(audio.samples.size()) / audio.sampleRate;
    const auto count = static_cast<std::size_t>(std::ceil(result->durationSeconds * AudioSpectrum::kFramesPerSecond));
    result->frames.reserve(count);
    AudioSpectrum::Bands smoothed{};
    Window bins;
    for (std::size_t frame = 0; frame < count; ++frame) {
        if (cancelled && cancelled->load(std::memory_order_relaxed)) return {};
        // Centre the analysis window on media time, zero-padding the track edges.
        const auto center = static_cast<qsizetype>(static_cast<qint64>(frame) * audio.sampleRate
                                                   / AudioSpectrum::kFramesPerSecond);
        float peak = 0;
        for (int i = 0; i < kSize; ++i) {
            const auto index = center + i - kSize / 2;
            const float sample = index >= 0 && index < audio.samples.size() ? audio.samples.at(index) : 0.0f;
            const float value = std::isfinite(sample) ? std::clamp(sample, -1.0f, 1.0f) : 0.0f;
            peak = std::max(peak, std::abs(value));
            bins[transform.reversed[i]] = value * transform.hann[i];
        }
        if (peak < 0.0001f) {
            smoothed.fill(0.0f);
        } else {
            transform.fft(bins);
            // One-sided Hann power, mapped from -72 dBFS to full scale.
            constexpr float scale = 16.0f / (1.5f * kSize * kSize);
            for (int i = 0; i < AudioSpectrum::kBands; ++i) {
                const auto& filter = filters[i];
                float power = 0;
                int bin = filter.first;
                for (float weight : filter.weights) power += weight * std::norm(bins[bin++]);
                const float db = 10.0f * std::log10(std::max(1e-9f, power * scale));
                const float level = std::clamp(1.0f + db / 72.0f, 0.0f, 1.0f);
                // Smooth on the analysis grid so seeking and export FPS never change the response.
                smoothed[i] = std::lerp(smoothed[i], level, level > smoothed[i] ? 0.78f : 0.24f);
            }
        }
        result->frames.push_back(smoothed);
    }
    return result;
}

} // namespace miacode::audio
