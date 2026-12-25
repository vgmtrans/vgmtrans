/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file

 * GBA MusicPlayer2000 (Sappy)
 *
 * Special Thanks / Respects To:
 * GBAMusRiper (c) 2012 by Bregalad
 * http://www.romhacking.net/utilities/881/
 * http://www.romhacking.net/documents/%5B462%5Dsappy.txt
 */

#include "MP2kSeq.h"

#include "automation/SeqTrackAutomation.h"
#include "base/Types.h"
#include "MidiFile.h"
#include "MP2kFormat.h"

#include <algorithm>
#include <array>
#include <ranges>

#include <spdlog/fmt/fmt.h>

DECLARE_FORMAT(MP2k);

constexpr u8 kMp2kModTypeVibrato = 0;
constexpr u8 kMp2kModTypeTremolo = 1;
constexpr u8 kMp2kModTypePan = 2;
constexpr u32 kMidiTicksPerDriverTick = 2;

const char* mp2kModTypeName(u8 type) {
  switch (type) {
    case kMp2kModTypeVibrato:
      return "Vibrato";
    case kMp2kModTypeTremolo:
      return "Tremolo";
    case kMp2kModTypePan:
      return "Pan";
    default:
      return "Unknown";
  }
}

namespace {
// Native running status repeats the last command for data bytes. Only these commands take
// fixed-width operands that can be decoded again; others fall back to running notes.
bool runningStatusRepeatsCommand(u8 command, u8 operand, MP2kDriverVariant variant) {
  switch (command) {
    case 0xBD:  // Program
    case 0xC1:  // Pitch-bend range
    case 0xC2:  // LFO speed
    case 0xC3:  // LFO delay
    case 0xC5:  // Modulation type
    case 0xC8:  // Fine tuning
      return true;
    case 0xC9:  // Random pitch range (WarioWare: Twisted!)
      return variant == MP2kDriverVariant::NintendoRd1RandomPitch;
    case 0xCD:  // Extended command: only echo volume and length
      return operand == 0x08 || operand == 0x09;
    default:
      return false;
  }
}
}  // namespace

MP2kSeq::MP2kSeq(RawFile *file, u32 offset, std::string name, u8 defaultReverb,
                 MP2kDriverVariant variant)
    : VGMSeq(MP2kFormat::name, file, offset, 0, std::move(name)), m_defaultReverb(defaultReverb),
      m_variant(variant) {
  setAllowDiscontinuousTrackData(true);
  // MP2k multiplies track volume and note velocity directly into the PCM amplitude.
  setUseLinearAmplitudeScale(true);
  bLoadTickByTick = true;
}

bool MP2kSeq::parseHeader() {
  if (offset() + 2 > vgmFile()->endOffset()) {
    return false;
  }

  nNumTracks = readByte(offset());

  // if there are no tracks or there are more tracks than allowed
  // return an error; the sequence shall be deleted
  if (nNumTracks == 0 || nNumTracks > 24) {
    return false;
  }
  if (offset() + 8 + nNumTracks * 4 > vgmFile()->endOffset()) {
    return false;
  }

  VGMHeader *seqHdr = addHeader(offset(), 8 + nNumTracks * 4, "Sequence header");
  seqHdr->addChild(offset(), 1, "Number of tracks");
  seqHdr->addChild(offset() + 1, 1,
                   isNintendoRd1Driver(m_variant) ? "Header identifier" : "Block count");
  seqHdr->addChild(offset() + 2, 1, "Priority");
  seqHdr->addChild(offset() + 3, 1, "Reverb");
  // Bit 7 requests a global reverb change; otherwise retain the engine's initial setting.
  const u8 reverb = readByte(offset() + 3);
  setAlwaysWriteInitialReverb((reverb & 0x80) != 0 ? reverb & 0x7f : m_defaultReverb);

  u32 dwInstPtr = readWord(offset() + 4);
  if (dwInstPtr < kGbaRomBase || dwInstPtr - kGbaRomBase >= rawFile()->size()) {
    return false;
  }
  seqHdr->addPointer(offset() + 4, 4, dwInstPtr - kGbaRomBase, true, "Instrument pointer");
  for (u32 i = 0; i < nNumTracks; i++) {
    u32 dwTrackPtrOffset = offset() + 8 + i * 4;
    u32 dwTrackPtr = readWord(dwTrackPtrOffset);
    if (dwTrackPtr == 0) {
      seqHdr->addChild(dwTrackPtrOffset, 4, "Empty track slot");
    } else {
      if (dwTrackPtr < kGbaRomBase || dwTrackPtr - kGbaRomBase >= rawFile()->size()) {
        return false;
      }
      seqHdr->addPointer(dwTrackPtrOffset, 4, dwTrackPtr - kGbaRomBase, true, "Track pointer");
    }
  }

  setPPQN(0x30);

  return true;
}

