/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/sequence/PerformanceModel.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace vgmtrans::core {

class PlaybackTimeline {
public:
  // Queries use MIDI playback ticks. Spans retain their original execution order.
  explicit PlaybackTimeline(const PerformanceSequence& performance);

  // Query ticks are inclusive in either direction. Spans have exclusive ends and borrow from the timeline.
  [[nodiscard]] auto overlapping(u64 firstTick, u64 lastTick) const {
    if (lastTick < firstTick) {
      std::swap(firstTick, lastTick);
    }
    const auto expired = std::ranges::upper_bound(latestEnd_, firstTick) - latestEnd_.begin();
    return std::span{spans_} | std::views::drop(expired)
           | std::views::take_while([lastTick](const auto& span) { return span.beginTick <= lastTick; })
           | std::views::filter([firstTick](const auto& span) { return span.endTick > firstTick; });
  }

  [[nodiscard]] std::optional<u64> firstTickFor(SourceAnnotationId annotation) const;

private:
  std::vector<SourcePlaybackSpan> spans_;
  std::vector<u64> latestEnd_;  // Greatest end tick through each span, including that span.
};

}  // namespace vgmtrans::core
