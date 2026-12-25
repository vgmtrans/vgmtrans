/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */
#pragma once

#include "automation/SeqMidiAutomation.h"
#include "MP2kDriver.h"
#include "base/Types.h"
#include "SeqEvent.h"
#include "SeqTrack.h"

#include <bitset>
#include "VGMSeq.h"

#include <string>
#include <vector>

class MP2kSeq final : public VGMSeq {
public:
  MP2kSeq(RawFile *file, u32 offset, std::string name = "MP2kSeq", u8 defaultReverb = 0,
          MP2kDriverVariant variant = MP2kDriverVariant::Standard);
  ~MP2kSeq() = default;

  bool parseHeader() override;
  bool parseTrackPointers() override;
  MP2kDriverVariant driverVariant() const noexcept { return m_variant; }
  bool hasNoteGateExtension() const noexcept {
    return m_variant != MP2kDriverVariant::NintendoRd1TwoByteNotes;
  }
  // Programs whose wave voices have per-level timbre variants (see MP2kInstrSet).
  void setWaveTimbrePrograms(const std::bitset<128>& programs) { m_waveTimbrePrograms = programs; }
  bool hasWaveTimbreVariants(u8 program) const { return m_waveTimbrePrograms.test(program & 0x7f); }

private:
  u8 m_defaultReverb{};
  MP2kDriverVariant m_variant{MP2kDriverVariant::Standard};
  std::bitset<128> m_waveTimbrePrograms;
};

class MP2kTrack final : public SeqTrack {
public:
  MP2kTrack(MP2kSeq *parentSeq, u32 offset = 0, u32 length = 0);

  bool readEvent() override;

protected:
  void resetVars() override;
  void onTickEnd() override;

private:
  enum class State : u8 {
    Note = 0,
    Tie = 1,
    TieEnd = 2,
    Vol = 3,
    Pan = 4,
    PitchBend = 5,
    Modulation = 6,
  };

  State state = State::Note;
  u8 runningCommand = 0;
  u32 curDuration = 0;
  u8 current_vel = 0;
  // Driver state that selects the wave channel's output level, and the bank last emitted for it.
  u8 driverVolume = 127;
  u8 driverPan = 64;
  u8 currentProgram = 0;
  u8 emittedBank = 0;
  void selectWaveTimbre(u8 velocity);

  struct ActiveNote {
    s8 key;
    s8 midiKey;
    SeqEventTimeIndex::Index timelineIndex;
    NoteEvent* gateOff;  // Null for an indefinite tie.
  };
  std::vector<ActiveNote> activeNotes;
  // How a remembered note ends: at its scheduled gate time, or only at a later tie end.
  enum class NoteGate : u8 { Finite, UntilTieEnd };
  // Whether the note's timeline entry is the event just recorded, so a tie end can trim it.
  enum class TimelineEntry : u8 { LastEvent, None };
  void rememberNote(s8 key, NoteGate gate, TimelineEntry entry = TimelineEntry::LastEvent);
  void endTie(s8 key);
  void addRandomPitchRange(u32 beginOffset, u8 amount);
  const MP2kSeq& seq() const { return *static_cast<const MP2kSeq*>(parentSeq); }
  MP2kDriverVariant driverVariant() const { return seq().driverVariant(); }
  void beginNoteLfo();
  void updateLfoFade();
  void setLfoSpeed(u8 speed);
  void setLfoDelay(u8 delay);
  void setModulationDepth(u8 depth);
  void setModulationType(u8 type);
  void applyLfoDepth(bool force);
  void clearLfoOutputs();
  bool lfoOutputsEnabled() const;

  std::vector<u32> loopEndPositions;
  void handleStatusCommand(u32 offset, u8 status);
  void handleSpecialCommand(u32 offset, u8 status);

  u8 modType = 0;
  SeqSynthLfoAutomation vibratoLfo;
  SeqSynthLfoAutomation tremoloLfo;
};
