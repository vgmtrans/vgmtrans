/*
* VGMTrans (c) 2002-2024
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */
#include "AkaoSnesSeq.h"

#include "AkaoSnesInstr.h"
#include "AkaoSnesModulation.h"
#include "base/Types.h"
#include "ScaleConversion.h"

#include <algorithm>
#include <cmath>

#include <spdlog/fmt/fmt.h>

DECLARE_FORMAT(AkaoSnes);

static constexpr u16 SEQ_PPQN = 48;
static constexpr int MAX_TRACKS = 8;
static constexpr u8 NOTE_VELOCITY = 100;

//  **********
//  AkaoSnesSeq
//  **********

AkaoSnesSeq::AkaoSnesSeq(RawFile *file,
                         AkaoSnesVersion ver,
                         AkaoSnesMinorVersion minorVer,
                         u32 seqdataOffset,
                         u32 addrAPURelocBase,
                         std::string name)
    : VGMSeq(AkaoSnesFormat::name, file, seqdataOffset, 0, std::move(name)),
      version(ver),
      minorVersion(minorVer),
      tempo(akao_snes::modulation::kDefaultTempo),
      addrAPURelocBase(addrAPURelocBase),
      addrROMRelocBase(addrAPURelocBase),
      addrSequenceEnd(0) {
  bLoadTickByTick = true;
  setAllowDiscontinuousTrackData(true);
  setUseLinearAmplitudeScale(true);

  useReverb();
  setAlwaysWriteInitialReverb(0);

  LoadEventMap();
}

AkaoSnesSeq::~AkaoSnesSeq() {}

void AkaoSnesSeq::resetVars() {
  VGMSeq::resetVars();
  tempo = akao_snes::modulation::kDefaultTempo;
}

bool AkaoSnesSeq::parseHeader() {
  setPPQN(SEQ_PPQN);

  VGMHeader *header = addHeader(offset(), 0);
  u32 curOffset = offset();
  if (version == AKAOSNES_V1 || version == AKAOSNES_V2) {
    // Earlier versions are not relocatable
    // All addresses are plain APU addresses
    addrROMRelocBase = addrAPURelocBase;
    addrSequenceEnd = romAddressToApuAddress(0);
  }
  else {
    // Later versions are relocatable
    if (version == AKAOSNES_V3) {
      header->addChild(curOffset, 2, "ROM Address Base");
      addrROMRelocBase = readShort(curOffset);
      if (minorVersion != AKAOSNES_V3_FFMQ) {
        curOffset += 2;
      }

      header->addChild(curOffset + MAX_TRACKS * 2, 2, "End Address");
      addrSequenceEnd = getShortAddress(curOffset + MAX_TRACKS * 2);
    }
    else if (version == AKAOSNES_V4) {
      header->addChild(curOffset, 2, "ROM Address Base");
      addrROMRelocBase = readShort(curOffset);
      curOffset += 2;

      header->addChild(curOffset, 2, "End Address");
      addrSequenceEnd = getShortAddress(curOffset);
      curOffset += 2;
    }

    // calculate sequence length
    if (addrSequenceEnd < offset()) {
      return false;
    }
    setLength(addrSequenceEnd - offset());
  }

  for (u8 trackIndex = 0; trackIndex < MAX_TRACKS; trackIndex++) {
    u16 addrTrackStart = getShortAddress(curOffset);
    if (addrTrackStart != addrSequenceEnd) {
      header->addChild(curOffset, 2, fmt::format("Track Pointer {}", trackIndex + 1));
    }
    else {
      header->addChild(curOffset, 2, "NULL");
    }
    curOffset += 2;
  }

  header->setGuessedLength();

  return true;
}


bool AkaoSnesSeq::parseTrackPointers(void) {
  u32 curOffset = offset();
  if (version == AKAOSNES_V3) {
    if (minorVersion != AKAOSNES_V3_FFMQ) {
      curOffset += 2;
    }
  }
  else if (version == AKAOSNES_V4) {
    curOffset += 4;
  }

  for (u8 trackIndex = 0; trackIndex < MAX_TRACKS; trackIndex++) {
    u16 addrTrackStart = getShortAddress(curOffset);
    if (addrTrackStart != addrSequenceEnd) {
      addTrack<AkaoSnesTrack>(this, addrTrackStart);
    }
    curOffset += 2;
  }

  return true;
}

