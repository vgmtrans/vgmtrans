#include "SuzukiSnesSeq.h"

#include "base/Types.h"
#include "SuzukiSnesInstr.h"

#include "spdlog/fmt/fmt.h"

#include <algorithm>

DECLARE_FORMAT(SuzukiSnes);

static constexpr int MAX_TRACKS = 8;
static constexpr u16 SEQ_PPQN = 48;
static constexpr u8 NOTE_VELOCITY = 100;

//  *************
//  SuzukiSnesSeq
//  *************

const u8 SuzukiSnesSeq::NOTE_DUR_TABLE[13] = {
    0xc0, 0x90, 0x60, 0x48, 0x30, 0x24, 0x20, 0x18,
    0x10, 0x0c, 0x08, 0x06, 0x03
};

SuzukiSnesSeq::SuzukiSnesSeq(RawFile *file, SuzukiSnesVersion ver, u32 seqdataOffset, std::string name)
    : VGMSeq(SuzukiSnesFormat::name, file, seqdataOffset, 0, name),
      version(ver) {
  bLoadTickByTick = true;
  setAllowDiscontinuousTrackData(true);
  setUseLinearAmplitudeScale(true);

  useReverb();
  setAlwaysWriteInitialReverb(0);

  loadEventMap();
}

SuzukiSnesSeq::~SuzukiSnesSeq() {
}

void SuzukiSnesSeq::resetVars() {
  VGMSeq::resetVars();

  spcTempo = 0x81; // just in case
}

bool SuzukiSnesSeq::parseHeader() {
  setPPQN(SEQ_PPQN);

  VGMHeader *header = addHeader(offset(), 0);
  auto addDrumKitChildren = [this, header](u32 &curOffset) -> bool {
    while (true) {
      if (curOffset + 1 >= 0x10000) {
        return false;
      }

      u8 firstByte = readByte(curOffset);
      if (firstByte >= 0x80) {
        header->addChild(curOffset, 1, "Drum Kit End");
        curOffset++;
        break;
      }
      auto drum = header->addChild(curOffset, 5, "Drum Instrument");
      drum->addChild(curOffset++, 1, "Note Index");
      drum->addChild(curOffset++, 1, "Base Instrument");
      drum->addChild(curOffset++, 1, "Unity Key");
      drum->addChild(curOffset++, 1, "Volume");
      drum->addChild(curOffset++, 1, "Pan");
    }

    return true;
  };

  auto addTrackPointerChildren = [this, header](u32 curOffset) {
    for (int trackIndex = 0; trackIndex < MAX_TRACKS; trackIndex++) {
      u16 addrTrackStart = readShort(curOffset);

      if (addrTrackStart != 0) {
        auto trackName = fmt::format("Track Pointer {:d}", trackIndex + 1);
        header->addChild(curOffset, 2, trackName);

        addTrack<SuzukiSnesTrack>(this, addrTrackStart);
      }
      else {
        // example: Super Mario RPG - Where Am I Going?
        header->addChild(curOffset, 2, "NULL");
      }

      curOffset += 2;
    }
  };

  if (version == SUZUKISNES_SD3) {
    addTrackPointerChildren(offset());
    u32 curOffset = offset() + MAX_TRACKS * 2;
    if (!addDrumKitChildren(curOffset)) {
      return false;
    }
  }
  else {
    u32 curOffset = offset();
    if (!addDrumKitChildren(curOffset)) {
      return false;
    }
    addTrackPointerChildren(curOffset);
  }

  header->setGuessedLength();

  return true;        //successful
}

bool SuzukiSnesSeq::parseTrackPointers() {
  return true;
}

