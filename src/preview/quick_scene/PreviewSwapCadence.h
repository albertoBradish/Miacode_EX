#pragma once

#include <QtGlobal>
#include <cmath>
#include <optional>
#include <utility>

namespace miacode::preview {

// Render-thread only, one instance per window binding. Several synchronizations
// may precede one swap. Only the last completed layer build reaches that swap.
class PreviewSwapCadence {
public:
    struct Window {
        int swaps = 0;
        int builds = 0;
        int advances = 0;
        int repeats = 0;
        int backwards = 0;
        double maxSwapGapMs = 0;
        double longestSwapBeginToSyncMs = -1;
        double maxChartGapMs = 0;
        double maxStepMs = 0;
    };

    struct Sample {
        double swapGapMs = -1;
        double chartGapMs = -1;
        double stepSeconds = 0;
        bool changed = false;
    };

    void stage(double chartSeconds) { pending_ = chartSeconds; }

    Sample recordSwap(qint64 nowNs, double beginToSyncMs = -1)
    {
        Sample sample;
        ++window_.swaps;
        if (lastSwapNs_ >= 0) {
            sample.swapGapMs = (nowNs - lastSwapNs_) / 1e6;
            if (sample.swapGapMs > window_.maxSwapGapMs) {
                window_.maxSwapGapMs = sample.swapGapMs;
                window_.longestSwapBeginToSyncMs = beginToSyncMs;
            }
        }
        lastSwapNs_ = nowNs;
        if (lastChangeNs_ >= 0) {
            // Include an ongoing freeze even when the chart never advances again.
            window_.maxChartGapMs = qMax(window_.maxChartGapMs, (nowNs - lastChangeNs_) / 1e6);
        }
        if (!pending_) return sample;
        ++window_.builds;
        const double next = *pending_;
        pending_.reset();
        if (lastChangeNs_ >= 0) {
            sample.stepSeconds = next - lastChartSeconds_;
            if (std::abs(sample.stepSeconds) <= 1e-6) {
                ++window_.repeats;
                return sample;
            }
            sample.chartGapMs = (nowNs - lastChangeNs_) / 1e6;
            if (sample.stepSeconds > 0) {
                ++window_.advances;
                window_.maxStepMs = qMax(window_.maxStepMs, sample.stepSeconds * 1000);
            } else {
                ++window_.backwards;
            }
        }
        sample.changed = true;
        lastChangeNs_ = nowNs;
        lastChartSeconds_ = next;
        return sample;
    }

    Window takeWindow() { return std::exchange(window_, Window{}); }

private:
    std::optional<double> pending_;
    double lastChartSeconds_ = 0;
    qint64 lastChangeNs_ = -1;
    qint64 lastSwapNs_ = -1;
    Window window_;
};

}  // namespace miacode::preview
