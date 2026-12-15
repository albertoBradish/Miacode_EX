#pragma once

#include <limits>

namespace miacode::preview::scene { struct PreviewFrameState; }

namespace miacode::cover_export {

struct CoverFrameSelection {
    double seconds = 0.0;
    int visibleObjects = 0;
};

// Export scene markers are already on the media clock. For raw parser markers
// pass the chart's &first as the offset.
CoverFrameSelection densestCoverFrame(const preview::scene::PreviewFrameState& state,
    double timelineOffsetSeconds, double durationSeconds = std::numeric_limits<double>::infinity());

} // namespace miacode::cover_export