bool MP2kSeq::parseTrackPointers(void) {
  // Add each tracks
  for (unsigned int i = 0; i < nNumTracks; i++) {
    u32 dwTrackPtrOffset = offset() + 8 + i * 4;
    u32 dwTrackPtr = readWord(dwTrackPtrOffset);
    if (dwTrackPtr == 0) {
      continue;
    }
    addTrack<MP2kTrack>(this, dwTrackPtr - kGbaRomBase);
  }

  // Make seq offset the first track offset
  for (SeqTrack *track : tracks()) {
    if (track->offset() < offset()) {
      if (length() != 0) {
        setLength(length() + ((offset() - track->offset())));
      }
      setOffset(track->offset());
    }
  }

  return true;
}

//  *********
//  MP2kTrack
//  *********

MP2kTrack::MP2kTrack(MP2kSeq *parentFile, u32 offset, u32 length)
    : SeqTrack(parentFile, offset, length) {
}

void MP2kTrack::resetVars() {
  SeqTrack::resetVars();
  state = State::Note;
  runningCommand = 0;
  curDuration = 0;
  current_vel = 0;
  driverVolume = 127;
  driverPan = 64;
  currentProgram = 0;
  emittedBank = 0;
  loopEndPositions.clear();
  activeNotes.clear();
  modType = kMp2kModTypeVibrato;
  vibratoLfo.reset();
  tremoloLfo.reset();
  constexpr u8 kDefaultLfoSpeed = 22;
  vibratoLfo.configure(0, kDefaultLfoSpeed, 0);
  tremoloLfo.configure(0, kDefaultLfoSpeed, 0);
}

void MP2kTrack::onTickEnd() {
  updateLfoFade();
}

bool MP2kTrack::readEvent() {
  static constexpr std::array<u8, 0x31> kLengthTable{
      0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C,
      0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1C,
      0x1E, 0x20, 0x24, 0x28, 0x2A, 0x2C, 0x30, 0x34, 0x36, 0x38, 0x3C, 0x40, 0x42,
      0x44, 0x48, 0x4C, 0x4E, 0x50, 0x54, 0x58, 0x5A, 0x5C, 0x60};
  u32 beginOffset = curOffset;
  u8 status_byte = readByte(curOffset++);
  bool bContinue = true;
  // Notes and commands from VOICE onward replace native running status; waits do not.
  if (status_byte >= 0xBD) {
    runningCommand = status_byte;
  }

  /* Status change event (note, vel (fade), vol, ...) */
  if (status_byte <= 0x7F) {
    handleStatusCommand(beginOffset, status_byte);
  } else if (status_byte >= 0x80 && status_byte <= 0xB0) { /* Rest event */
    addRest(beginOffset, curOffset - beginOffset,
            kLengthTable[status_byte - 0x80] * kMidiTicksPerDriverTick);
  } else if (status_byte >= 0xD0) { /* Note duration event */
    state = State::Note;
    curDuration = kLengthTable[status_byte - 0xCF] * kMidiTicksPerDriverTick;

    /* Assume key and velocity values if the next value is greater than 0x7F */
    if (readByte(curOffset) > 0x7F) {
      selectWaveTimbre(prevVel);
      beginNoteLfo();
      addNoteByDur(beginOffset, curOffset - beginOffset, prevKey, prevVel, curDuration,
                   "Duration Note State + Note On (prev key and vel)");
      rememberNote(prevKey, NoteGate::Finite);
    } else {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Duration Note State", "",
                      Type::ChangeState);
    }
  } else if (status_byte == 0xB1 || (status_byte == 0xB6 && isNintendoRd1Driver(driverVariant()))) {
    if (isNintendoRd1Driver(driverVariant())) {
      // R&D1 stops this track's voices for both end commands. B6 also notifies its player.
      constexpr u8 kAllSoundOff = 120;
      addControllerEventNoItem(kAllSoundOff, 0);
    }
    addEndOfTrack(beginOffset, curOffset - beginOffset);
    return false;
  } else if (status_byte == 0xB2) { /* Goto */
    u32 destOffset = getWord(curOffset) - kGbaRomBase;
    curOffset += 4;
    u32 length = curOffset - beginOffset;
    u32 dwEndTrackOffset = curOffset;

    curOffset = destOffset;
    if (!isOffsetUsed(destOffset) || loopEndPositions.size() != 0) {
      addGenericEvent(beginOffset, length, "Goto", "", Type::LoopForever);
    } else {
      bContinue = addLoopForever(beginOffset, length, "Goto");
    }

    // Add next end of track event
    if (readMode == READMODE_ADD_TO_UI) {
      if (dwEndTrackOffset < this->parentSeq->vgmFile()->endOffset()) {
        u8 nextCmdByte = readByte(dwEndTrackOffset);
        if (nextCmdByte == 0xB1) {
          addEndOfTrack(dwEndTrackOffset, 1);
        }
      }
    }
  } else if (status_byte > 0xB2 && status_byte <= 0xCF) { /* Special event */
    handleSpecialCommand(beginOffset, status_byte);
  }

  return bContinue;
}

