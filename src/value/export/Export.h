/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/export/ExportTypes.h"
#include "value/export/PlaybackTimeline.h"

#include <memory>

namespace vgmtrans::core {

class SessionSnapshot;
class SourceStore;

// Standard MIDI and SoundFont data prepared from one rendered performance.
// Only the source timeline is retained for inspectors; events and prepared
// instrument definitions are no longer needed once the output is encoded.
struct CollectionPlayback {
  CollectionId collection;
  AssetId sequence;
  std::vector<AssetId> assetDependencies;
  std::string title;
  std::shared_ptr<const PlaybackTimeline> timeline;
  std::vector<u8> midi;
  std::vector<u8> soundFont;
  std::vector<Diagnostic> diagnostics;

  [[nodiscard]] bool playable() const noexcept {
    return collection.valid() && sequence.valid() && !midi.empty() && !soundFont.empty();
  }
};

[[nodiscard]] Artifact exportSequenceMidi(const SessionSnapshot& snapshot, const SourceStore& sources, AssetId sequence,
                                          const SequenceRenderOptions& request);

[[nodiscard]] Artifact exportSoundBank(const SessionSnapshot& snapshot, const SourceStore& sources, AssetId soundBank,
                                       SynthExportFormat format, const ExportRequest& request);

[[nodiscard]] std::vector<Artifact> exportSamples(const SessionSnapshot& snapshot, const SourceStore& sources,
                                                  AssetId owner);

[[nodiscard]] CollectionPlayback prepareCollectionPlayback(const SessionSnapshot& snapshot, const SourceStore& sources,
                                                           CollectionId collection, const PlaybackRequest& request);

[[nodiscard]] std::vector<Artifact> exportCollection(const SessionSnapshot& snapshot, const SourceStore& sources,
                                                     CollectionId collection, const ExportRequest& request);

[[nodiscard]] std::vector<CollectionExport> exportAllCollections(const SessionSnapshot& snapshot,
                                                                 const SourceStore& sources,
                                                                 const ExportRequest& request);

}  // namespace vgmtrans::core
