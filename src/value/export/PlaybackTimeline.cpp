/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "value/export/PlaybackTimeline.h"

#include <utility>

namespace vgmtrans::core {

PlaybackTimeline::PlaybackTimeline(std::vector<SourcePlaybackSpan> spans) : spans_(std::move(spans)) {
  latestEnd_.reserve(spans_.size());
  u64 latestEnd = 0;
  for (const auto& span : spans_) {
    latestEnd = std::max(latestEnd, span.endTick);
    latestEnd_.push_back(latestEnd);
  }
}

std::optional<u64> PlaybackTimeline::firstTickFor(SourceAnnotationId annotation) const {
  const auto found = std::ranges::find(spans_, annotation, &SourcePlaybackSpan::annotation);
  return found == spans_.end() ? std::nullopt : std::optional{found->beginTick};
}

}  // namespace vgmtrans::core
