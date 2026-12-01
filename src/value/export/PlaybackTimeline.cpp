/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "value/export/PlaybackTimeline.h"
#include "value/export/midi/MidiExporter.h"

namespace vgmtrans::core {

PlaybackTimeline::PlaybackTimeline(const PerformanceSequence& performance) : spans_(performance.sourceSpans) {
  latestEnd_.reserve(spans_.size());
  u64 latestEnd = 0;
  for (auto& span : spans_) {
    const u64 begin = midiTick(performance.timebase, span.beginTick);
    // Even a one-tick VM command needs a visible interval after rounding.
    span.endTick = std::max(midiTick(performance.timebase, span.endTick),
                            addTicks(begin, span.endTick > span.beginTick));
    span.beginTick = begin;
    latestEnd = std::max(latestEnd, span.endTick);
    latestEnd_.push_back(latestEnd);
  }
}

std::optional<u64> PlaybackTimeline::firstTickFor(SourceAnnotationId annotation) const {
  const auto found = std::ranges::find(spans_, annotation, &SourcePlaybackSpan::annotation);
  return found == spans_.end() ? std::nullopt : std::optional{found->beginTick};
}

}  // namespace vgmtrans::core