void SuzukiSnesSeq::loadEventMap() {
  for (unsigned int statusByte = 0x00; statusByte <= 0xc3; statusByte++) {
    EventMap[statusByte] = EVENT_NOTE;
  }

  EventMap[0xc4] = EVENT_OCTAVE_UP;
  EventMap[0xc5] = EVENT_OCTAVE_DOWN;
  EventMap[0xc6] = EVENT_OCTAVE;
  EventMap[0xc7] = EVENT_NOP;
  EventMap[0xc8] = EVENT_NOISE_FREQ;
  EventMap[0xc9] = EVENT_NOISE_ON;
  EventMap[0xca] = EVENT_NOISE_OFF;
  EventMap[0xcb] = EVENT_PITCH_MOD_ON;
  EventMap[0xcc] = EVENT_PITCH_MOD_OFF;
  EventMap[0xcd] = EVENT_JUMP_TO_SFX_LO;
  EventMap[0xce] = EVENT_JUMP_TO_SFX_HI;
  EventMap[0xcf] = EVENT_TUNING;
  EventMap[0xd0] = EVENT_END;
  EventMap[0xd1] = EVENT_TEMPO;
  if (version == SUZUKISNES_SD3) {
    EventMap[0xd2] = EVENT_LOOP_START; // duplicated
    EventMap[0xd3] = EVENT_LOOP_START; // duplicated
  }
  else {
    EventMap[0xd2] = EVENT_TIMER1_FREQ;
    EventMap[0xd3] = EVENT_TIMER1_FREQ_REL;
  }
  EventMap[0xd4] = EVENT_LOOP_START;
  EventMap[0xd5] = EVENT_LOOP_END;
  EventMap[0xd6] = EVENT_LOOP_BREAK;
  EventMap[0xd7] = EVENT_LOOP_POINT;
  EventMap[0xd8] = EVENT_ADSR_DEFAULT;
  EventMap[0xd9] = EVENT_ADSR_AR;
  EventMap[0xda] = EVENT_ADSR_DR;
  EventMap[0xdb] = EVENT_ADSR_SL;
  EventMap[0xdc] = EVENT_ADSR_SR;
  EventMap[0xdd] = EVENT_DURATION_RATE;
  EventMap[0xde] = EVENT_PROGCHANGE;
  EventMap[0xdf] = EVENT_NOISE_FREQ_REL;
  if (version == SUZUKISNES_SD3) {
    EventMap[0xe0] = EVENT_VOLUME;
  }
  else { // SUZUKISNES_BL, SUZUKISNES_SMR
    EventMap[0xe0] = EVENT_UNKNOWN1;
  }
  //EventMap[0xe1] = (SuzukiSnesSeqEventType)0;
  EventMap[0xe2] = EVENT_VOLUME;
  EventMap[0xe3] = EVENT_VOLUME_REL;
  EventMap[0xe4] = EVENT_VOLUME_FADE;
  EventMap[0xe5] = EVENT_PORTAMENTO;
  EventMap[0xe6] = EVENT_PORTAMENTO_TOGGLE;
  EventMap[0xe7] = EVENT_PAN;
  EventMap[0xe8] = EVENT_PAN_FADE;
  EventMap[0xe9] = EVENT_PAN_LFO_ON;
  EventMap[0xea] = EVENT_PAN_LFO_RESTART;
  EventMap[0xeb] = EVENT_PAN_LFO_OFF;
  EventMap[0xec] = EVENT_TRANSPOSE_ABS;
  EventMap[0xed] = EVENT_TRANSPOSE_REL;
  EventMap[0xee] = EVENT_PERC_ON;
  EventMap[0xef] = EVENT_PERC_OFF;
  EventMap[0xf0] = EVENT_VIBRATO_ON;
  EventMap[0xf1] = EVENT_VIBRATO_ON_WITH_DELAY;
  EventMap[0xf2] = EVENT_TEMPO_REL;
  EventMap[0xf3] = EVENT_VIBRATO_OFF;
  EventMap[0xf4] = EVENT_TREMOLO_ON;
  EventMap[0xf5] = EVENT_TREMOLO_ON_WITH_DELAY;
  if (version == SUZUKISNES_SD3) {
    EventMap[0xf6] = EVENT_OCTAVE_UP; // duplicated
  }
  else {
    EventMap[0xf6] = EVENT_UNKNOWN1;
  }
  EventMap[0xf7] = EVENT_TREMOLO_OFF;
  EventMap[0xf8] = EVENT_SLUR_ON;
  EventMap[0xf9] = EVENT_SLUR_OFF;
  EventMap[0xfa] = EVENT_ECHO_ON;
  EventMap[0xfb] = EVENT_ECHO_OFF;
  if (version == SUZUKISNES_SD3) {
    EventMap[0xfc] = EVENT_CALL_SFX_LO;
    EventMap[0xfd] = EVENT_CALL_SFX_HI;
    EventMap[0xfe] = EVENT_OCTAVE_UP; // duplicated
    EventMap[0xff] = EVENT_OCTAVE_UP; // duplicated
  }
  else if (version == SUZUKISNES_BL) {
    EventMap[0xfc] = EVENT_OCTAVE_UP; // duplicated
    EventMap[0xfd] = EVENT_OCTAVE_UP; // duplicated
    EventMap[0xfe] = EVENT_UNKNOWN0;
    EventMap[0xff] = EVENT_UNKNOWN0;
  }
  else if (version == SUZUKISNES_SMR) {
    EventMap[0xfc] = EVENT_UNKNOWN3;
    EventMap[0xfd] = EVENT_OCTAVE_UP; // duplicated
    EventMap[0xfe] = EVENT_UNKNOWN0;
    EventMap[0xff] = EVENT_OCTAVE_UP; // duplicated
  }
}

