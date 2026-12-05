/**
 * VGMTrans (c) - 2002-2021
 * Licensed under the zlib license
 * See the included LICENSE for more information
 */

#include "SequencePlayer.h"

#include "base/Types.h"
#include "ConversionContext.h"
#include "LogManager.h"
#include "MidiFile.h"
#include "Options.h"
#include "QtVGMRoot.h"
#include "SF2Conversion.h"
#include "SF2File.h"
#include "VGMColl.h"
#include "VGMInstrSet.h"
#include "VGMSeq.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

#include "bass.h"
#include "bassmidi.h"

/**
 * @brief Routines to read file data from memory.
 */
namespace MemFile {
struct DataBlob {
  QWORD index{};
  std::vector<u8> data;
};

static DWORD mem_read(void *buf, DWORD count, void *handle) {
  auto blob = static_cast<DataBlob *>(handle);
  if (!buf || !blob || blob->index >= blob->data.size()) {
    return 0;
  }

  /* This function never fails: count is the *maximum* number of bytes the caller wants, not a
   * precise number of bytes to fetch */
  const auto start = static_cast<std::size_t>(blob->index);
  const auto bytesToRead = std::min<std::size_t>(count, blob->data.size() - start);

  auto position = blob->data.begin() + start;
  std::copy(position, position + bytesToRead, static_cast<char *>(buf));

  blob->index += bytesToRead;

  return static_cast<DWORD>(bytesToRead);
}

static BOOL mem_seek(QWORD offset, void *handle) {
  auto blob = static_cast<DataBlob *>(handle);
  if (!blob) {
    return false;
  }

  blob->index = offset;

  return true;
}

static QWORD mem_tell(void *handle) {
  auto blob = static_cast<DataBlob *>(handle);
  if (!blob) {
    return 0;
  }

  return blob->data.size();
}

static void mem_close(void *handle) {
  auto blob = static_cast<DataBlob *>(handle);
  if (!blob) {
    return;
  }

  delete blob;
}
};  // namespace MemFile

static constexpr BASS_FILEPROCS memory_file_callbacks{MemFile::mem_close, MemFile::mem_tell,
                                                      MemFile::mem_read, MemFile::mem_seek};
/* How often (in ms) the current ticks are polled */
static constexpr auto TICK_POLL_INTERVAL_MS = 1000/60;

namespace {

std::optional<u16> previewVibratoRange(const VGMColl& coll) {
  std::optional<s32> rangeCents;
  for (const auto* set : coll.instrSets()) {
    for (const auto* instr : set->instrs()) {
      if (instr->regions().empty()) {
        continue;
      }
      std::optional<s32> instrumentRange;
      for (const auto& modulator : instr->modulators()) {
        const auto source = modulator.source.value_or(ModSource::ModWheel);
        if (modulator.destination == ModDest::VibLfoToPitch && source == ModSource::ModWheel) {
          instrumentRange = modulator.amount;
        }
      }
      // A channel-wide range cannot represent different ranges in the same bank.
      if (!instrumentRange || *instrumentRange < 0 ||
          (rangeCents && *rangeCents != *instrumentRange)) {
        return std::nullopt;
      }
      rangeCents = instrumentRange;
    }
  }
  if (!rangeCents) {
    return std::nullopt;
  }

  // RPN 5 is a 14-bit value in 1/128 semitone units.
  constexpr long kMaxRpnValue = (1 << 14) - 1;
  return static_cast<u16>(std::clamp<long>(std::lround(*rangeCents * 128.0 / 100.0), 0, kMaxRpnValue));
}

void applyPreviewVibratoRange(MidiFile& midi, u16 range) {
  // BASS ignores CC1 -> vibLfoToPitch SoundFont modulators. RPN 5 supplies the
  // equivalent range, and keeping it in the MIDI also restores it after seeking.
  for (auto* track : midi.tracks()) {
    std::array<bool, 16> channels{};
    for (auto* event : track->events()) {
      if (!event->isMetaEvent() && !event->isSysexEvent() && event->channel < channels.size()) {
        channels[event->channel] = true;
      }
    }
    for (u8 channel = 0; channel < channels.size(); ++channel) {
      if (channels[channel]) {
        track->insertModulationDepthRange(channel, range >> 7, range & 0x7f, 0);
      }
    }
  }
  midi.sort();
}

} // namespace

SequencePlayer::SequencePlayer() {
  /* Use the system default output device.
   * The sample rate is actually only respected on Linux: on Windows and macOS, BASS will use the
   * native sampling frequency. */
  BASS_Init(-1, 44100, 0, nullptr, nullptr);
  if (BASS_ErrorGetCode() != BASS_OK) {
    L_ERROR("Failed to initialize audio device. Collection playback will not be available.");
    return;
  }

  m_seekupdate_timer = new QTimer(this);
  connect(m_seekupdate_timer, &QTimer::timeout, [this]() {
    if (playing()) {
      playbackPositionChanged(elapsedTicks(), totalTicks(), PositionChangeOrigin::Playback);
    }
  });
  m_seekupdate_timer->start(TICK_POLL_INTERVAL_MS);

  connect(&qtVGMRoot, &QtVGMRoot::UI_removeVGMColl, this, [this](VGMColl* coll) {
    if (m_active_vgmcoll == coll) {
      stop();
    }
  });
}

SequencePlayer::~SequencePlayer() {
  stop();
  BASS_Free();
}

void SequencePlayer::toggle() {
  if (playing()) {
    BASS_ChannelPause(m_active_stream);
    m_seekupdate_timer->stop();
  } else {
    BASS_ChannelPlay(m_active_stream, false);
    m_seekupdate_timer->start(TICK_POLL_INTERVAL_MS);
  }

  bool status = playing();
  statusChange(status);
}

