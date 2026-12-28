#pragma once

#include <QtTypes>
#include <algorithm>

namespace miacode::preview {

// Render-thread policy. Only back off when swaps are both irregular and
// persistently slower than the display. An isolated missed refresh is normal.
class PreviewPresentPacing
{
public:
    explicit PreviewPresentPacing(qint64 displayIntervalNs)
        : displayNs_(displayIntervalNs) {}

    void presented(qint64 now)
    {
        const qint64 elapsed = lastSwapNs_ < 0 ? 0 : now - lastSwapNs_;
        lastSwapNs_ = now;
        if (elapsed <= 0 || elapsed > 50'000'000) {
            clearWindow();
            intervalNs_ = 0;
            deadlineNs_ = 0;
            stableWindows_ = 0;
            return;
        }
        const qint64 target = intervalNs_ ? intervalNs_ : displayNs_;
        ++samples_;
        totalNs_ += elapsed;
        if (elapsed > target + target / 4) ++late_;
        if (elapsed < target - target / 4) ++early_;
        if (totalNs_ < 500'000'000 || samples_ < 48) return;

        const qint64 mean = totalNs_ / samples_;
        if (!intervalNs_) {
            // Alternating bursts and stalls indicate a backed-up present queue.
            if (mean > displayNs_ + displayNs_ / 16 && late_ * 5 >= samples_
                && early_ * 25 >= samples_ && mean < maxIntervalNs()) {
                intervalNs_ = std::min(maxIntervalNs(), mean + mean / 4);
            }
        } else if (late_ || early_) {
            stableWindows_ = 0;
            if (late_ * 20 >= samples_) {
                intervalNs_ = std::min(maxIntervalNs(), intervalNs_ + intervalNs_ / 12);
            }
        } else if (++stableWindows_ == 3) {
            // Probe for recovered headroom without an abrupt return to bursts.
            stableWindows_ = 0;
            intervalNs_ -= intervalNs_ / 32;
            if (intervalNs_ <= displayNs_) intervalNs_ = 0;
        }
        clearWindow();
    }

    qint64 nextWaitNs(qint64 now)
    {
        if (!intervalNs_ || !deadlineNs_ || now > deadlineNs_ + intervalNs_ / 2) {
            deadlineNs_ = intervalNs_ ? now + intervalNs_ : 0;
            return 0;
        }
        const qint64 wait = std::clamp(deadlineNs_ - now, qint64(0), intervalNs_);
        deadlineNs_ += intervalNs_;
        return wait;
    }

    qint64 intervalNs() const { return intervalNs_; }

private:
    qint64 maxIntervalNs() const { return std::min<qint64>(displayNs_ * 3 / 2, 1'000'000'000 / 120); }
    void clearWindow()
    {
        samples_ = early_ = late_ = 0;
        totalNs_ = 0;
    }

    const qint64 displayNs_;
    qint64 intervalNs_ = 0;
    qint64 deadlineNs_ = 0;
    qint64 lastSwapNs_ = -1;
    qint64 totalNs_ = 0;
    int samples_ = 0;
    int early_ = 0;
    int late_ = 0;
    int stableWindows_ = 0;
};

} // namespace miacode::preview
