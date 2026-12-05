/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/base/Types.h"
#include "value/export/midi/MidiModel.h"

#include <vector>

namespace vgmtrans::core {

// Round a performance tick to the division written to the MIDI file.
[[nodiscard]] u64 midiTick(Timebase timebase, u64 tick) noexcept;

// Writes the already-rendered MidiSequence as Standard MIDI File bytes. Driver
// interpretation should be finished before this function is called.
[[nodiscard]] std::vector<u8> encodeMidiFile(const MidiSequence& sequence);

}  // namespace vgmtrans::core