void SequencePlayer::stop() {
  /* Stop polling seekbar, reset it, propagate that we're done */
  playbackPositionChanged(0, 1, PositionChangeOrigin::Playback);

  /* Stop the audio output */
  BASS_ChannelStop(m_active_stream);

  /* Release resources */
  BASS_MIDI_FontFree(m_loaded_sf);
  m_loaded_sf = 0;
  BASS_StreamFree(m_active_stream);
  m_active_stream = 0;
  m_active_vgmcoll = nullptr;

  statusChange(false);
}

void SequencePlayer::seek(int position, PositionChangeOrigin origin) {
  BASS_ChannelSetPosition(m_active_stream, position, BASS_POS_MIDI_TICK);
  playbackPositionChanged(position, totalTicks(), origin);
}

bool SequencePlayer::playing() const {
  return m_active_stream && BASS_ChannelIsActive(m_active_stream) == BASS_ACTIVE_PLAYING;
}

int SequencePlayer::elapsedTicks() const {
  return BASS_ChannelGetPosition(m_active_stream, BASS_POS_MIDI_TICK);
}

int SequencePlayer::totalTicks() const {
  return BASS_ChannelGetLength(m_active_stream, BASS_POS_MIDI_TICK);
}

QString SequencePlayer::songTitle() const {
  return m_song_title;
}

bool SequencePlayer::playCollection(const VGMColl *coll) {
  if (coll == m_active_vgmcoll) {
    toggle();
    return false;
  }

  return loadCollection(coll, true);
}

bool SequencePlayer::setActiveCollection(const VGMColl *coll) {
  if (coll == m_active_vgmcoll) {
    return false;
  }

  const bool wasPlaying = playing();
  return loadCollection(coll, wasPlaying);
}

bool SequencePlayer::loadCollection(const VGMColl *coll, bool startPlaying) {

  VGMSeq *seq = coll->seq();
  if (!seq) {
    L_ERROR("Failed to play collection as it lacks sequence data.");
    return false;
  }

  const auto context = ConversionContext::fromOptions(ConversionOptions::the(), SynthTarget::SoundFont);
  const auto vibratoRange = context.midiSourceFor(ModDest::VibLfoToPitch) == ModSource::ModWheel
      ? previewVibratoRange(*coll) : std::nullopt;
  auto sf2 = conversion::createSF2File(*coll, context);
  if (!sf2) {
    L_ERROR("Failed to play collection as a soundfont file could not be produced.");
    return false;
  }

  auto rawSF2 = sf2->saveToMem();
  /* Deleted by MemFile::mem_close */
  auto sf2_data_blob = std::make_unique<MemFile::DataBlob>(MemFile::DataBlob{0, std::move(rawSF2)});

  /* Init soundfont */
  HSOUNDFONT sf2_handle =
      BASS_MIDI_FontInitUser(&memory_file_callbacks, sf2_data_blob.get(), BASS_MIDI_FONT_XGDRUMS);
  if (BASS_ErrorGetCode() != BASS_OK) {
    L_ERROR("Could not load soundfont. Maybe the system is running out of "
                                  "memory or the sountfont was too large?");
    return false;
  }
  sf2_data_blob.release();

  auto midi = seq->convertToMidi(coll, context);
  if (!midi) {
    BASS_MIDI_FontFree(sf2_handle);
    L_ERROR("Failed to convert sequence to MIDI");
    return false;
  }
  if (vibratoRange) {
    applyPreviewVibratoRange(*midi, *vibratoRange);
  }
  std::vector<u8> raw_midi;
  midi->writeMidiToBuffer(raw_midi);
  /* Set up the MIDI stream */
  HSTREAM midi_stream =
      BASS_MIDI_StreamCreateFile(true, raw_midi.data(), 0, raw_midi.size(), BASS_MIDI_DECAYEND, 0);
  if (BASS_ErrorGetCode() != BASS_OK) {
    BASS_MIDI_FontFree(sf2_handle);

    L_ERROR("Failed to read MIDI data");
    return false;
  }

  /* Tie the loaded soundfont to the new MIDI stream */
  BASS_MIDI_FONT font;
  font.font = sf2_handle;
  font.preset = -1;
  font.bank = 0;
  BASS_MIDI_StreamSetFonts(midi_stream, &font, 1);
  if (BASS_ErrorGetCode() != BASS_OK) {
    BASS_MIDI_FontFree(sf2_handle);
    BASS_StreamFree(midi_stream);

    L_ERROR("Could not assign soundfont to MIDI data");
    return false;
  }

  /* Use 128 MIDI channels */
  BASS_ChannelSetAttribute(midi_stream, BASS_ATTRIB_MIDI_CHANS, 128);
  /* Turn on FXs (reverb, chorus) */
  BASS_ChannelFlags(midi_stream, 0, BASS_MIDI_NOFX);

  /* Set callback used to signal that the playback is over */
  static auto stop_callback = [](HSYNC, DWORD, DWORD, void *player) {
    reinterpret_cast<SequencePlayer *>(player)->stop();
  };
  BASS_ChannelSetSync(midi_stream, BASS_SYNC_END, 0, stop_callback, this);

  /* Stop the current playback in order to start the new song */
  stop();

  /* Reassign tracking info and start playback */
  m_active_vgmcoll = coll;
  m_active_stream = midi_stream;
  m_loaded_sf = sf2_handle;
  m_song_title = QString::fromStdString(m_active_vgmcoll->name());
  if (startPlaying) {
    toggle();
  } else {
    BASS_ChannelPause(m_active_stream);
    statusChange(false);
  }

  return true;
}

const VGMColl* SequencePlayer::activeCollection() const {
  return m_active_vgmcoll;
}
