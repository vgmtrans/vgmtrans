/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */
#pragma once

#include "base/Types.h"

#include <algorithm>

// GBA system clock divided by the cycles per video frame (~59.73 Hz). The driver runs once per frame.
inline constexpr double kGbaFrameRateHz = 16777216.0 / 280896.0;
inline constexpr u32 kGbaRomBase = 0x08000000;

enum class MP2kDriverVariant {
  Standard,
  Bon,
  NintendoRd1,
  NintendoRd1TwoByteNotes,
  NintendoRd1RandomPitch,
};

constexpr bool isNintendoRd1Driver(MP2kDriverVariant variant) noexcept {
  return variant == MP2kDriverVariant::NintendoRd1 ||
         variant == MP2kDriverVariant::NintendoRd1TwoByteNotes ||
         variant == MP2kDriverVariant::NintendoRd1RandomPitch;
}

// CGB (PSG) envelope goal, 0..15, that the standard driver gives a note at the given track volume
// (0..127), pan (0..127, centre 64) and velocity: TrkVolPitSet -> ChnVolSetAsm -> CgbModVol,
// without fades or tremolo. Verified against native captures.
constexpr int cgbEnvelopeGoal(int volume, int pan, int velocity) {
  const int x = (volume * 64) >> 5;  // volX is 64 while no fade is active
  const int y = std::clamp(2 * (pan - 64), -128, 127);
  const int volumeRight = ((y + 128) * x) >> 8;
  const int volumeLeft = ((127 - y) * x) >> 8;
  const int right = std::min(255, (volumeRight * (128 * velocity)) >> 14);
  const int left = std::min(255, (volumeLeft * (127 * velocity)) >> 14);
  return std::min(15, (right + left) >> 4);
}

// The wave channel's NR32 output levels. Below full level the hardware drops low bits of each
// 4-bit sample, so each level is also a coarser waveform. The value is the SoundFont bank that
// holds the matching timbre variant of a wave instrument.
enum class CgbWaveTimbre : u8 { Full = 0, ThreeQuarter = 1, Half = 2, Quarter = 3 };
inline constexpr int kCgbWaveTimbreCount = 4;

// The driver writes gCgb3Vol[level] to NR32: 2..5 -> 25%, 6..9 -> 50%, 10..13 -> 75%, 14..15 -> 100%.
// Levels 0 and 1 mute the channel; the quietest audible timbre is the closest match.
constexpr CgbWaveTimbre cgbWaveTimbreForLevel(int level) {
  if (level >= 14) {
    return CgbWaveTimbre::Full;
  }
  if (level >= 10) {
    return CgbWaveTimbre::ThreeQuarter;
  }
  if (level >= 6) {
    return CgbWaveTimbre::Half;
  }
  return CgbWaveTimbre::Quarter;
}