double SuzukiSnesSeq::getTempoInBPM(u8 tempo) {
  if (tempo != 0) {
    return (double) 60000000 / (125 * tempo * SEQ_PPQN);
  }
  else {
    return 1.0; // since tempo 0 cannot be expressed, this function returns a very small value.
  }
}

//  ***************
//  SuzukiSnesTrack
//  ***************

SuzukiSnesTrack::SuzukiSnesTrack(SuzukiSnesSeq *parentFile, u32 offset, u32 length)
    : SeqTrack(parentFile, offset, length) {
}

void SuzukiSnesTrack::resetVars() {
  SeqTrack::resetVars();

  octave = 6;
  spcVolume = 100;
  loopLevel = 0;
  infiniteLoopPoint = 0;
  percussion = false;
  nonPercussionProgram = 0;
  // Seiken Densetsu 3 starts with the rate off, the later drivers with 15.
  durationRate = static_cast<SuzukiSnesSeq*>(parentSeq)->version == SUZUKISNES_SD3 ? 0 : 15;
  slur = false;
  heldTicks = 0;
  resting = false;
}

// Ticks that a note, or the last tie of a note, sounds before the driver releases it.
u32 SuzukiSnesTrack::soundingTicks(u32 dur) const {
  if (dur <= 1) {
    return dur;
  }

  // The driver swaps the nibbles of the rate, multiplies, and keeps the high byte.
  u32 multiplier = ((durationRate << 4) | (durationRate >> 4)) & 0xff;
  if (static_cast<SuzukiSnesSeq*>(parentSeq)->version == SUZUKISNES_SD3) {
    // The counter starts at the length minus 1.
    u32 longest = dur - 1;
    return durationRate == 0 ? longest : std::min(longest * multiplier / 256 + 1, longest);
  }

  switch (durationRate) {
    case 0: return dur;
    case 15: return dur - 1;
    default: return std::min(dur * multiplier / 256 + 1, dur);
  }
}

// The driver looks ahead to the next note, so the last note of a slur is released as usual.
void SuzukiSnesTrack::releaseSlurredNote() {
  if (heldTicks != 0) {
    limitPrevDurNoteEnd(getTime() - heldTicks);
    heldTicks = 0;
  }
}