void AkaoSnesSeq::LoadEventMap() {
  // opcode min/max
  switch (version) {
    case AKAOSNES_V1:
      STATUS_NOTE_MAX = 0xd1;
      STATUS_NOTEINDEX_REST = 12;
      STATUS_NOTEINDEX_TIE = 13;
      break;

    case AKAOSNES_V2:
      STATUS_NOTE_MAX = 0xd1;
      STATUS_NOTEINDEX_REST = 12;
      STATUS_NOTEINDEX_TIE = 13;
      break;

    case AKAOSNES_V3:
      STATUS_NOTE_MAX = 0xd1;
      STATUS_NOTEINDEX_TIE = 12;
      STATUS_NOTEINDEX_REST = 13;
      break;

    case AKAOSNES_V4:
      STATUS_NOTE_MAX = 0xc3;
      STATUS_NOTEINDEX_TIE = 12;
      STATUS_NOTEINDEX_REST = 13;
      break;

    default:
      break;
  }

  // duration table
  if (version == AKAOSNES_V1) {
    const u8 NOTE_DUR_TABLE_FF4[15] = {
        0xc0, 0x90, 0x60, 0x48, 0x40, 0x30, 0x24, 0x20, 0x18, 0x10, 0x0c, 0x08, 0x06, 0x04, 0x03
    };
    NOTE_DUR_TABLE.assign(std::begin(NOTE_DUR_TABLE_FF4), std::end(NOTE_DUR_TABLE_FF4));
  }
  else if (version == AKAOSNES_V2 || version == AKAOSNES_V3) {
    const u8 NOTE_DUR_TABLE_RS1[15] = {
        0xc0, 0x90, 0x60, 0x40, 0x48, 0x30, 0x20, 0x24, 0x18, 0x10, 0x0c, 0x08, 0x06, 0x04, 0x03
    };
    NOTE_DUR_TABLE.assign(std::begin(NOTE_DUR_TABLE_RS1), std::end(NOTE_DUR_TABLE_RS1));
  }
  else { // AKAOSNES_V4
    const u8 NOTE_DUR_TABLE_RS2[14] = {
        0xc0, 0x60, 0x40, 0x48, 0x30, 0x20, 0x24, 0x18, 0x10, 0x0c, 0x08, 0x06, 0x04, 0x03
    };
    NOTE_DUR_TABLE.assign(std::begin(NOTE_DUR_TABLE_RS2), std::end(NOTE_DUR_TABLE_RS2));
  }

  // timer 0 frequency
  if (version == AKAOSNES_V4) {
    if (minorVersion == AKAOSNES_V4_RS2 || minorVersion == AKAOSNES_V4_LAL) {
      TIMER0_FREQUENCY = 0x24;
    }
    else if (minorVersion == AKAOSNES_V4_FM || minorVersion == AKAOSNES_V4_CT) {
      TIMER0_FREQUENCY = 0x2a;
    }
    else {
      TIMER0_FREQUENCY = 0x27;
    }
  }
  else { // AKAOSNES_V1, AKAOSNES_V2, AKAOSNES_V3
    TIMER0_FREQUENCY = 0x24;
  }

  // pan bitdepth
  if (version == AKAOSNES_V1 || version == AKAOSNES_V3) {
    PAN_8BIT = true;
  }
  else if (version == AKAOSNES_V2) {
    PAN_8BIT = false;
  }
  else { // AKAOSNES_V4
    if (minorVersion == AKAOSNES_V4_RS2 || minorVersion == AKAOSNES_V4_LAL) {
      PAN_8BIT = true;
    }
    else {
      PAN_8BIT = false;
    }
  }

  for (u8 statusByte = 0x00; statusByte <= STATUS_NOTE_MAX; statusByte++) {
    EventMap[statusByte] = EVENT_NOTE;
  }

  if (version == AKAOSNES_V1) {
    EventMap[0xd2] = EVENT_TEMPO_FADE;
    EventMap[0xd3] = EVENT_NOP1;
    EventMap[0xd4] = EVENT_ECHO_VOLUME;
    EventMap[0xd5] = EVENT_ECHO_FEEDBACK_FIR;
    EventMap[0xd6] = EVENT_PITCH_ENVELOPE_ON;
    EventMap[0xd7] = EVENT_TREMOLO_ON;
    EventMap[0xd8] = EVENT_VIBRATO_ON;
    EventMap[0xd9] = EVENT_PAN_LFO_ON_WITH_DELAY;
    EventMap[0xda] = EVENT_OCTAVE;
    EventMap[0xdb] = EVENT_PROGCHANGE;
    EventMap[0xdc] = EVENT_VOLUME_ENVELOPE;
    EventMap[0xdd] = EVENT_GAIN_RELEASE;
    EventMap[0xde] = EVENT_DURATION_RATE;
    EventMap[0xdf] = EVENT_NOISE_FREQ;
    EventMap[0xe0] = EVENT_LOOP_START;
    EventMap[0xe1] = EVENT_OCTAVE_UP;
    EventMap[0xe2] = EVENT_OCTAVE_DOWN;
    EventMap[0xe3] = EVENT_NOP;
    EventMap[0xe4] = EVENT_NOP;
    EventMap[0xe5] = EVENT_NOP;
    EventMap[0xe6] = EVENT_PITCH_ENVELOPE_OFF;
    EventMap[0xe7] = EVENT_TREMOLO_OFF;
    EventMap[0xe8] = EVENT_VIBRATO_OFF;
    EventMap[0xe9] = EVENT_PAN_LFO_OFF;
    EventMap[0xea] = EVENT_ECHO_ON;
    EventMap[0xeb] = EVENT_ECHO_OFF;
    EventMap[0xec] = EVENT_NOISE_ON;
    EventMap[0xed] = EVENT_NOISE_OFF;
    EventMap[0xee] = EVENT_PITCHMOD_ON;
    EventMap[0xef] = EVENT_PITCHMOD_OFF;
    EventMap[0xf0] = EVENT_LOOP_END;
    EventMap[0xf1] = EVENT_END;
    EventMap[0xf2] = EVENT_VOLUME_FADE;
    EventMap[0xf3] = EVENT_PAN_FADE;
    EventMap[0xf4] = EVENT_GOTO;
    EventMap[0xf5] = EVENT_LOOP_BREAK;
    EventMap[0xf6] = EVENT_UNKNOWN0; // cpu-controlled jump?
    EventMap[0xf7] = EVENT_END; // duplicated
    EventMap[0xf8] = EVENT_END; // duplicated
    EventMap[0xf9] = EVENT_END; // duplicated
    EventMap[0xfa] = EVENT_END; // duplicated
    EventMap[0xfb] = EVENT_END; // duplicated
    EventMap[0xfc] = EVENT_END; // duplicated
    EventMap[0xfd] = EVENT_END; // duplicated
    EventMap[0xfe] = EVENT_END; // duplicated
    EventMap[0xff] = EVENT_END; // duplicated
  }
  else if (version == AKAOSNES_V2) {
    EventMap[0xd2] = EVENT_TEMPO;
    EventMap[0xd3] = EVENT_TEMPO_FADE;
    EventMap[0xd4] = EVENT_VOLUME;
    EventMap[0xd5] = EVENT_VOLUME_FADE;
    EventMap[0xd6] = EVENT_PAN;
    EventMap[0xd7] = EVENT_PAN_FADE;
    EventMap[0xd8] = EVENT_ECHO_VOLUME;
    EventMap[0xd9] = EVENT_ECHO_VOLUME_FADE;
    EventMap[0xda] = EVENT_TRANSPOSE_ABS;
    EventMap[0xdb] = EVENT_PITCH_ENVELOPE_ON;
    EventMap[0xdc] = EVENT_PITCH_ENVELOPE_OFF;
    EventMap[0xdd] = EVENT_VIBRATO_ON;
    EventMap[0xde] = EVENT_VIBRATO_OFF;
    EventMap[0xdf] = EVENT_TREMOLO_ON;
    EventMap[0xe0] = EVENT_TREMOLO_OFF;
    EventMap[0xe1] = EVENT_NOISE_FREQ;
    EventMap[0xe2] = EVENT_NOISE_ON;
    EventMap[0xe3] = EVENT_NOISE_OFF;
    EventMap[0xe4] = EVENT_PITCHMOD_ON;
    EventMap[0xe5] = EVENT_PITCHMOD_OFF;
    EventMap[0xe6] = EVENT_ECHO_FEEDBACK_FIR;
    EventMap[0xe7] = EVENT_ECHO_ON;
    EventMap[0xe8] = EVENT_ECHO_OFF;
    EventMap[0xe9] = EVENT_PAN_LFO_ON;
    EventMap[0xea] = EVENT_PAN_LFO_OFF;
    EventMap[0xeb] = EVENT_OCTAVE;
    EventMap[0xec] = EVENT_OCTAVE_UP;
    EventMap[0xed] = EVENT_OCTAVE_DOWN;
    EventMap[0xee] = EVENT_LOOP_START;
    EventMap[0xef] = EVENT_LOOP_END;
    EventMap[0xf0] = EVENT_LOOP_BREAK;
    EventMap[0xf1] = EVENT_GOTO;
    EventMap[0xf2] = EVENT_SLUR_ON;
    EventMap[0xf3] = EVENT_PROGCHANGE;
    EventMap[0xf4] = EVENT_VOLUME_ENVELOPE;
    EventMap[0xf5] = EVENT_SLUR_OFF;
    EventMap[0xf6] = EVENT_UNKNOWN2; // cpu-controlled jump?
    EventMap[0xf7] = EVENT_TUNING;
    EventMap[0xf8] = EVENT_END; // duplicated
    EventMap[0xf9] = EVENT_END; // duplicated
    EventMap[0xfa] = EVENT_END; // duplicated
    EventMap[0xfb] = EVENT_END; // duplicated
    EventMap[0xfc] = EVENT_END; // duplicated
    EventMap[0xfd] = EVENT_END; // duplicated
    EventMap[0xfe] = EVENT_END; // duplicated
    EventMap[0xff] = EVENT_END; // duplicated
  }
  else if (version == AKAOSNES_V3) {
    // V3-V4 common
    EventMap[0xd2] = EVENT_VOLUME;
    EventMap[0xd3] = EVENT_VOLUME_FADE;
    EventMap[0xd4] = EVENT_PAN;
    EventMap[0xd5] = EVENT_PAN_FADE;
    EventMap[0xd6] = EVENT_PITCH_SLIDE;
    EventMap[0xd7] = EVENT_VIBRATO_ON;
    EventMap[0xd8] = EVENT_VIBRATO_OFF;
    EventMap[0xd9] = EVENT_TREMOLO_ON;
    EventMap[0xda] = EVENT_TREMOLO_OFF;
    EventMap[0xdb] = EVENT_PAN_LFO_ON;
    EventMap[0xdc] = EVENT_PAN_LFO_OFF;
    EventMap[0xdd] = EVENT_NOISE_FREQ;
    EventMap[0xde] = EVENT_NOISE_ON;
    EventMap[0xdf] = EVENT_NOISE_OFF;
    EventMap[0xe0] = EVENT_PITCHMOD_ON;
    EventMap[0xe1] = EVENT_PITCHMOD_OFF;
    EventMap[0xe2] = EVENT_ECHO_ON;
    EventMap[0xe3] = EVENT_ECHO_OFF;
    EventMap[0xe4] = EVENT_OCTAVE;
    EventMap[0xe5] = EVENT_OCTAVE_UP;
    EventMap[0xe6] = EVENT_OCTAVE_DOWN;
    EventMap[0xe7] = EVENT_TRANSPOSE_ABS;
    EventMap[0xe8] = EVENT_TRANSPOSE_REL;
    EventMap[0xe9] = EVENT_TUNING;
    EventMap[0xea] = EVENT_PROGCHANGE;
    EventMap[0xeb] = EVENT_ADSR_AR;
    EventMap[0xec] = EVENT_ADSR_DR;
    EventMap[0xed] = EVENT_ADSR_SL;
    EventMap[0xee] = EVENT_ADSR_SR;
    EventMap[0xef] = EVENT_ADSR_DEFAULT;
    EventMap[0xf0] = EVENT_LOOP_START;
    EventMap[0xf1] = EVENT_LOOP_END;

    // V3 common
    EventMap[0xf2] = EVENT_END;
    EventMap[0xf3] = EVENT_TEMPO;
    EventMap[0xf4] = EVENT_TEMPO_FADE;
    EventMap[0xf5] = EVENT_ECHO_VOLUME; // No Operation in Seiken Densetsu 2
    EventMap[0xf6] = EVENT_ECHO_VOLUME_FADE; // No Operation in Seiken Densetsu 2
    EventMap[0xf7] = EVENT_ECHO_FEEDBACK_FIR; // No Operation in Seiken Densetsu 2
    EventMap[0xf8] = EVENT_MASTER_VOLUME;
    EventMap[0xf9] = EVENT_LOOP_BREAK;
    EventMap[0xfa] = EVENT_GOTO;
    EventMap[0xfb] = EVENT_CPU_CONTROLED_JUMP;

    // game-specific mappings
    if (minorVersion == AKAOSNES_V3_SD2) {
      EventMap[0xfc] = EVENT_LOOP_RESTART;
      EventMap[0xfd] = EVENT_IGNORE_MASTER_VOLUME_BY_PROGNUM;
      EventMap[0xfe] = EVENT_END;
      EventMap[0xff] = EVENT_END;
    }
    else {
      EventMap[0xfc] = EVENT_END;
      EventMap[0xfd] = EVENT_END;
      EventMap[0xfe] = EVENT_END;
      EventMap[0xff] = EVENT_END;
    }
  }
  else if (version == AKAOSNES_V4) {
    // V3-V4 common
    EventMap[0xc4] = EVENT_VOLUME;
    EventMap[0xc5] = EVENT_VOLUME_FADE;
    EventMap[0xc6] = EVENT_PAN;
    EventMap[0xc7] = EVENT_PAN_FADE;
    EventMap[0xc8] = EVENT_PITCH_SLIDE;
    EventMap[0xc9] = EVENT_VIBRATO_ON;
    EventMap[0xca] = EVENT_VIBRATO_OFF;
    EventMap[0xcb] = EVENT_TREMOLO_ON;
    EventMap[0xcc] = EVENT_TREMOLO_OFF;
    EventMap[0xcd] = EVENT_PAN_LFO_ON;
    EventMap[0xce] = EVENT_PAN_LFO_OFF;
    EventMap[0xcf] = EVENT_NOISE_FREQ;
    EventMap[0xd0] = EVENT_NOISE_ON;
    EventMap[0xd1] = EVENT_NOISE_OFF;
    EventMap[0xd2] = EVENT_PITCHMOD_ON;
    EventMap[0xd3] = EVENT_PITCHMOD_OFF;
    EventMap[0xd4] = EVENT_ECHO_ON;
    EventMap[0xd5] = EVENT_ECHO_OFF;
    EventMap[0xd6] = EVENT_OCTAVE;
    EventMap[0xd7] = EVENT_OCTAVE_UP;
    EventMap[0xd8] = EVENT_OCTAVE_DOWN;
    EventMap[0xd9] = EVENT_TRANSPOSE_ABS;
    EventMap[0xda] = EVENT_TRANSPOSE_REL;
    EventMap[0xdb] = EVENT_TUNING;
    EventMap[0xdc] = EVENT_PROGCHANGE;
    EventMap[0xdd] = EVENT_ADSR_AR;
    EventMap[0xde] = EVENT_ADSR_DR;
    EventMap[0xdf] = EVENT_ADSR_SL;
    EventMap[0xe0] = EVENT_ADSR_SR;
    EventMap[0xe1] = EVENT_ADSR_DEFAULT;
    EventMap[0xe2] = EVENT_LOOP_START;
    EventMap[0xe3] = EVENT_LOOP_END;

    // V4 common
    EventMap[0xe4] = EVENT_SLUR_ON;
    EventMap[0xe5] = EVENT_SLUR_OFF;
    EventMap[0xe6] = EVENT_LEGATO_ON;
    EventMap[0xe7] = EVENT_LEGATO_OFF;
    EventMap[0xe8] = EVENT_ONETIME_DURATION;
    EventMap[0xe9] = EVENT_JUMP_TO_SFX_LO;
    EventMap[0xea] = EVENT_JUMP_TO_SFX_HI;
    EventMap[0xeb] = EVENT_END; // exception: Gun Hazard
    EventMap[0xec] = EVENT_END; // duplicated
    EventMap[0xed] = EVENT_END; // duplicated
    EventMap[0xee] = EVENT_END; // duplicated
    EventMap[0xef] = EVENT_END; // duplicated
    EventMap[0xf0] = EVENT_TEMPO;
    EventMap[0xf1] = EVENT_TEMPO_FADE;
    EventMap[0xf2] = EVENT_ECHO_VOLUME;
    EventMap[0xf3] = EVENT_ECHO_VOLUME_FADE;

    // game-specific mappings
    if (minorVersion == AKAOSNES_V4_RS2) {
      EventMap[0xf4] = EVENT_ECHO_FEEDBACK_FIR;
      EventMap[0xf5] = EVENT_MASTER_VOLUME;
      EventMap[0xf6] = EVENT_LOOP_BREAK;
      EventMap[0xf7] = EVENT_GOTO;
      EventMap[0xf8] = EVENT_INC_CPU_SHARED_COUNTER;
      EventMap[0xf9] = EVENT_ZERO_CPU_SHARED_COUNTER;
      EventMap[0xfa] = EVENT_IGNORE_MASTER_VOLUME_BROKEN;
      EventMap[0xfb] = EVENT_END; // duplicated
      EventMap[0xfc] = EVENT_END; // duplicated
      EventMap[0xfd] = EVENT_END; // duplicated
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_LAL) {
      EventMap[0xf4] = EVENT_ECHO_FEEDBACK_FIR;
      EventMap[0xf5] = EVENT_MASTER_VOLUME;
      EventMap[0xf6] = EVENT_LOOP_BREAK;
      EventMap[0xf7] = EVENT_GOTO;
      EventMap[0xf8] = EVENT_INC_CPU_SHARED_COUNTER;
      EventMap[0xf9] = EVENT_ZERO_CPU_SHARED_COUNTER;
      EventMap[0xfa] = EVENT_IGNORE_MASTER_VOLUME;
      EventMap[0xfb] = EVENT_CPU_CONTROLED_JUMP;
      EventMap[0xfc] = EVENT_END; // duplicated
      EventMap[0xfd] = EVENT_END; // duplicated
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_FF6) {
      EventMap[0xf4] = EVENT_MASTER_VOLUME;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK_FADE;
      EventMap[0xf8] = EVENT_ECHO_FIR_FADE;
      EventMap[0xf9] = EVENT_INC_CPU_SHARED_COUNTER;
      EventMap[0xfa] = EVENT_ZERO_CPU_SHARED_COUNTER;
      EventMap[0xfb] = EVENT_IGNORE_MASTER_VOLUME;
      EventMap[0xfc] = EVENT_CPU_CONTROLED_JUMP;
      EventMap[0xfd] = EVENT_END; // duplicated
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_FM) {
      EventMap[0xf4] = EVENT_MASTER_VOLUME;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK_FADE;
      EventMap[0xf8] = EVENT_ECHO_FIR_FADE;
      EventMap[0xf9] = EVENT_UNKNOWN1;
      EventMap[0xfa] = EVENT_CPU_CONTROLED_JUMP_V2;
      EventMap[0xfb] = EVENT_PERC_ON;
      EventMap[0xfc] = EVENT_PERC_OFF;
      EventMap[0xfd] = EVENT_VOLUME_ALT;
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_CT) {
      EventMap[0xf4] = EVENT_MASTER_VOLUME;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK_FADE;
      EventMap[0xf8] = EVENT_ECHO_FIR_FADE;
      EventMap[0xf9] = EVENT_CPU_CONTROLED_SET_VALUE;
      EventMap[0xfa] = EVENT_CPU_CONTROLED_JUMP_V2;
      EventMap[0xfb] = EVENT_PERC_ON;
      EventMap[0xfc] = EVENT_PERC_OFF;
      EventMap[0xfd] = EVENT_VOLUME_ALT;
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_RS3) {
      EventMap[0xf4] = EVENT_VOLUME_ALT;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK;
      EventMap[0xf8] = EVENT_ECHO_FIR;
      EventMap[0xf9] = EVENT_CPU_CONTROLED_SET_VALUE;
      EventMap[0xfa] = EVENT_CPU_CONTROLED_JUMP_V2;
      EventMap[0xfb] = EVENT_PERC_ON;
      EventMap[0xfc] = EVENT_PERC_OFF;
      EventMap[0xfd] = EVENT_PLAY_SFX;
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_GH) {
      EventMap[0xeb] = EVENT_UNKNOWN1;
      EventMap[0xec] = EVENT_END;

      EventMap[0xf4] = EVENT_VOLUME_ALT;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK;
      EventMap[0xf8] = EVENT_ECHO_FIR;
      EventMap[0xf9] = EVENT_CPU_CONTROLED_SET_VALUE;
      EventMap[0xfa] = EVENT_CPU_CONTROLED_JUMP_V2;
      EventMap[0xfb] = EVENT_PERC_ON;
      EventMap[0xfc] = EVENT_PERC_OFF;
      EventMap[0xfd] = EVENT_END; // duplicated
      EventMap[0xfe] = EVENT_END; // duplicated
      EventMap[0xff] = EVENT_END; // duplicated
    }
    else if (minorVersion == AKAOSNES_V4_BSGAME) {
      EventMap[0xf4] = EVENT_VOLUME_ALT;
      EventMap[0xf5] = EVENT_LOOP_BREAK;
      EventMap[0xf6] = EVENT_GOTO;
      EventMap[0xf7] = EVENT_ECHO_FEEDBACK;
      EventMap[0xf8] = EVENT_ECHO_FIR;
      EventMap[0xf9] = EVENT_CPU_CONTROLED_SET_VALUE;
      EventMap[0xfa] = EVENT_CPU_CONTROLED_JUMP_V2;
      EventMap[0xfb] = EVENT_PERC_ON;
      EventMap[0xfc] = EVENT_PERC_OFF;
      EventMap[0xfd] = EVENT_UNKNOWN1;
      EventMap[0xfe] = EVENT_UNKNOWN0;
      EventMap[0xff] = EVENT_END; // duplicated
    }
  }
}