void MP2kTrack::handleStatusCommand(u32 beginOffset, u8 status_byte) {
  if (runningStatusRepeatsCommand(runningCommand, status_byte, driverVariant())) {
    // Reuse the explicit command's fixed-width operand decoder.
    --curOffset;
    handleSpecialCommand(beginOffset, runningCommand);
    return;
  }
  switch (state) {
    case State::Note: {
      u32 duration = curDuration;
      /* Velocity update might be needed */
      if (readByte(curOffset) <= 0x7F) {
        current_vel = readByte(curOffset++);
        // The optional third byte extends this note's gate in driver ticks.
        if (seq().hasNoteGateExtension() &&
            readByte(curOffset) <= 0x7F) {
          duration += readByte(curOffset++) * kMidiTicksPerDriverTick;
        }
      }
      selectWaveTimbre(current_vel);
      beginNoteLfo();
      addNoteByDur(beginOffset, curOffset - beginOffset, status_byte, current_vel, duration);
      rememberNote(status_byte, NoteGate::Finite);
      break;
    }

    case State::Tie: {
      u32 duration = 0;
      /* Velocity update might be needed */
      if (readByte(curOffset) <= 0x7F) {
        current_vel = readByte(curOffset++);
        if (seq().hasNoteGateExtension() &&
            readByte(curOffset) <= 0x7F) {
          duration = readByte(curOffset++) * kMidiTicksPerDriverTick;
        }
      }
      selectWaveTimbre(current_vel);
      beginNoteLfo();
      if (duration == 0) {
        addNoteOn(beginOffset, curOffset - beginOffset, status_byte, current_vel, "Tie");
      } else {
        addNoteByDur(beginOffset, curOffset - beginOffset, status_byte, current_vel, duration,
                     "Tie with gate time");
      }
      rememberNote(status_byte, duration != 0 ? NoteGate::Finite : NoteGate::UntilTieEnd);
      break;
    }

    case State::TieEnd: {
      prevKey = status_byte;
      const bool isNewOffset = onEvent(beginOffset, curOffset - beginOffset);
      recordSeqEvent<NoteOffSeqEvent>(isNewOffset, getTime(), status_byte, beginOffset,
                                      curOffset - beginOffset, "End Tie");
      endTie(status_byte);
      break;
    }

    case State::Vol: {
      driverVolume = status_byte;
      addVol(beginOffset, curOffset - beginOffset, status_byte);
      break;
    }

    case State::Pan: {
      driverPan = status_byte;
      addPan(beginOffset, curOffset - beginOffset, status_byte);
      break;
    }

    case State::PitchBend: {
      addPitchBend(beginOffset, curOffset - beginOffset, static_cast<s16>(status_byte - 0x40) * 128);
      break;
    }

    case State::Modulation: {
      const u8 depth = status_byte;
      const auto desc = fmt::format("Depth: {}", depth);
      setModulationDepth(depth);
      switch (modType) {
        case kMp2kModTypeVibrato:
          addGenericEvent(beginOffset, curOffset - beginOffset, "Modulation Depth", desc,
                          Type::Modulation);
          break;
        case kMp2kModTypeTremolo:
          addGenericEvent(beginOffset, curOffset - beginOffset, "Tremolo Depth", desc,
                          Type::Tremelo);
          break;
        case kMp2kModTypePan:
          addGenericEvent(beginOffset, curOffset - beginOffset, "Pan LFO Depth", desc,
                          Type::PanLfo);
          break;
        default:
          addGenericEvent(beginOffset, curOffset - beginOffset, "Modulation Depth", desc,
                          Type::Modulation);
          break;
      }
      break;
    }

    default: {
      L_WARN("Illegal status {} {}", static_cast<u8>(state), status_byte);
      break;
    }
  }
}