bool SuzukiSnesTrack::readEvent() {
  SuzukiSnesSeq *parentSeq = (SuzukiSnesSeq *) this->parentSeq;

  u32 beginOffset = curOffset;
  if (curOffset >= 0x10000) {
    return false;
  }

  u8 statusByte = readByte(curOffset++);
  bool bContinue = true;

  std::string desc;

  SuzukiSnesSeqEventType eventType = (SuzukiSnesSeqEventType) 0;
  std::map<u8, SuzukiSnesSeqEventType>::iterator pEventType = parentSeq->EventMap.find(statusByte);
  if (pEventType != parentSeq->EventMap.end()) {
    eventType = pEventType->second;
  }

  switch (eventType) {
    case EVENT_UNKNOWN0:
      desc = fmt::format("Event: 0x{:02X}", statusByte);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;

    case EVENT_UNKNOWN1: {
      u8 arg1 = readByte(curOffset++);
      desc = fmt::format("Event: 0x{:02X}  Arg1: {:d}", statusByte, arg1);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN2: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      desc = fmt::format("Event: 0x{:02X}  Arg1: {:d}  Arg2: {:d}", statusByte, arg1, arg2);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN3: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      u8 arg3 = readByte(curOffset++);
      desc = fmt::format("Event: 0x{:02X}  Arg1: {:d}  Arg2: {:d}  Arg3: {:d}",
                         statusByte, arg1, arg2, arg3);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN4: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      u8 arg3 = readByte(curOffset++);
      u8 arg4 = readByte(curOffset++);
      desc = fmt::format("Event: 0x{:02X}  Arg1: {:d}  Arg2: {:d}  Arg3: {:d}  Arg4: {:d}",
                         statusByte, arg1, arg2, arg3, arg4);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_NOTE: // 0x00..0xc3
    {
      u8 durIndex = statusByte / 14;
      u8 noteIndex = statusByte % 14;

      u32 dur;
      if (durIndex == 13) {
        dur = readByte(curOffset++);
        if (parentSeq->version == SUZUKISNES_SD3)
          dur++;
      }
      else {
        dur = SuzukiSnesSeq::NOTE_DUR_TABLE[durIndex];
      }

      u32 sounding = slur ? dur : soundingTicks(dur);

      if (noteIndex < 12) {
        u8 note = octave * 12 + noteIndex;

        if (percussion) {
          addNoteByDur(beginOffset, curOffset - beginOffset, noteIndex + SuzukiSnesDrumKitRgn::KEY_BIAS - transpose, NOTE_VELOCITY, sounding, "Percussion Note with Duration");
        } else {
          addNoteByDur(beginOffset, curOffset - beginOffset, note, NOTE_VELOCITY, sounding);
        }
        heldTicks = slur ? dur - soundingTicks(dur) : 0;
        resting = false;
        addTime(dur);
      }
      else if (noteIndex == 13) {
        // A tie after a rest is silent.
        if (!resting) {
          makePrevDurNoteEnd(getTime() + sounding);
          heldTicks = slur ? dur - soundingTicks(dur) : 0;
        }
        addTie(beginOffset, curOffset - beginOffset, resting ? 0 : sounding, "Tie", desc);
        addTime(dur);
      }
      else {
        releaseSlurredNote();
        resting = true;
        addRest(beginOffset, curOffset - beginOffset, dur);
      }

      break;
    }

    case EVENT_OCTAVE_UP: {
      addIncrementOctave(beginOffset, curOffset - beginOffset);
      break;
    }

    case EVENT_OCTAVE_DOWN: {
      addDecrementOctave(beginOffset, curOffset - beginOffset);
      break;
    }

    case EVENT_OCTAVE: {
      u8 newOctave = readByte(curOffset++);
      addSetOctave(beginOffset, curOffset - beginOffset, newOctave);
      break;
    }

    case EVENT_NOP: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "NOP", desc, Type::Nop);
      break;
    }

    case EVENT_NOISE_FREQ: {
      u8 newNCK = readByte(curOffset++) & 0x1f;
      desc = fmt::format("Noise Frequency (NCK): {:d}", newNCK);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Noise Frequency", desc, Type::Noise);
      break;
    }

    case EVENT_NOISE_ON: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Noise On", desc, Type::Noise);
      break;
    }

    case EVENT_NOISE_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Noise Off", desc, Type::Noise);
      break;
    }

    case EVENT_PITCH_MOD_ON: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pitch Modulation On", desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_PITCH_MOD_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pitch Modulation Off", desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_JUMP_TO_SFX_LO: {
      // TODO: EVENT_JUMP_TO_SFX_LO
      u8 sfxIndex = readByte(curOffset++);
      desc = fmt::format("SFX: {:d}", sfxIndex);
      addUnknown(beginOffset, curOffset - beginOffset, "Jump to SFX (LOWORD)", desc);
      bContinue = false;
      break;
    }

    case EVENT_JUMP_TO_SFX_HI: {
      // TODO: EVENT_JUMP_TO_SFX_HI
      u8 sfxIndex = readByte(curOffset++);
      desc = fmt::format("SFX: {:d}", sfxIndex);
      addUnknown(beginOffset, curOffset - beginOffset, "Jump to SFX (HIWORD)", desc);
      bContinue = false;
      break;
    }

    case EVENT_CALL_SFX_LO: {
      // TODO: EVENT_CALL_SFX_LO
      u8 sfxIndex = readByte(curOffset++);
      desc = fmt::format("SFX: {:d}", sfxIndex);
      addUnknown(beginOffset, curOffset - beginOffset, "Call SFX (LOWORD)", desc);
      bContinue = false;
      break;
    }

    case EVENT_CALL_SFX_HI: {
      // TODO: EVENT_CALL_SFX_HI
      u8 sfxIndex = readByte(curOffset++);
      desc = fmt::format("SFX: {:d}", sfxIndex);
      addUnknown(beginOffset, curOffset - beginOffset, "Call SFX (HIWORD)", desc);
      bContinue = false;
      break;
    }

    case EVENT_TUNING: {
      s8 newTuning = readByte(curOffset++);
      addFineTuning(beginOffset, curOffset - beginOffset, (newTuning / 16.0) * 100.0);
      break;
    }

    case EVENT_END: {
      // TODO: add "return from SFX" handler
      // The later drivers look for the next note at the loop point.
      if (parentSeq->version == SUZUKISNES_SD3 || (infiniteLoopPoint & 0xff00) == 0) {
        releaseSlurredNote();
      }
      if ((infiniteLoopPoint & 0xff00) != 0) {
        bContinue = addLoopForever(beginOffset, curOffset - beginOffset);
        curOffset = infiniteLoopPoint;
      }
      else {
        addEndOfTrack(beginOffset, curOffset - beginOffset);
        bContinue = false;
      }
      break;
    }

    case EVENT_TEMPO: {
      u8 newTempo = readByte(curOffset++);
      parentSeq->spcTempo = newTempo;
      addTempoBPM(beginOffset, curOffset - beginOffset, parentSeq->getTempoInBPM(parentSeq->spcTempo));
      break;
    }

    case EVENT_TEMPO_REL: {
      s8 delta = readByte(curOffset++);
      parentSeq->spcTempo += delta;
      addTempoBPM(beginOffset,
                  curOffset - beginOffset,
                  parentSeq->getTempoInBPM(parentSeq->spcTempo),
                  "Tempo (Relative)");
      break;
    }

    case EVENT_TIMER1_FREQ: {
      u8 newFreq = readByte(curOffset++);
      desc = fmt::format("Frequency: {}ms", 0.125 * newFreq);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Timer 1 Frequency",
                      desc, Type::Tempo);
      break;
    }

    case EVENT_TIMER1_FREQ_REL: {
      s8 delta = readByte(curOffset++);
      desc = fmt::format("Frequency Delta: {}ms", 0.125 * delta);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Timer 1 Frequency (Relative)",
                      desc, Type::ChangeState);
      break;
    }

    case EVENT_LOOP_START: {
      u8 count = readByte(curOffset++);
      int realLoopCount = (count == 0) ? 256 : count;

      desc = fmt::format("Loop Count: {:d}", realLoopCount);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Loop Start", desc, Type::RepeatStart);

      if (loopLevel >= SUZUKISNES_LOOP_LEVEL_MAX) {
        // stack overflow
        break;
      }

      loopStart[loopLevel] = curOffset;
      loopCount[loopLevel] = count - 1;
      loopOctave[loopLevel] = octave;
      loopLevel++;
      break;
    }

    case EVENT_LOOP_END: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Loop End", desc, Type::RepeatEnd);

      if (loopLevel == 0) {
        // stack overflow
        break;
      }

      if (loopCount[loopLevel - 1] == 0) {
        // repeat end
        loopLevel--;
      }
      else {
        // repeat again
        octave = loopOctave[loopLevel - 1];
        loopEnd[loopLevel - 1] = curOffset;
        curOffset = loopStart[loopLevel - 1];
        loopCount[loopLevel - 1]--;
      }

      break;
    }

    case EVENT_LOOP_BREAK: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Loop Break", desc, Type::RepeatEnd);

      if (loopLevel == 0) {
        // stack overflow
        break;
      }

      if (loopCount[loopLevel - 1] == 0) {
        // repeat end
        curOffset = loopEnd[loopLevel - 1];
        loopLevel--;
      }

      break;
    }

    case EVENT_LOOP_POINT: {
      infiniteLoopPoint = curOffset;
      addGenericEvent(beginOffset, curOffset - beginOffset, "Infinite Loop Point", desc,
                      Type::RepeatStart);
      break;
    }

    case EVENT_ADSR_DEFAULT: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Default ADSR", desc, Type::Adsr);
      break;
    }

      case EVENT_ADSR_AR: {
        u8 newAR = readByte(curOffset++) & 15;
        desc = fmt::format("AR: {:d}", newAR);
        addGenericEvent(beginOffset, curOffset - beginOffset, "ADSR Attack Rate", desc, Type::Adsr);
        break;
      }

      case EVENT_ADSR_DR: {
        u8 newDR = readByte(curOffset++) & 7;
        desc = fmt::format("DR: {:d}", newDR);
        addGenericEvent(beginOffset, curOffset - beginOffset, "ADSR Decay Rate", desc, Type::Adsr);
        break;
      }

      case EVENT_ADSR_SL: {
        u8 newSL = readByte(curOffset++) & 7;
        desc = fmt::format("SL: {:d}", newSL);
        addGenericEvent(beginOffset, curOffset - beginOffset, "ADSR Sustain Level", desc, Type::Adsr);
        break;
      }

      case EVENT_ADSR_SR: {
        u8 newSR = readByte(curOffset++) & 15;
        desc = fmt::format("SR: {:d}", newSR);
        addGenericEvent(beginOffset, curOffset - beginOffset, "ADSR Sustain Rate", desc, Type::Adsr);
        break;
      }

      case EVENT_DURATION_RATE: {
        durationRate = readByte(curOffset++);
        desc = fmt::format("Duration Rate: {:d}", durationRate);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Duration Rate", desc, Type::DurationNote);
        break;
      }

    case EVENT_PROGCHANGE: {
      u8 newProg = readByte(curOffset++);
      addProgramChange(beginOffset, curOffset - beginOffset, newProg);
      nonPercussionProgram = newProg;
      break;
    }

    case EVENT_NOISE_FREQ_REL: {
      s8 delta = readByte(curOffset++);
      desc = fmt::format("Noise Frequency (NCK) Delta: {:d}", delta);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Noise Frequency (Relative)", desc,
                      Type::Noise);
      break;
    }

    case EVENT_VOLUME: {
      u8 vol = readByte(curOffset++);
      spcVolume = vol & 0x7f;
      addVol(beginOffset, curOffset - beginOffset, spcVolume);
      break;
    }

    case EVENT_VOLUME_REL: {
      s8 delta = readByte(curOffset++);
      spcVolume = (spcVolume + delta) & 0x7f;
      addVol(beginOffset, curOffset - beginOffset, spcVolume, "Volume (Relative)");
      break;
    }

      case EVENT_VOLUME_FADE: {
        u8 fadeLength = readByte(curOffset++);
        u8 vol = readByte(curOffset++);
        desc = fmt::format("Fade Length: {:d}  Volume: {:d}", fadeLength, vol);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Volume Fade", desc, Type::VolumeSlide);
        break;
      }

      case EVENT_PORTAMENTO: {
        u8 arg1 = readByte(curOffset++);
        u8 arg2 = readByte(curOffset++);
        desc = fmt::format("Arg1: {:d}  Arg2: {:d}", arg1, arg2);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Portamento", desc, Type::Portamento);
        break;
      }

    case EVENT_PORTAMENTO_TOGGLE: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Portamento On/Off", desc, Type::Portamento);
      break;
    }

    case EVENT_PAN: {
      // For left pan, the engine will decrease right volume (linear), but will do nothing to left volume.
      // For right pan, the engine will do the opposite.
      // For center pan, it will not decrease any volumes.
      u8 pan = readByte(curOffset++);

      // TODO: correct midi pan value, apply volume scale
      addPan(beginOffset, curOffset - beginOffset, pan >> 1);
      break;
    }

      case EVENT_PAN_FADE: {
        u8 fadeLength = readByte(curOffset++);
        u8 pan = readByte(curOffset++);
        desc = fmt::format("Fade Length: {:d}  Pan: {:d}", fadeLength, pan >> 1);

        // TODO: correct midi pan value, apply volume scale, do pan slide
        addGenericEvent(beginOffset, curOffset - beginOffset, "Pan Fade", desc, Type::PanSlide);
        break;
      }

      case EVENT_PAN_LFO_ON: {
        u8 lfoDepth = readByte(curOffset++);
        u8 lfoRate = readByte(curOffset++);
        desc = fmt::format("Depth: {:d}  Rate: {:d}", lfoDepth, lfoRate);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Pan LFO", desc, Type::PanLfo);
        break;
    }

    case EVENT_PAN_LFO_RESTART: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pan LFO Restart", desc, Type::PanLfo);
      break;
    }

    case EVENT_PAN_LFO_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Pan LFO Off", desc, Type::PanLfo);
      break;
    }

    case EVENT_TRANSPOSE_ABS: {
      // TODO: fraction part of transpose?
      s8 newTranspose = readByte(curOffset++);
      s8 semitones = newTranspose / 4;
      addTranspose(beginOffset, curOffset - beginOffset, semitones);
      break;
    }

    case EVENT_TRANSPOSE_REL: {
      // TODO: fraction part of transpose?
      s8 newTranspose = readByte(curOffset++);
      s8 semitones = newTranspose / 4;
      addTranspose(beginOffset, curOffset - beginOffset, transpose + semitones, "Transpose (Relative)");
      break;
    }

    case EVENT_PERC_ON: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Percussion On", desc, Type::UseDrumKit);
      percussion = true;
      addProgramChangeNoItem(SuzukiSnesInstrSet::DRUMKIT_PROGRAM, true);
      break;
    }

    case EVENT_PERC_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Percussion Off", desc, Type::UseDrumKit);
      percussion = false;
      addProgramChangeNoItem(nonPercussionProgram, true);
      break;
    }

    case EVENT_VIBRATO_ON: {
      u8 lfoDepth = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      desc = fmt::format("Depth: {:d}  Rate: {:d}", lfoDepth, lfoRate);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Vibrato", desc, Type::Vibrato);
      break;
    }

    case EVENT_VIBRATO_ON_WITH_DELAY: {
      u8 lfoDepth = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      u8 lfoDelay = readByte(curOffset++);
      desc = fmt::format("Depth: {:d}  Rate: {:d}  Delay: {:d}", lfoDepth, lfoRate, lfoDelay);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Vibrato", desc, Type::Vibrato);
      break;
    }

    case EVENT_VIBRATO_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Vibrato Off", desc, Type::Vibrato);
      break;
    }

    case EVENT_TREMOLO_ON: {
      u8 lfoDepth = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      desc = fmt::format("Depth: {:d}  Rate: {:d}", lfoDepth, lfoRate);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Tremolo", desc, Type::Tremelo);
      break;
    }

    case EVENT_TREMOLO_ON_WITH_DELAY: {
      u8 lfoDepth = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      u8 lfoDelay = readByte(curOffset++);
      desc = fmt::format("Depth: {:d}  Rate: {:d}  Delay: {:d}", lfoDepth, lfoRate, lfoDelay);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Tremolo", desc, Type::Tremelo);
      break;
    }

    case EVENT_TREMOLO_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Tremolo Off", desc, Type::Tremelo);
      break;
    }

    case EVENT_SLUR_ON: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Slur On", desc, Type::Portamento);
      slur = true;
      break;
    }

    case EVENT_SLUR_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Slur Off", desc, Type::Portamento);
      slur = false;
      releaseSlurredNote();
      break;
    }

    case EVENT_ECHO_ON: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Echo On", desc, Type::Reverb);
      break;
    }

    case EVENT_ECHO_OFF: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "Echo Off", desc, Type::Reverb);
      break;
    }

    default: {
      auto descr = logEvent(statusByte);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", descr);
      bContinue = false;
      break;
    }
  }


  return bContinue;
}