double AkaoSnesSeq::getTempoInBPM(u8 tempoValue) const {
  if (tempoValue != 0 && TIMER0_FREQUENCY != 0) {
    return 60000000.0 / (SEQ_PPQN * (125 * TIMER0_FREQUENCY)) * (tempoValue / 256.0);
  }
  else {
    // since tempo 0 cannot be expressed, this function returns a very small value.
    return 1.0;
  }
}

u16 AkaoSnesSeq::romAddressToApuAddress(u16 romAddress) const {
  return (romAddress - addrROMRelocBase) + addrAPURelocBase;
}

u16 AkaoSnesSeq::getShortAddress(u32 offset) const {
  return romAddressToApuAddress(readShort(offset));
}

//  ************
//  AkaoSnesTrack
//  ************

AkaoSnesTrack::AkaoSnesTrack(AkaoSnesSeq *parentFile, u32 offset, u32 length)
    : SeqTrack(parentFile, offset, length) {
  AkaoSnesTrack::resetVars();
  bDetermineTrackLengthEventByEvent = true;
  bWriteGenericEventAsTextEvent = false;
}

void AkaoSnesTrack::resetVars() {
  SeqTrack::resetVars();

  octave = 6;
  onetimeDuration = 0;
  durationRate = 0;
  tiedLength = 0;
  heldLength = 0;
  tieBroken = false;
  loopLevel = 0;
  slur = false;
  legato = false;
  slurStart = 0;
  legatoStart = 0;
  percussion = false;
  nonPercussionProgram = 0;
  jumpActivatedByMainCpu = true; // it should be false in the actual driver, but for convenience

  ignoreMasterVolumeProgNum = 0xff;
  resetPitchState();
  vibrato.reset();
  tremolo.reset();
}