void MP2kTrack::handleSpecialCommand(u32 beginOffset, u8 status_byte) {
  switch (status_byte) {
    // Branch
    case 0xB3: {
      u32 destOffset = getWord(curOffset);
      curOffset += 4;
      loopEndPositions.push_back(curOffset);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pattern Play", "", Type::Loop);
      curOffset = destOffset - kGbaRomBase;
      break;
    }

    // Branch Break
    case 0xB4: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pattern End", "", Type::Loop);
      if (loopEndPositions.size() != 0) {
        curOffset = loopEndPositions.back();
        loopEndPositions.pop_back();
      }
      break;
    }

    case 0xB9: {
      // Standard MEMACC operation 0 writes a byte to the player's shared memory.
      // Its operands are data even when their high bit is set.
      if (!isNintendoRd1Driver(driverVariant()) &&
          curOffset + 3 <= vgmFile()->endOffset() && readByte(curOffset) == 0) {
        curOffset++;
        const u8 address = readByte(curOffset++);
        const u8 value = readByte(curOffset++);
        const auto desc = fmt::format("Player memory offset: {:#04x}, value: {}", address, value);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Memory Write", desc,
                        Type::ChangeState);
      } else {
        addUnknown(beginOffset, curOffset - beginOffset);
      }
      break;
    }

    case 0xBA: {
      const u8 priority = readByte(curOffset++);
      const auto desc = fmt::format("Priority: {}", priority);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Priority", desc, Type::Priority);
      break;
    }

    case 0xBB: {
      constexpr double kMp2kTempoScale = 2.0 * (kGbaFrameRateHz / 60.0);
      double tempoBpm = static_cast<double>(readByte(curOffset++)) * kMp2kTempoScale;
      addTempoBPM(beginOffset, curOffset - beginOffset, tempoBpm);
      break;
    }

    case 0xBC: {
      const s8 keyShift = static_cast<s8>(readByte(curOffset++));
      addTranspose(beginOffset, curOffset - beginOffset, keyShift, "Key Shift");
      break;
    }

    case 0xBD: {
      u8 progNum = readByte(curOffset++);
      currentProgram = progNum;
      if (emittedBank != 0) {
        // Timbre variants exist only for wave programs; other programs live in bank 0.
        addBankSelectNoItem(0);
        emittedBank = 0;
      }
      addProgramChange(beginOffset, curOffset - beginOffset, progNum);
      break;
    }

    case 0xBE: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Volume State", "", Type::ChangeState);
      state = State::Vol;
      break;
    }

    // pan
    case 0xBF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pan State", "", Type::ChangeState);
      state = State::Pan;
      break;
    }

    // pitch bend
    case 0xC0: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pitch Bend State", "",
                      Type::ChangeState);
      state = State::PitchBend;
      break;
    }

    // pitch bend range
    case 0xC1: {
      const u8 semitones = readByte(curOffset++);
      addPitchBendRange(beginOffset, curOffset - beginOffset, static_cast<u16>(semitones) * 100);
      break;
    }

    // lfo speed
    case 0xC2: {
      const u8 speed = readByte(curOffset++);
      setLfoSpeed(speed);
      const auto desc = fmt::format("Speed: {}", speed);
      addGenericEvent(beginOffset, curOffset - beginOffset, "LFO Speed", desc, Type::Lfo);
      break;
    }

    // lfo delay
    case 0xC3: {
      const u8 delay = readByte(curOffset++);
      setLfoDelay(delay);
      const auto desc = fmt::format("Delay: {} clocks", delay);
      addGenericEvent(beginOffset, curOffset - beginOffset, "LFO Delay", desc, Type::Lfo);
      break;
    }

    // modulation depth
    case 0xC4: {
      const auto desc = fmt::format("Type: {}", mp2kModTypeName(modType));
      addGenericEvent(beginOffset, curOffset - beginOffset, "Modulation Depth State", desc,
                      Type::Modulation);
      state = State::Modulation;
      break;
    }

    // modulation type
    case 0xC5: {
      const u8 type = readByte(curOffset++);
      setModulationType(type);
      const auto desc = fmt::format("Type: {} ({})", mp2kModTypeName(type), type);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Modulation Type", desc,
                      Type::Modulation);
      break;
    }

    case 0xC8: {
      const s16 tune = static_cast<s16>(readByte(curOffset++)) - 0x40;
      const double cents = static_cast<double>(tune) * (100.0 / 64.0);
      addFineTuning(beginOffset, curOffset - beginOffset, cents, "Microtune");
      break;
    }

    case 0xC9: {
      if (driverVariant() == MP2kDriverVariant::NintendoRd1RandomPitch &&
          curOffset < vgmFile()->endOffset()) {
        // The operand is an unsigned byte; later data bytes repeat this command.
        const u8 amount = readByte(curOffset++);
        addRandomPitchRange(beginOffset, amount);
      } else {
        addUnknown(beginOffset, curOffset - beginOffset);
      }
      break;
    }

    // extend command
    case 0xCD: {
      // This command has a subcommand-byte and its arguments.
      // xIECV = 0x08;		//  imi.echo vol   ***lib
      // xIECL = 0x09;		//  imi.echo len   ***lib
      //
      // Probably, some games extend this command by their own code.

      const u32 endOffset = vgmFile()->endOffset();
      if (curOffset >= endOffset || endOffset - curOffset < 2) {
        curOffset = endOffset;
        addUnknown(beginOffset, curOffset - beginOffset);
        break;
      }
      const u8 subCommand = readByte(curOffset++);
      u8 subParam = readByte(curOffset);
      auto addEchoTextNoItem = [this](const std::string &name, const std::string &desc) {
        if (readMode == READMODE_CONVERT_TO_MIDI && !bWriteGenericEventAsTextEvent) {
          pMidiTrack->addText(fmt::format("{} - {}", name, desc));
        }
      };

      if (subCommand == 0x08) {
        curOffset++;
        constexpr const char* kEventName = "Pseudo Echo Volume";
        const auto desc = fmt::format("Raw value: {} ({:#04x})", static_cast<unsigned>(subParam),
                                      static_cast<unsigned>(subParam));
        addGenericEvent(beginOffset, curOffset - beginOffset, kEventName, desc, Type::Reverb);
        addEchoTextNoItem(kEventName, desc);
        // This is an envelope floor after release, not a send to the reverb effect.
      } else if (subCommand == 0x09) {
        curOffset++;
        constexpr const char* kEventName = "Pseudo Echo Length";
        const double seconds = static_cast<double>(subParam) / kGbaFrameRateHz;
        const auto desc = fmt::format("Raw value: {} ({:#04x}), length: {:.2f}s",
                                      static_cast<unsigned>(subParam),
                                      static_cast<unsigned>(subParam), seconds);
        addGenericEvent(beginOffset, curOffset - beginOffset, kEventName, desc, Type::Reverb);
        addEchoTextNoItem(kEventName, desc);
      } else {
        // Heuristic method
        while (curOffset < vgmFile()->endOffset() && subParam <= 127) {
          curOffset++;
          if (curOffset < vgmFile()->endOffset()) {
            subParam = readByte(curOffset);
          }
        }
        addGenericEvent(beginOffset, curOffset - beginOffset, "Extend Command", "", Type::Unknown);
      }
      break;
    }

    case 0xCE: {
      state = State::TieEnd;

      // yes, this seems to be how the actual driver code handles it.  Ex. Aria of Sorrow
      // (U): 0x80D91C0 - handle 0xCE event
      if (readByte(curOffset) > 0x7F) {
        endTie(prevKey);
        addGenericEvent(beginOffset, curOffset - beginOffset, "End Tie State + End Tie", "",
                        Type::Tie);
      } else
        addGenericEvent(beginOffset, curOffset - beginOffset, "End Tie State", "", Type::Tie);
      break;
    }

    case 0xCF: {
      state = State::Tie;
      if (readByte(curOffset) > 0x7F) {
        selectWaveTimbre(prevVel);
        beginNoteLfo();
        addNoteOnNoItem(prevKey, prevVel);
        rememberNote(prevKey, NoteGate::UntilTieEnd, TimelineEntry::None);
        addGenericEvent(beginOffset, curOffset - beginOffset,
                        "Tie State + Tie (with prev key and vel)", "", Type::Tie);
      } else
        addGenericEvent(beginOffset, curOffset - beginOffset, "Tie State", "", Type::Tie);
      break;
    }

    default: {
      addUnknown(beginOffset, curOffset - beginOffset);
      break;
    }
  }
}

