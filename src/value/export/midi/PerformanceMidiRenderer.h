/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/export/midi/MidiModel.h"
#include "value/export/ResolvedPerformance.h"
#include "value/export/ExportTypes.h"

namespace vgmtrans::core {

struct SequenceModulationProfile;

struct MidiChannelAssignment {
  size_t port;
  u8 channel;
};

[[nodiscard]] MidiChannelAssignment midiChannelAssignment(size_t trackIndex, const MidiExportOptions& options);

[[nodiscard]] MidiSequence renderMidiSequence(
    const ResolvedPerformance& performance, MidiExportOptions options = {},
    ModulationConversionPolicy modulationConversion = ModulationConversionPolicy::SynthModulators,
    const SequenceModulationProfile* modulationProfile = nullptr);

}  // namespace vgmtrans::core