void AkaoSnesTrack::onTickBegin() {
  updateVibratoFade();
  updateTremoloFade();
  updatePitchSlide();
  updatePitchEnvelope();
}

// FF4 releases a note 1 tick before its end, the later drivers 2 ticks before.
u32 AkaoSnesTrack::releaseGate() const {
  return static_cast<AkaoSnesSeq*>(parentSeq)->version == AKAOSNES_V1 ? 1 : 2;
}

// Ticks sounded from the start of a note to the end of its latest part, which is
// `len` long and follows `earlier` ticks of the same note.
u32 AkaoSnesTrack::soundingTicks(u32 len, u32 earlier) const {
  if (slur || legato) {
    return earlier + len;
  }

  // The drivers test for exactly the gate count, so a shorter part is held to its end.
  u32 gate = releaseGate();
  u32 gated = earlier + (len > gate ? len - gate : len);
  if (durationRate == 0) {
    return gated;
  }

  // FF4's duration rate applies to the note and all its ties.
  u32 total = earlier + len;
  u32 shortened = total * (durationRate * 256 / 100) / 256;
  u32 rated = shortened == 0 ? total : std::max<u32>(shortened, 2) - 1;
  return std::min(rated, gated);
}

bool AkaoSnesTrack::looksAheadForSlurEnd() const {
  AkaoSnesMinorVersion minorVersion = static_cast<AkaoSnesSeq*>(parentSeq)->minorVersion;
  return minorVersion == AKAOSNES_V4_FF6 || minorVersion == AKAOSNES_V4_CT;
}