void MP2kTrack::selectWaveTimbre(u8 velocity) {
  // A wave voice's timbre follows its NR32 output level, which depends on velocity, track volume
  // and pan at note-on. Switch to the matching variant bank only when the level changes.
  u8 bank = 0;
  if (seq().hasWaveTimbreVariants(currentProgram)) {
    const int goal = cgbEnvelopeGoal(driverVolume, driverPan, velocity);
    bank = static_cast<u8>(cgbWaveTimbreForLevel(goal));
  }
  if (bank == emittedBank) {
    return;
  }
  addBankSelectNoItem(bank);
  addProgramChangeNoItem(currentProgram, false);
  emittedBank = bank;
}

void MP2kTrack::addRandomPitchRange(u32 beginOffset, u8 amount) {
  // Decode the command without substituting its operand for a running note or controller.
  // Per-note random pitch is not yet represented in exported MIDI.
  const auto desc = fmt::format("Range parameter: {}", amount);
  addGenericEvent(beginOffset, curOffset - beginOffset, "Random Pitch Range", desc, Type::PitchBend);
}

void MP2kTrack::rememberNote(s8 key, NoteGate gate, TimelineEntry entry) {
  if (readMode != READMODE_CONVERT_TO_MIDI) {
    return;
  }
  const u32 now = pMidiTrack->getDelta();
  std::erase_if(activeNotes, [now](const auto& note) {
    return note.gateOff != nullptr && note.gateOff->absTime <= now;
  });
  const auto& timeline = parentSeq->timedEventIndex();
  auto index = SeqEventTimeIndex::kInvalidIndex;
  if (entry == TimelineEntry::LastEvent && timeline.size() != 0) {
    const auto last = timeline.size() - 1;
    const auto& event = timeline.event(last);
    if (event.startTick == getTime() &&
        event.event == findSeqEventAtOffset(m_lastEventOffset, m_lastEventLength)) {
      index = last;
    }
  }
  activeNotes.push_back({key, static_cast<s8>(key + cKeyCorrection + transpose), index,
                         gate == NoteGate::Finite ? pMidiTrack->previousDurNoteOffs().back() : nullptr});
}

void MP2kTrack::endTie(s8 key) {
  if (readMode == READMODE_CONVERT_TO_MIDI) {
    const u32 now = pMidiTrack->getDelta();
    auto newestFirst = activeNotes | std::views::reverse;
    const auto note = std::ranges::find_if(newestFirst, [key, now](const auto& active) {
      return active.key == key && (active.gateOff == nullptr || active.gateOff->absTime > now);
    });
    if (note != newestFirst.end()) {
      auto* gateOff = note->gateOff;
      const s8 midiKey = note->midiKey;
      if (note->timelineIndex != SeqEventTimeIndex::kInvalidIndex) {
        auto& event = parentSeq->timedEventIndex().event(note->timelineIndex);
        event.duration = std::max<u32>(1, getTime() - event.startTick);
        auto indices = m_activeNoteEventIndices.find(key);
        if (indices != m_activeNoteEventIndices.end()) {
          std::erase(indices->second, note->timelineIndex);
          if (indices->second.empty()) {
            m_activeNoteEventIndices.erase(indices);
          }
        }
      }
      activeNotes.erase(std::next(note).base());
      if (gateOff != nullptr) {
        // Release this voice now; its former deadline must not cut off a later retrigger.
        gateOff->absTime = now;
      } else {
        pMidiTrack->addNoteOff(channel, midiKey);
      }
    }
    return;
  }
  addNoteOffNoItem(key);
}