// FF6 and CT release the last note of a slur as usual.
void AkaoSnesTrack::releaseSlurredNote() {
  if (looksAheadForSlurEnd() && heldLength > releaseGate()) {
    limitPrevDurNoteEnd(getTime() - releaseGate());
  }
  heldLength = 0;
}

// FF6 and CT also end a slur or legato at a rest or patch change, unless it began
// just before, on the same tick.
void AkaoSnesTrack::endSlurAtRestOrPatchChange() {
  if (!looksAheadForSlurEnd()) {
    return;
  }
  slur = slur && slurStart == getTime();
  legato = legato && legatoStart == getTime();
  if (!slur && !legato) {
    releaseSlurredNote();
  }
}

bool AkaoSnesTrack::readEvent(void) {
  AkaoSnesSeq *parentSeq = static_cast<AkaoSnesSeq*>(this->parentSeq);

  u32 beginOffset = curOffset;
  if (curOffset >= 0x10000) {
    return false;
  }

  u8 statusByte = readByte(curOffset++);
  bool bContinue = true;

  std::string desc;

  AkaoSnesSeqEventType eventType = static_cast<AkaoSnesSeqEventType>(0);
  std::map<u8, AkaoSnesSeqEventType>::iterator pEventType = parentSeq->EventMap.find(statusByte);
  if (pEventType != parentSeq->EventMap.end()) {
    eventType = pEventType->second;
  }

  switch (eventType) {
    case EVENT_UNKNOWN0:
      desc = describeUnknownEvent(statusByte);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;

    case EVENT_UNKNOWN1: {
      u8 arg1 = readByte(curOffset++);
      desc = describeUnknownEvent(statusByte, arg1);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN2: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      desc = describeUnknownEvent(statusByte, arg1, arg2);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN3: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      u8 arg3 = readByte(curOffset++);
      desc = describeUnknownEvent(statusByte, arg1, arg2, arg3);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_UNKNOWN4: {
      u8 arg1 = readByte(curOffset++);
      u8 arg2 = readByte(curOffset++);
      u8 arg3 = readByte(curOffset++);
      u8 arg4 = readByte(curOffset++);
      desc = describeUnknownEvent(statusByte, arg1, arg2, arg3, arg4);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", desc);
      break;
    }

    case EVENT_NOTE: // 0x00..0xc3
    {
      u8 durIndex = statusByte % parentSeq->NOTE_DUR_TABLE.size();
      u8 noteIndex = static_cast<u8>(statusByte / parentSeq->NOTE_DUR_TABLE.size());
      u8 len = parentSeq->NOTE_DUR_TABLE[durIndex];

      if (onetimeDuration != 0) {
        len = onetimeDuration;
        onetimeDuration = 0;
      }

      if (noteIndex < 12) {
        u32 dur = soundingTicks(len, 0);
        tiedLength = len;
        tieBroken = false;
        heldLength = (slur || legato) ? len : 0;

        u8 note = octave * 12 + noteIndex;
        beginNotePitch(note, !percussion);
        beginPendingPitchSlide();

        if (!slur && !legato) {
          beginVibratoForNote();
          beginTremoloForNote();
        }

        if (percussion) {
          addNoteByDur(beginOffset, curOffset - beginOffset, noteIndex + AkaoSnesDrumKitRgn::KEY_BIAS - transpose, NOTE_VELOCITY, dur, "Percussion Note with Duration");
        }
        else {
          addNoteByDur(beginOffset, curOffset - beginOffset, note, NOTE_VELOCITY, dur);
        }

        addTime(len);
      }
      else if (noteIndex == parentSeq->STATUS_NOTEINDEX_TIE) {
        beginPendingPitchSlide();
        u32 dur = 0;
        if (!tieBroken) {
          u32 end = getTime() - tiedLength + soundingTicks(len, tiedLength);
          makePrevDurNoteEnd(end);
          dur = end > getTime() ? end - getTime() : 0;
          heldLength = (slur || legato) ? len : 0;
        }
        addTie(beginOffset, curOffset - beginOffset, dur, "Tie", desc);
        tiedLength += len;
        addTime(len);
      }
      else {
        endSlurAtRestOrPatchChange();
        tiedLength = 0;
        addRest(beginOffset, curOffset - beginOffset, len);
      }

      break;
    }

    case EVENT_NOP: {
      addGenericEvent(beginOffset, curOffset - beginOffset, "NOP", desc, Type::Misc);
      break;
    }

    case EVENT_NOP1: {
      curOffset++;
      addGenericEvent(beginOffset, curOffset - beginOffset, "NOP", desc, Type::Misc);
      break;
    }

    case EVENT_VOLUME: {
      // TODO: correct volume bitdepth?
      u8 vol = readByte(curOffset++);
      addVol(beginOffset, curOffset - beginOffset, vol >> 1);
      break;
    }

    case EVENT_VOLUME_FADE: {
      // TODO: correct volume bitdepth?
      u16 fadeLength;
      if (parentSeq->version == AKAOSNES_V1) {
        fadeLength = readShort(curOffset);
        curOffset += 2;
      }
      else {
        fadeLength = readByte(curOffset++);
      }
      u8 vol = readByte(curOffset++);

      if (fadeLength != 0) {
        addGenericEvent(beginOffset,
                        curOffset - beginOffset,
                        "Volume Fade",
                        fmt::format("Fade Length: {}  Volume: {}", fadeLength, vol),
                        Type::VolumeSlide);
      }
      else {
        addVol(beginOffset, curOffset - beginOffset, vol >> 1);
      }
      break;
    }

    case EVENT_PAN: {
      u8 pan = readByte(curOffset++) << (parentSeq->PAN_8BIT ? 0 : 1);

      u8 midiPan = convertLinearPercentPanValToStdMidiVal(pan / 255.0);

      // TODO: apply volume scale
      addPan(beginOffset, curOffset - beginOffset, midiPan);
      break;
    }

    case EVENT_PAN_FADE: {
      u16 fadeLength;
      if (parentSeq->version == AKAOSNES_V1) {
        fadeLength = readShort(curOffset);
        curOffset += 2;
      }
      else {
        fadeLength = readByte(curOffset++);
      }
      u8 pan = readByte(curOffset++) << (parentSeq->PAN_8BIT ? 0 : 1);

      u8 midiPan = convertLinearPercentPanValToStdMidiVal(pan / 255.0);

      // TODO: apply volume scale
      if (fadeLength != 0) {
        desc = fmt::format("Fade Length: {}  Pan: {}", fadeLength, pan);
        addGenericEvent(beginOffset, curOffset - beginOffset, "Pan Fade", desc, Type::PanSlide);
      }
      else {
        addPan(beginOffset, curOffset - beginOffset, midiPan);
      }
      break;
    }

    case EVENT_PITCH_ENVELOPE_ON: {
      s8 pitchEnvelopeSemitones;
      u8 pitchEnvelopeDelay;
      u8 pitchEnvelopeLength;

      // V1/FF4: D6 dd ll ss. V2/RS1: DB ss dd ll. Both commands install a
      // persistent per-voice envelope; the next normal note starts the ramp.
      if (parentSeq->version == AKAOSNES_V1) {
        pitchEnvelopeDelay = readByte(curOffset++);
        pitchEnvelopeLength = readByte(curOffset++);
        pitchEnvelopeSemitones = static_cast<s8>(readByte(curOffset++));
        // FF4 stores dd + 1 in an 8-bit counter; dd=$ff intentionally wraps to zero.
        setPitchEnvelope(pitchEnvelopeSemitones,
                         static_cast<u8>(pitchEnvelopeDelay + 1),
                         pitchEnvelopeLength);
        desc = fmt::format("Delay: {}  Length: {}  Key: {} semitones",
                           pitchEnvelopeDelay,
                           pitchEnvelopeLength,
                           static_cast<int>(pitchEnvelopeSemitones));
      }
      else { // AKAOSNES_V2
        pitchEnvelopeSemitones = static_cast<s8>(readByte(curOffset++));
        pitchEnvelopeDelay = readByte(curOffset++);
        pitchEnvelopeLength = readByte(curOffset++);
        setPitchEnvelope(pitchEnvelopeSemitones, pitchEnvelopeDelay, pitchEnvelopeLength);
        desc = fmt::format("Key: {} semitones  Delay: {}  Length: {}",
                           static_cast<int>(pitchEnvelopeSemitones),
                           pitchEnvelopeDelay,
                           pitchEnvelopeLength);
      }

      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pitch Envelope On",
                      desc,
                      Type::PitchEnvelope);
      break;
    }

    case EVENT_PITCH_ENVELOPE_OFF: {
      if (parentSeq->version == AKAOSNES_V1 || parentSeq->version == AKAOSNES_V2) {
        clearPitchEnvelope();
      }
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pitch Envelope Off",
                      desc,
                      Type::PitchEnvelope);
      break;
    }

    case EVENT_PITCH_SLIDE: {
      u8 pitchSlideTime = readByte(curOffset++);
      s8 pitchSlideSemitones = static_cast<s8>(readByte(curOffset++));
      // V3 D6 and V4 C8 are one-shot pitch-slide setup commands:
      // tt stores as tt + 1, wrapping $ff to the 256-step case.
      const u16 pitchSlideSteps = static_cast<u16>(pitchSlideTime) + 1;
      setPendingPitchSlide(pitchSlideSteps, pitchSlideSemitones);
      desc = fmt::format("Time: {}  Steps: {}  Key: {} semitones",
                         pitchSlideTime,
                         pitchSlideSteps,
                         static_cast<int>(pitchSlideSemitones));
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pitch Slide",
                      desc,
                      Type::PitchBendSlide);
      break;
    }

    case EVENT_VIBRATO_ON: {
      const auto lfoParams = readLfoParams();
      applyLfo(LfoTarget::Vibrato, beginOffset, curOffset - beginOffset, lfoParams);
      break;
    }

    case EVENT_VIBRATO_OFF: {
      clearLfo(LfoTarget::Vibrato, beginOffset, curOffset - beginOffset);
      break;
    }

    case EVENT_TREMOLO_ON: {
      const auto lfoParams = readLfoParams();
      applyLfo(LfoTarget::Tremolo, beginOffset, curOffset - beginOffset, lfoParams);
      break;
    }

    case EVENT_TREMOLO_OFF: {
      clearLfo(LfoTarget::Tremolo, beginOffset, curOffset - beginOffset);
      break;
    }

    case EVENT_PAN_LFO_ON: {
      u8 lfoDepth = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pan LFO",
                      fmt::format("Depth: {}  Rate: {}", lfoDepth, lfoRate),
                      Type::PanLfo);
      break;
    }

    case EVENT_PAN_LFO_ON_WITH_DELAY: {
      u8 lfoDelay = readByte(curOffset++);
      u8 lfoRate = readByte(curOffset++);
      u8 lfoDepth = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pan LFO",
                      fmt::format("Delay: {}  Rate: {}  Depth: {}", lfoDelay, lfoRate, lfoDepth),
                      Type::PanLfo);
      break;
    }

    case EVENT_PAN_LFO_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pan LFO Off",
                      desc,
                      Type::PanLfo);
      break;
    }

    case EVENT_NOISE_FREQ: {
      u8 newNCK = readByte(curOffset++) & 0x1f;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Noise Frequency",
                      fmt::format("Noise Frequency (NCK): {}", newNCK),
                      Type::ChangeState);
      break;
    }

    case EVENT_NOISE_ON: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Noise On",
                      desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_NOISE_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Noise Off",
                      desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_PITCHMOD_ON: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pitch Modulation On",
                      desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_PITCHMOD_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Pitch Modulation Off",
                      desc,
                      Type::ChangeState);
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

    case EVENT_OCTAVE: {
      u8 newOctave = readByte(curOffset++);
      addSetOctave(beginOffset, curOffset - beginOffset, newOctave);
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

    case EVENT_TRANSPOSE_ABS: {
      s8 newTranspose = readByte(curOffset++);
      addTranspose(beginOffset, curOffset - beginOffset, newTranspose);
      break;
    }

    case EVENT_TRANSPOSE_REL: {
      s8 newTranspose = readByte(curOffset++);
      addTranspose(beginOffset, curOffset - beginOffset, transpose + newTranspose, "Transpose (Relative)");
      break;
    }

    case EVENT_TUNING: {
      u8 newTuning = readByte(curOffset++);

      double pitchScale;
      if (newTuning <= 0x7f) {
        pitchScale = 1.0 + (newTuning / 256.0);
      }
      else {
        pitchScale = newTuning / 256.0;
      }

      double semitones = (log(pitchScale) / log(2.0)) * 12.0;
      addFineTuning(beginOffset, curOffset - beginOffset, semitones * 100.0);
      break;
    }

    case EVENT_PROGCHANGE: {
      u8 newProg = readByte(curOffset++);
      addProgramChange(beginOffset, curOffset - beginOffset, newProg);
      nonPercussionProgram = newProg;

      endSlurAtRestOrPatchChange();

      // CT's look-ahead takes the operand for a note: the previous note is released
      // and a following tie is silent.
      if (parentSeq->minorVersion == AKAOSNES_V4_CT) {
        tieBroken = true;
      }
      break;
    }

    case EVENT_VOLUME_ENVELOPE: {
      u8 envelopeIndex = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Volume Envelope",
                      fmt::format("Envelope: {}", envelopeIndex),
                      Type::VolumeEnvelope);
      break;
    }

    case EVENT_GAIN_RELEASE: {
      u8 gain = readByte(curOffset++) & 0x1f;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Release Rate (GAIN)",
                      fmt::format("GAIN: {}", gain),
                      Type::Adsr);
      break;
    }

    case EVENT_DURATION_RATE: {
      u8 rate = readByte(curOffset++);
      if (rate == 0 || rate == 100) {
        rate = 100;
      }
      durationRate = rate == 100 ? 0 : rate;

      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Duration Rate",
                      fmt::format("Note Length: {} %", rate),
                      Type::DurationChange);
      break;
    }

    case EVENT_ADSR_AR: {
      u8 newAR = readByte(curOffset++) & 15;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "ADSR Attack Rate",
                      fmt::format("AR: {}", newAR),
                      Type::Adsr);
      break;
    }

    case EVENT_ADSR_DR: {
      u8 newDR = readByte(curOffset++) & 7;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "ADSR Decay Rate",
                      fmt::format("DR: {}", newDR),
                      Type::Adsr);
      break;
    }

    case EVENT_ADSR_SL: {
      u8 newSL = readByte(curOffset++) & 7;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "ADSR Sustain Level",
                      fmt::format("SL: {}", newSL),
                      Type::Adsr);
      break;
    }

    case EVENT_ADSR_SR: {
      u8 newSR = readByte(curOffset++) & 15;
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "ADSR Sustain Rate",
                      fmt::format("SR: {}", newSR),
                      Type::Adsr);
      break;
    }

    case EVENT_ADSR_DEFAULT: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Default ADSR",
                      desc,
                      Type::Adsr);
      break;
    }

    case EVENT_LOOP_START: {
      u8 count = readByte(curOffset++);
      if (count != 0) {
        count++;
      }

      desc = fmt::format("Loop Count: {}", count);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Loop Start", desc, Type::RepeatStart);

      loopStart[loopLevel] = curOffset;
      if (parentSeq->version == AKAOSNES_V4) {
        loopIncCount[loopLevel] = 1;
      }
      else { // AKAOSNES_V1, AKAOSNES_V2, AKAOSNES_V3
        loopIncCount[loopLevel] = 0;
      }
      loopDecCount[loopLevel] = count;
      loopLevel = (loopLevel + 1) % AKAOSNES_LOOP_LEVEL_MAX;
      break;
    }

    case EVENT_LOOP_END: {
      u8 prevLoopLevel = (loopLevel != 0 ? loopLevel : AKAOSNES_LOOP_LEVEL_MAX) - 1;
      if (parentSeq->version == AKAOSNES_V4) {
        loopIncCount[prevLoopLevel]++;
      }

      if (loopDecCount[prevLoopLevel] == 0) {
        // infinite loop
        bContinue = addLoopForever(beginOffset, curOffset - beginOffset);
        curOffset = loopStart[prevLoopLevel];
      }
      else {
        addGenericEvent(beginOffset, curOffset - beginOffset, "Loop End", desc, Type::RepeatEnd);

        if (loopDecCount[prevLoopLevel] - 1 == 0) {
          // repeat end
          loopLevel = prevLoopLevel;
        }
        else {
          // repeat again
          loopDecCount[prevLoopLevel]--;
          curOffset = loopStart[prevLoopLevel];
        }
      }

      break;
    }

    case EVENT_LOOP_RESTART: {
      u8 prevLoopLevel = (loopLevel != 0 ? loopLevel : AKAOSNES_LOOP_LEVEL_MAX) - 1;

      // reset loop count, but keep the nest level
      loopIncCount[prevLoopLevel] = 0;

      break;
    }

    case EVENT_SLUR_ON: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Slur On (No Key Off/On)",
                      desc,
                      Type::ChangeState);
      slur = true;
      slurStart = getTime();
      break;
    }

    case EVENT_SLUR_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Slur Off",
                      desc,
                      Type::ChangeState);
      slur = false;
      if (!legato) {
        releaseSlurredNote();
      }
      break;
    }

    case EVENT_LEGATO_ON: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Legato On (No Key Off)",
                      desc,
                      Type::ChangeState);
      legato = true;
      legatoStart = getTime();
      break;
    }

    case EVENT_LEGATO_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Legato Off",
                      desc,
                      Type::ChangeState);
      legato = false;
      if (!slur) {
        releaseSlurredNote();
      }
      break;
    }

    case EVENT_ONETIME_DURATION: {
      u8 dur = readByte(curOffset++);
      onetimeDuration = dur;
      desc = fmt::format("Duration: {:d}", dur);
      addGenericEvent(beginOffset, curOffset - beginOffset, "Duration (One-Time)",
        desc, Type::DurationChange);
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

    case EVENT_PLAY_SFX: {
      // TODO: EVENT_PLAY_SFX
      u8 arg1 = readByte(curOffset++);
      desc = fmt::format("Arg1: {:d}", arg1);
      addUnknown(beginOffset, curOffset - beginOffset, "Play SFX", desc);
      break;
    }

    case EVENT_END: {
      releaseSlurredNote();
      addEndOfTrack(beginOffset, curOffset - beginOffset);
      bContinue = false;
      break;
    }

    case EVENT_TEMPO: {
      u8 newTempo = readByte(curOffset++);
      if (parentSeq->minorVersion == AKAOSNES_V4_FM || parentSeq->minorVersion == AKAOSNES_V4_CT) {
        newTempo += (newTempo * 0x14) >> 8;
      }
      parentSeq->tempo = newTempo;
      addTempoBPM(beginOffset, curOffset - beginOffset, parentSeq->getTempoInBPM(newTempo));
      parentSeq->syncTempoDependentTracks();
      break;
    }

    case EVENT_TEMPO_FADE: {
      u16 fadeLength;
      if (parentSeq->version == AKAOSNES_V1) {
        fadeLength = readShort(curOffset);
        curOffset += 2;
      }
      else {
        fadeLength = readByte(curOffset++);
      }

      u8 newTempo = readByte(curOffset++);
      if (parentSeq->minorVersion == AKAOSNES_V4_FM || parentSeq->minorVersion == AKAOSNES_V4_CT) {
        newTempo += (newTempo * 0x14) >> 8;
      }

      if (fadeLength != 0) {
        desc = fmt::format("Fade Length: {}  BPM: {}", fadeLength, parentSeq->getTempoInBPM(newTempo));
        addGenericEvent(beginOffset, curOffset - beginOffset, "Tempo Fade", desc, Type::Tempo);
      }
      else {
        parentSeq->tempo = newTempo;
        addTempoBPM(beginOffset, curOffset - beginOffset, parentSeq->getTempoInBPM(newTempo));
        parentSeq->syncTempoDependentTracks();
      }
      break;
    }

    case EVENT_ECHO_VOLUME: {
      u8 vol = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Echo Volume",
                      fmt::format("Volume: {}", vol),
                      Type::Reverb);
      break;
    }

    case EVENT_ECHO_VOLUME_FADE: {
      u16 fadeLength = readByte(curOffset++);
      s8 vol = readByte(curOffset++);

      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Echo Volume Fade",
                      fmt::format("Fade Length: {}  Volume {}", fadeLength, vol),
                      Type::Reverb);
      break;
    }

    case EVENT_ECHO_FEEDBACK_FIR: {
      s8 feedback = readByte(curOffset++);
      u8 filterIndex = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Echo Feedback & FIR",
                      fmt::format("Feedback: {},  FIR: {}", feedback, filterIndex),
                      Type::Reverb);
      break;
    }

    case EVENT_MASTER_VOLUME: {
      u8 newVol = readByte(curOffset++);
      addMasterVol(beginOffset, curOffset - beginOffset, newVol / 2);
      break;
    }

    case EVENT_LOOP_BREAK: {
      u8 count = readByte(curOffset++);
      u16 dest = getShortAddress(curOffset);
      curOffset += 2;

      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Loop Break / Jump to Volta",
                      fmt::format("Count: {}  Destination: ${:04X}", count, dest),
                      Type::RepeatEnd);

      u8 prevLoopLevel = (loopLevel != 0 ? loopLevel : AKAOSNES_LOOP_LEVEL_MAX) - 1;
      if (parentSeq->version != AKAOSNES_V4) { // AKAOSNES_V1, AKAOSNES_V2, AKAOSNES_V3, and Romancing SaGa 2
        // (Romancing SaGa 2 also increments the counter here actually, unlike other V4 games. VGMTrans doesn't try to emulate it at this time.)
        loopIncCount[prevLoopLevel]++;
      }

      // Branch if the incremental loop count matches the specified count.
      if (count == loopIncCount[prevLoopLevel]) {
        // The last iteration will end the loop (i.e. decreases the loop level)
        //
        // Note that V2 and V3 does not do this!
        // If you use an opcode to exit the innermost loop in a nested loop, the loop-level mismatch will break the nested loop.
        // (I don't think the songs officially released by Square use this opcode in a nested loop. That was probably not recommended.)
        if (parentSeq->version == AKAOSNES_V1) {
          if (loopDecCount[prevLoopLevel] != 0) {
            // Only Final Fantasy 4 decreases the remaining count of the most-inner repeat.
            loopDecCount[prevLoopLevel]--;
            if (loopDecCount[prevLoopLevel] == 0) {
              loopLevel = prevLoopLevel;
            }
          }
        } else if (parentSeq->version != AKAOSNES_V2 && parentSeq->version != AKAOSNES_V3) {
          if (loopDecCount[prevLoopLevel] - 1 == 0) {
            loopLevel = prevLoopLevel;
          }
        }

        curOffset = dest;
      }

      break;
    }

    case EVENT_GOTO: {
      u16 dest = getShortAddress(curOffset);
      curOffset += 2;
      desc = fmt::format("Destination: ${:04X}", dest);
      u32 length = curOffset - beginOffset;

      curOffset = dest;
      if (!isOffsetUsed(dest)) {
        addGenericEvent(beginOffset, length, "Jump", desc, Type::LoopForever);
      }
      else {
        bContinue = addLoopForever(beginOffset, length, "Jump");
      }
      break;
    }

    case EVENT_INC_CPU_SHARED_COUNTER: {
      addUnknown(beginOffset, curOffset - beginOffset, "Increment CPU-Shared Counter", desc);
      break;
    }

    case EVENT_ZERO_CPU_SHARED_COUNTER: {
      addUnknown(beginOffset, curOffset - beginOffset, "Zero CPU-Shared Counter", desc);
      break;
    }

    case EVENT_ECHO_FEEDBACK_FADE: {
      u16 fadeLength = readByte(curOffset++);
      u8 feedback = readByte(curOffset++);

      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Echo Feedback Fade",
                      fmt::format("Fade Length: {}  Feedback: {}", fadeLength, feedback),
                      Type::Reverb);
      break;
    }

    case EVENT_ECHO_FIR_FADE: {
      u16 fadeLength = readByte(curOffset++);
      u8 filterIndex = readByte(curOffset++);

	    addGenericEvent(beginOffset,
	                    curOffset - beginOffset,
	                    "Echo FIR Fade",
	                    fmt::format("Fade Length: {}  FIR: {}", fadeLength, filterIndex),
	                    Type::Reverb);
      break;
    }

    case EVENT_ECHO_FEEDBACK: {
      u8 feedback = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Echo Feedback",
                      fmt::format("Feedback: {}", feedback),
                      Type::Reverb);
      break;
    }

	  case EVENT_ECHO_FIR: {
	    u8 filterIndex = readByte(curOffset++);
	    addGenericEvent(beginOffset,
	      curOffset - beginOffset,
	      "Echo FIR",
	      fmt::format("FIR: {}", filterIndex),
	      Type::Reverb);
	    break;
    }

	  case EVENT_CPU_CONTROLED_SET_VALUE: {
	    u8 value = readByte(curOffset++);
	    addUnknown(beginOffset, curOffset - beginOffset, "Set Value for CPU-Controlled Jump",
	               fmt::format("Value: {}", value));
	    break;
	  }

    case EVENT_CPU_CONTROLED_JUMP: {
      u16 dest = getShortAddress(curOffset);
      curOffset += 2;
      desc = fmt::format("Destination: ${:04X}", dest);
      addGenericEvent(beginOffset, curOffset - beginOffset, "CPU-Controlled Jump", desc,
                      Type::Loop);

      if (jumpActivatedByMainCpu) {
        curOffset = dest;

        if (parentSeq->version == AKAOSNES_V3 ||
            (parentSeq->version == AKAOSNES_V4 && parentSeq->minorVersion == AKAOSNES_V4_FF6))
          jumpActivatedByMainCpu = false;
      }

      break;
    }

    case EVENT_CPU_CONTROLED_JUMP_V2: {
      u8 arg1 = readByte(curOffset++) & 15;
      u16 dest = getShortAddress(curOffset);
      curOffset += 2;
      desc = fmt::format("Arg1: {:d}  Destination: ${:04X}", arg1, dest);
      addUnknown(beginOffset, curOffset - beginOffset, "CPU-Controlled Jump", desc);
      break;
    }

    case EVENT_PERC_ON: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Percussion On",
                      desc,
                      Type::ChangeState);
      percussion = true;
      addProgramChangeNoItem(AkaoSnesInstrSet::DRUMKIT_PROGRAM, true);
      break;
    }

    case EVENT_PERC_OFF: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Percussion Off",
                      desc,
                      Type::ChangeState);
      percussion = false;
      addProgramChangeNoItem(nonPercussionProgram, true);
      break;
    }

    case EVENT_IGNORE_MASTER_VOLUME_BROKEN: {
      // multiply (1 << channel) / 256.0 to channel volume, instead of applying master volume
      // apparently, it is caused by wrong destination address of conditional branch
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Ignore Master Volume (Broken)",
                      desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_IGNORE_MASTER_VOLUME: {
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Ignore Master Volume",
                      desc,
                      Type::ChangeState);
      break;
    }

    case EVENT_IGNORE_MASTER_VOLUME_BY_PROGNUM: {
      ignoreMasterVolumeProgNum = readByte(curOffset++);
      addGenericEvent(beginOffset,
                      curOffset - beginOffset,
                      "Ignore Master Volume By Program Number",
                      fmt::format("Program Number: {}", ignoreMasterVolumeProgNum),
                      Type::ChangeState);
      break;
    }

    case EVENT_VOLUME_ALT: {
      u8 vol = readByte(curOffset++) & 0x7f;
      addExpression(beginOffset, curOffset - beginOffset, vol);
      break;
    }

    default:
      auto description = logEvent(statusByte);
      addUnknown(beginOffset, curOffset - beginOffset, "Unknown Event", description);
      bContinue = false;
      break;
  }

  //ostringstream ssTrace;
  //ssTrace << "" << std::hex << std::setfill('0') << std::setw(8) << std::uppercase << beginOffset << ": " << std::setw(2) << (int)statusByte  << " -> " << std::setw(8) << curOffset << std::endl;
  //OutputDebugString(ssTrace.str().c_str());

  return bContinue;
}

u16 AkaoSnesTrack::romAddressToApuAddress(u16 romAddress) const {
  AkaoSnesSeq *parentSeq = static_cast<AkaoSnesSeq*>(this->parentSeq);
  return parentSeq->romAddressToApuAddress(romAddress);
}

u16 AkaoSnesTrack::getShortAddress(u32 offset) const {
  return romAddressToApuAddress(readShort(offset));
}