bool MP2kTrack::lfoOutputsEnabled() const {
  switch (modType) {
    case kMp2kModTypeVibrato:
      return vibratoLfo.rate() != 0 && vibratoLfo.depth() != 0;
    case kMp2kModTypeTremolo:
      return tremoloLfo.rate() != 0 && tremoloLfo.depth() != 0;
    default:
      return false;
  }
}

void MP2kTrack::clearLfoOutputs() {
  emitVibratoDepth(vibratoLfo, 0, true);
  emitTremoloDepth(tremoloLfo, 0, true);
}

void MP2kTrack::applyLfoDepth(bool force) {
  if (!lfoOutputsEnabled()) {
    clearLfoOutputs();
    return;
  }

  switch (modType) {
    case kMp2kModTypeVibrato:
      emitVibratoDepth(vibratoLfo, vibratoLfo.depth(), force);
      emitTremoloDepth(tremoloLfo, 0, true);
      break;
    case kMp2kModTypeTremolo:
      emitTremoloDepth(tremoloLfo, tremoloLfo.depth(), force);
      emitVibratoDepth(vibratoLfo, 0, true);
      break;
    default:
      clearLfoOutputs();
      break;
  }
}

void MP2kTrack::setLfoSpeed(u8 speed) {
  const u8 delay = vibratoLfo.delay();
  const u8 depth = vibratoLfo.depth();
  vibratoLfo.configure(delay, speed, depth);
  tremoloLfo.configure(delay, speed, depth);
  applyLfoDepth(true);
}

void MP2kTrack::setLfoDelay(u8 delay) {
  const u8 rate = vibratoLfo.rate();
  const u8 depth = vibratoLfo.depth();
  vibratoLfo.configure(delay, rate, depth);
  tremoloLfo.configure(delay, rate, depth);
}

void MP2kTrack::setModulationDepth(u8 depth) {
  const u8 delay = vibratoLfo.delay();
  const u8 rate = vibratoLfo.rate();
  vibratoLfo.configure(delay, rate, depth);
  tremoloLfo.configure(delay, rate, depth);
  applyLfoDepth(true);
}

void MP2kTrack::setModulationType(u8 type) {
  if (modType == type) {
    return;
  }
  clearLfoOutputs();
  vibratoLfo.clearReusableFade();
  tremoloLfo.clearReusableFade();
  modType = type;
  applyLfoDepth(true);
}

void MP2kTrack::beginNoteLfo() {
  if (!lfoOutputsEnabled()) {
    return;
  }
  if (modType == kMp2kModTypePan) {
    return;
  }

  const u8 delay = vibratoLfo.delay();
  if (delay == 0) {
    applyLfoDepth(false);
    return;
  }

  // Driver clocks use the same doubled MIDI-tick scale as waits and note durations.
  if (modType == kMp2kModTypeVibrato) {
    emitVibratoDepth(vibratoLfo, 0, false);
    vibratoLfo.setReusableFadeToConfiguredDepth(1);
    vibratoLfo.beginReusableFade(static_cast<u32>(delay) * kMidiTicksPerDriverTick, vibratoLfo.configuredDepth());
  } else if (modType == kMp2kModTypeTremolo) {
    emitTremoloDepth(tremoloLfo, 0, false);
    tremoloLfo.setReusableFadeToConfiguredDepth(1);
    tremoloLfo.beginReusableFade(static_cast<u32>(delay) * kMidiTicksPerDriverTick, tremoloLfo.configuredDepth());
  }
}

void MP2kTrack::updateLfoFade() {
  if (!lfoOutputsEnabled()) {
    return;
  }

  if (modType == kMp2kModTypeVibrato) {
    advanceVibratoDepthFade(vibratoLfo, 0, [](s32 depth) { return depth; });
  } else if (modType == kMp2kModTypeTremolo) {
    advanceTremoloDepthFade(tremoloLfo, 0, [](s32 depth) { return depth; });
  }
}
