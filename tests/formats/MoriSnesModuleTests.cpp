/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "../PerformanceTestSupport.h"
#include "../TestSupport.h"
#include "ValueFormatTestSupport.h"

#include "value/export/Export.h"
#include "value/formats/MoriSnes/MoriSnes.h"
#include "value/sequence/SequenceVm.h"
#include "value/session/Session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

using namespace vgmtrans::core;
using namespace vgmtrans::formats::mori_snes;

namespace {

constexpr PitchBendLayerId kVoiceScriptPitchLayer{1};

bool hasPitchBend(const std::vector<const PitchBendPerformanceEvent*>& bends, PitchBendLayerId layer, u64 tick,
                  double semitones) {
  return std::ranges::any_of(bends, [&](const PitchBendPerformanceEvent* bend) {
    return bend->layer == layer && bend->header.tick == tick && std::abs(bend->semitones - semitones) < 0.000001;
  });
}

class DriverFixture {
public:
  DriverFixture() : data_(kAramSize) {
    write(0x0100, {0x1c, 0xfd, 0xf6, 0x00, 0x12, 0xc4, 0x04, 0xf6, 0x01, 0x12, 0xc4, 0x05,
                   0x8d, 0x00, 0xf7, 0x04, 0x10, 0x05, 0x68, 0xff, 0xd0, 0x14, 0x6f});
    write(0x0200, {0x8f, 0x20, 0xf3, 0x8f, 0x6c, 0xf2});
    write(0x0300, {0x6d, 0xf7, 0x2d, 0xfd, 0xf6, 0x00, 0x10, 0xd5, 0x7e, 0x02, 0xf6, 0x04, 0x10});
    write(0x0400, {0xf5, 0x0a, 0x02, 0xfd, 0xf6, 0x00, 0x11, 0xee, 0x6d, 0xcf, 0x7d, 0x9f, 0xc4, 0xf2});
    write(0x0500, {0x8f, 0x4f, 0xfa, 0x8f, 0x01, 0xf1, 0x6f});

    word(0x1200, 0xffff);
    word(0x1202, 0x1300);
    data_[0x1300] = 0;
    relative(0x1301, 0x1400);
    data_[0x1303] = 0xff;

    // One prefixed note selects a melodic descriptor, then loops forever.
    write(0x1400, {0x04, 0x03, 0x40, 0xc0});
    relative(0x1404, 0x1500);
    write(0x1406, {0x80, 0xcb});
    relative(0x1408, 0x1406);

    data_[0x1500] = 0;
    data_[0x1501] = 0xde;
    relative(0x1502, 0x1600);
    write(0x1504, {0xc5, 0xf0, 0xda, 0x04});
    const u16 loop = 0x1508;
    write(loop, {0x01, 0xd9, 0x04, 0xdc, 0xfc, 0x01, 0xd9, 0xfc, 0xdc, 0x04, 0xcb});
    relative(loop + 11, loop);

    write(0x1600, {0x00, 0x8f, 0xe0, 0x00, 0x02, 0x00, 0x00});
    for (u32 index = 0; index < 33; ++index) {
      data_[0x1100 + index] = static_cast<u8>(std::lround(std::cos(index * 3.141592653589793 / 64.0) * 128.0));
    }
    word(0x2000, 0x3000);
    word(0x2002, 0x3000);
    write(0x3000, {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  }

  [[nodiscard]] static DriverFixture shinNekketsu() {
    DriverFixture fixture;
    fixture.write(0x0400, {0xf5, 0x0a, 0x02, 0xfd, 0xf6, 0x00, 0x11, 0xeb, 0x35,
                           0xcf, 0x7d, 0x9f, 0xc4, 0xf2, 0xcb, 0xf3, 0x2d, 0xe8,
                           0x20, 0x80, 0xb5, 0x0a, 0x02, 0xfd, 0xf6, 0x00, 0x11});
    fixture.write(0x0500, {0x8f, 0x3c, 0xfa, 0x8f, 0x01, 0xf1, 0x6f});
    return fixture;
  }

  [[nodiscard]] static DriverFixture cbChara(u8 timerTarget = 0x30) {
    DriverFixture fixture;
    fixture.write(0x0200, {0xe8, 0x20, 0x8d, 0x5d, 0xcb, 0xf2, 0xc4, 0xf3,
                           0xe8, 0xe0, 0x8d, 0x6c, 0xcb, 0xf2, 0xc4, 0xf3});
    fixture.write(0x0400, {0xf5, 0x40, 0x02, 0xfd, 0xf6, 0x00, 0x11, 0xeb, 0x2e, 0xcf,
                           0xdd, 0xee, 0xcb, 0xf2, 0xc4, 0xf3, 0xfc, 0x6d, 0xe8, 0x14,
                           0x80, 0xb5, 0x40, 0x02, 0xfd, 0xf6, 0x00, 0x11});
    fixture.write(0x0500, {0xe8, timerTarget, 0xc5, 0xfa, 0x00, 0xe8, 0x01, 0xc5, 0xf1, 0x00, 0x8d, 0x64});
    fixture.data_[0x1407] = 0xd9;
    fixture.data_[0x1501] = 0xef;
    fixture.write(0x1504, {0xcd, 0xf0, 0xeb, 0x04});
    fixture.write(0x1508, {0x01, 0xea, 0x04, 0xed, 0xfc, 0x01, 0xea, 0xfc, 0xed, 0x04, 0xd9});
    fixture.write(0x1600, {0x00, 0x8f, 0xe0, 0x00, 0x02, 0x04, 0x00});
    return fixture;
  }

  [[nodiscard]] static DriverFixture shien() {
    DriverFixture fixture;
    fixture.write(0x0200, {0xe8, 0x11, 0x8d, 0x5d, 0xcb, 0xf2, 0xc4, 0xf3,
                           0xe8, 0xe0, 0x8d, 0x6c, 0xcb, 0xf2, 0xc4, 0xf3});
    fixture.write(0x0300, {0x8d, 0x00, 0xf7, 0x29, 0x3a, 0x29, 0xfd, 0xf6, 0x00,
                           0x17, 0xd5, 0x7e, 0x02, 0xf6, 0x0a, 0x17, 0x2f, 0x07});
    fixture.write(0x0400, {0xf5, 0x0a, 0x02, 0xfd, 0xf6, 0x00, 0x18, 0xeb, 0x31,
                           0xcf, 0xdd, 0xee, 0xcb, 0xf2, 0xc4, 0xf3, 0x6d, 0xe8,
                           0x14, 0x80, 0xb5, 0x0a, 0x02, 0xfd, 0xf6, 0x00, 0x18});
    fixture.write(0x0500, {0xe8, 0x3c, 0xc4, 0xfa, 0xe8, 0x01, 0xc4, 0xf1, 0x6f});

    fixture.write(0x1400, {0x04, 0x03, 0x40, 0xc7, 0x80, 0xc5, 0x40, 0xc0});
    fixture.relative(0x1408, 0x1500);
    fixture.write(0x140a, {0xc1, 0x0a, 0xf3, 0x00, 0xe7, 0x28, 0xee, 0x40, 0xf7,
                           0x55, 0xd7, 0x03, 0xc0, 0x40, 0x02, 0xd6, 0xd5, 0x80, 0xe0});

    fixture.data_[0x1500] = 1;
    fixture.word(0x1501, 0x1510);  // Shien percussion entries are absolute.
    fixture.write(0x1510, {0xef});
    fixture.relative(0x1511, 0x1600);
    fixture.write(0x1513, {0xcd, 0xf0, 0xeb, 0x04});
    fixture.write(0x1517, {0x01, 0xea, 0x04, 0xed, 0xfc, 0x01, 0xea, 0xfc, 0xed, 0x04, 0xd9});
    fixture.relative(0x1522, 0x1517);

    fixture.data_[0x1700] = 0x80;
    fixture.data_[0x170a] = 0x02;
    constexpr std::array<u8, 21> pan{0x7f, 0x7e, 0x7d, 0x7c, 0x7a, 0x77, 0x73, 0x6e, 0x69, 0x67, 0x64,
                                      0x50, 0x46, 0x3c, 0x32, 0x28, 0x1e, 0x14, 0x0a, 0x05, 0x00};
    std::ranges::copy(pan, fixture.data_.begin() + 0x1800);
    fixture.word(0x1100, 0x3000);
    fixture.word(0x1102, 0x3000);
    return fixture;
  }

  [[nodiscard]] const std::vector<u8>& data() const { return data_; }

private:
  void write(u32 offset, std::initializer_list<u8> values) {
    std::ranges::copy(values, data_.begin() + offset);
  }

  void word(u32 offset, u16 value) {
    data_[offset] = static_cast<u8>(value);
    data_[offset + 1] = static_cast<u8>(value >> 8);
  }

  void relative(u16 operand, u16 destination) {
    word(operand, static_cast<u16>(destination - static_cast<u16>(operand + 2)));
  }

  std::vector<u8> data_;
};

Layout directLayout(Version version = Version::Gokinjo, u8 timerTarget = 0x4f) {
  return Layout{
      .traits = driverTraits(version, timerTarget),
      .presetTableAddress = 0x1000,
      .panTableAddress = 0x1100,
  };
}

PerformanceSequence render(std::vector<u8> bytes, Version version = Version::Gokinjo, u8 timerTarget = 0x4f,
                           std::vector<u32> starts = {0}) {
  bytes.resize(kAramSize);
  for (u32 index = 0; index < 33; ++index) {
    bytes[0x1100 + index] = static_cast<u8>(128 - index * 4);
  }
  const Layout layout = directLayout(version, timerTarget);
  const SequenceProgramConfig config = sequenceConfig(layout.traits);
  const ByteReader reader(SourceId{301}, bytes);
  SequenceProgram program{
      .runtime = sequenceRuntime(RetainedSource::copyOf(reader), layout),
      .timebase = config.timebase,
      .behavior = config.behavior,
  };
  for (u32 index = 0; index < starts.size(); ++index) {
    program.tracks.push_back(decodeSourceTrack(reader, layout, index, starts[index]));
  }
  bytes = std::vector<u8>{};  // Playback must be independent of the borrowed decode buffer.
  return SequenceVm().render(program);
}

SessionSnapshot scan(std::vector<u8> bytes) {
  Session session;
  session.registerFormat(module());
  session.addSource(SourceFile{.name = "MoriSnes fixture.aram"}, std::move(bytes));
  session.scanPendingSources();
  return session.snapshot();
}

const Collection* firstCollection(const SessionSnapshot& snapshot) {
  return snapshot.collections().empty() ? nullptr : &snapshot.collections().front();
}

const SoundBankAsset* firstSoundBank(const SessionSnapshot& snapshot) {
  const Collection* collection = firstCollection(snapshot);
  return collection == nullptr || collection->members().soundBanks.empty()
             ? nullptr
             : snapshot.asset<SoundBankAsset>(collection->members().soundBanks.front());
}

const Region* firstRegion(const SoundBankAsset* bank) {
  return bank == nullptr || bank->instruments.empty() || bank->instruments.front().regions.empty()
             ? nullptr
             : &bank->instruments.front().regions.front();
}

void eventTimingAndAuditedCommandsRenderPhysically() {
  std::vector<u8> bytes{
      0x04, 0x03, 0x40, 0xc3, 0x80,  // prefix establishes delta/duration/velocity
      0xc2, 0x80,                    // persistent four-tick wait
      0x00, 0xc5, 0xfa,              // explicit zero-delay command
      0xdc, 0x0a,                    // byte-wrap relative volume: $fa + $0a = $04
      0x80,                          // note at the same tick
      0xe6, 0x01,                    // current wait uses old timebase
      0x08, 0x80,                    // later prefix wait is halved
      0xd6, 0x20,
      0xdd, 0x40,
      0xde, 0xe8, 0x11,              // dynamic DSP row at $1200
      0xca, 0x03, 0xc0, 0x40, 0x02,
      0xc9,
      0xc8,
      0xd0,
  };
  bytes.resize(kAramSize);
  bytes[0x1200] = 0;
  bytes[0x1201] = 0x8f;
  bytes[0x1202] = 0xe0;
  bytes[0x1203] = 0;
  const PerformanceSequence performance = render(std::move(bytes));
  const PerformanceTrack& track = performance.tracks.front();
  const auto notes = eventsOfType<NotePerformanceEvent>(track);
  const auto levels = eventsOfType<LevelPerformanceEvent>(track);
  const auto bends = eventsOfType<PitchBendPerformanceEvent>(track);
  const auto sourceBend = std::ranges::find_if(
      bends, [](const PitchBendPerformanceEvent* bend) { return bend->layer == kPrimaryPitchBendLayer; });
  const auto ranges = eventsOfType<PitchBendRangePerformanceEvent>(track);
  const auto tempos = eventsOfType<TempoPerformanceEvent>(track);
  const auto reverbs = eventsOfType<ReverbPerformanceEvent>(track);

  expect(performance.diagnostics.empty() && notes.size() == 2 && notes[0]->header.tick == 0 &&
             notes[1]->header.tick == 4 * 256 && notes[0]->durationTicks == 3 * 256 &&
             !notes[0]->maximumDurationMilliseconds,
         "Mori event prefixes, persistent deltas, zero delay, and tempo-clocked note gates should remain distinct "
         "(notes=" +
             std::to_string(notes.size()) +
             (notes.empty() ? std::string{} : ", first=" + std::to_string(notes.front()->header.tick)) +
             (notes.size() < 2 ? std::string{} : ", second=" + std::to_string(notes[1]->header.tick)) + ")");
  expect(!levels.empty() && std::abs(levels.back()->linearGain - 4.0 / 256.0) < 0.000001,
         "relative volume should use the driver's wrapping eight-bit addition");
  expect(sourceBend != bends.end() && std::abs((*sourceBend)->semitones - 2.0) < 0.000001 &&
             (*sourceBend)->normalizedWheelPosition == 0.5 && !ranges.empty() && ranges.back()->cents == 400,
         "the audited eighth-semitone bend range and signed pitch wheel should be preserved");
  expect(tempos.size() == 1 && tempos.back()->microsecondsPerQuarter == 121344000u / 0x80,
         "E6 should halve later countdowns exactly without applying the speed change a second time to tempo "
         "(count=" +
             std::to_string(tempos.size()) +
             (tempos.empty() ? std::string{} : ", last=" + std::to_string(tempos.back()->microsecondsPerQuarter)) +
             ")");
  expect(!reverbs.empty() && reverbs.back()->delayMilliseconds == 48.0 && reverbs.back()->leftGain == -0.5 &&
             reverbs.back()->feedback == 0.5 && reverbs.back()->send == 0.5,
         "CA should retain delay, signed volume, feedback, filter, and wet send");
}

void sourceVoiceScriptChangesFutureReleaseBehavior() {
  std::vector<u8> bytes(kAramSize);
  bytes[0] = 0xc0;
  const u16 descriptorRelative = 0x0200 - 3;
  bytes[1] = static_cast<u8>(descriptorRelative);
  bytes[2] = static_cast<u8>(descriptorRelative >> 8);
  bytes[3] = 4;
  bytes[4] = 3;
  bytes[5] = 0x40;
  bytes[6] = 0x80;
  bytes[7] = 0xde;
  const u16 scriptRelative = 0x0220 - 10;
  bytes[8] = static_cast<u8>(scriptRelative);
  bytes[9] = static_cast<u8>(scriptRelative >> 8);
  bytes[10] = 0x80;
  bytes[11] = 0xd0;

  const auto script = [&](u16 address, u16 row) {
    bytes[address] = 0xde;
    const u16 rowRelative = static_cast<u16>(row - static_cast<u16>(address + 3));
    bytes[address + 1] = static_cast<u8>(rowRelative);
    bytes[address + 2] = static_cast<u8>(rowRelative >> 8);
    bytes[address + 3] = 0xda;
    bytes[address + 4] = 1;
    bytes[address + 5] = 0xcb;
    bytes[address + 6] = 0xfc;
    bytes[address + 7] = 0xff;
  };
  bytes[0x0200] = 0;
  script(0x0201, 0x0300);
  script(0x0220, 0x0310);
  bytes[0x0304] = 2;
  bytes[0x0314] = 5;

  const PerformanceSequence performance = render(std::move(bytes));
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  const auto instruments = eventsOfType<InstrumentPerformanceEvent>(performance.tracks.front());
  expect(performance.diagnostics.empty() && notes.size() == 2 && notes[0]->durationTicks == 5 * 256 &&
             notes[1]->durationTicks == 8 * 256 && instruments.size() == 2 &&
             std::get<InstrumentIdentity>(instruments.back()->instrument).key == (kDirectInstrumentFlag | 0x0220),
         "source DE should select a directly bound voice script for future attacks, including that script's release "
         "delay and instrument row");
}

void zeroDurationNotesReuseTheDriverVoice() {
  std::vector<u8> bytes{
      0x04, 0x00, 0x40, 0x80,  // attack with the hardware gate disabled
      0x80,                    // same pitch: retain the existing voice
      0x04, 0x03, 0x80,        // same pitch: close it with a three-timer gate
      0xd0,
  };
  const PerformanceSequence performance = render(std::move(bytes));
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  expect(performance.diagnostics.empty() && notes.size() == 1 && notes.front()->header.tick == 0 &&
             notes.front()->durationTicks == 11 * 256 && !notes.front()->maximumDurationMilliseconds,
         "duration zero should reuse a matching hardware voice, and a later tempo-clocked note should close that "
         "attack");
}

void cbCharaEqualPriorityVoiceCannotStealAnotherTrack() {
  std::vector<u8> bytes(kAramSize);
  std::vector<u32> starts;
  for (u32 track = 0; track < 8; ++track) {
    const u32 start = track * 0x10;
    starts.push_back(start);
    std::ranges::copy(std::array<u8, 5>{4, 0, 0x40, 0x80, 0xe0}, bytes.begin() + start);
  }
  std::ranges::copy(std::array<u8, 6>{1, 0, 0x40, 0x80, 0x81, 0xe0}, bytes.begin() + starts.back());

  const PerformanceSequence performance = render(std::move(bytes), Version::CbChara, 0x30, std::move(starts));
  const auto first = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  const auto last = eventsOfType<NotePerformanceEvent>(performance.tracks.back());
  expect(first.size() == 1 && first.front()->durationTicks == std::numeric_limits<u32>::max() && last.size() == 1,
         "an equal-priority request should be rejected instead of stealing another track's hardware voice");
}

void fixedClockModeUsesTimerDurations() {
  std::vector<u8> bytes{
      0xd5, 0x04,
      0x04, 0x03, 0x40, 0x80,
      0xd0,
  };
  const PerformanceSequence performance = render(std::move(bytes));
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  expect(performance.diagnostics.empty() && notes.size() == 1 && notes.front()->header.tick == 0 &&
             notes.front()->durationTicks == std::numeric_limits<u32>::max() &&
             notes.front()->maximumDurationMilliseconds &&
             std::abs(*notes.front()->maximumDurationMilliseconds - 3 * 9.875) < 0.000001,
         "D5 mode bit 2 should move source waits and voice gates onto the fixed Timer 0 clock");
}

void scannerBuildsScriptedSynthModulation() {
  DriverFixture fixture;
  const ByteReader reader(SourceId{302}, fixture.data());
  const auto layout = findLayout(reader);
  expect(layout && layout->songListAddress == 0x1200 && layout->songHeaderAddress == 0x1300 &&
             layout->spcDirAddress == 0x2000 && layout->presetTableAddress == 0x1000 &&
             layout->panTableAddress == 0x1100 && layout->tracks.size() == 1 &&
             layout->tracks.front().startAddress == 0x1400,
         "MoriSnes signatures should recover the live song, relative tracks, presets, pan law, and DIR");

  const SessionSnapshot snapshot = scan(fixture.data());
  const Collection* collection = firstCollection(snapshot);
  const auto* bank = firstSoundBank(snapshot);
  const Instrument* instrument = bank == nullptr || bank->instruments.empty() ? nullptr : &bank->instruments.front();
  const Region* region = firstRegion(bank);

  expect(snapshot.diagnostics().empty() && collection != nullptr && collection->selection.sequence && bank != nullptr &&
             instrument != nullptr && instrument->identity && instrument->identity->key == 0x1500 && region != nullptr,
         "scanner output should bind the descriptor-address identity to a BRR-backed instrument");
  expect(region->modulation.vibrato && region->modulation.tremolo &&
             region->modulation.vibrato->depthMode == ModulationDepthMode::Fixed &&
             region->modulation.tremolo->depthMode == ModulationDepthMode::Fixed &&
             region->modulation.vibrato->delaySeconds &&
             std::abs(region->modulation.vibrato->delaySeconds->minimum - 4 * 0.009875) < 0.000001 &&
             std::abs(region->modulation.vibrato->rateHertz.minimum - 1.0 / (2 * 0.009875)) < 0.000001,
         "instrument mini-scripts should become fixed-clock vibrato and tremolo with their physical delay and rate "
         "(v=" +
             std::to_string(region->modulation.vibrato.has_value()) +
             ", t=" + std::to_string(region->modulation.tremolo.has_value()) +
             (region->modulation.vibrato
                  ? ", delay=" + std::to_string(region->modulation.vibrato->delaySeconds->minimum) +
                        ", rate=" + std::to_string(region->modulation.vibrato->rateHertz.minimum)
                  : std::string{}) +
             ")");
}

void inspectorSeeksInMidiTicks() {
  auto bytes = DriverFixture().data();
  bytes[0x1407] = 0x81;  // Replace the loop with a second note, four driver ticks after the first.
  bytes[0x1408] = 0xd0;  // Track end consumes no driver time.
  Session session;
  session.registerFormat(module());
  const auto source = session.addSource(SourceFile{.name = "MoriSnes seek.aram"}, std::move(bytes));
  session.scanPendingSources();
  const auto snapshot = session.snapshot();
  const auto* collection = firstCollection(snapshot);
  expect(collection != nullptr, "the Mori seek fixture should produce a collection");
  const auto playback = session.preparePlayback(collection->id, {});
  expect(playback.playable() && playback.timeline && playback.midi.size() >= 14 &&
             playback.midi[12] == 0 && playback.midi[13] == 96,
         "Mori playback should use 96 MIDI ticks per quarter note");

  const auto note = commandAnnotationAt(snapshot.sourceMap(), source, 0x1407).id;
  const auto end = commandAnnotationAt(snapshot.sourceMap(), source, 0x1408).id;
  expect(playback.timeline->firstTickFor(note) == 8 && playback.timeline->firstTickFor(end) == 16,
         "the inspector should seek to the second Mori note at MIDI tick 8 and track end at tick 16");
  const auto endHighlightsAt = [&](u64 tick) {
    return std::ranges::count(playback.timeline->overlapping(tick, tick), end, &SourcePlaybackSpan::annotation);
  };
  expect(endHighlightsAt(16) == 1 && endHighlightsAt(17) == 0,
         "a point highlight should last one MIDI tick when both source endpoints round to the same tick");
}

void shienDialectUsesItsDriverTimingAndPointers() {
  const DriverFixture fixture = DriverFixture::shien();
  const auto layout = findLayout(ByteReader(SourceId{305}, fixture.data()));
  expect(layout && layout->traits.version == Version::Shien && layout->spcDirAddress == 0x1100 &&
             layout->presetTableAddress == 0x1700 && layout->presetPitchHighAddress == 0x170a &&
             layout->panTableAddress == 0x1800,
         "Shien's relocated DIR, split pitch presets, and 21-step pan law should identify its driver dialect");

  const SessionSnapshot snapshot = scan(fixture.data());
  const Collection* collection = firstCollection(snapshot);
  const SoundBankAsset* bank = firstSoundBank(snapshot);
  const Region* region = firstRegion(bank);
  const auto* sequence = collection == nullptr || !collection->selection.sequence
                             ? nullptr
                             : snapshot.asset<SequenceProgramAsset>(*collection->selection.sequence);
  expect(snapshot.diagnostics().empty() && sequence != nullptr && bank != nullptr &&
             !bank->instruments.empty() && bank->instruments.front().identity &&
             bank->instruments.front().identity->key == 0x1500 && region != nullptr &&
             region->modulation.vibrato && region->modulation.tremolo &&
             std::abs(region->modulation.vibrato->delaySeconds->minimum - 4 * 0.0075) < 0.000001 &&
             std::abs(region->modulation.vibrato->rateHertz.minimum - 1.0 / (2 * 0.0075)) < 0.000001,
         "Shien's absolute percussion pointers and 7.5 ms voice-script modulation clock should produce its bank");

  const PerformanceSequence performance = SequenceVm().render(sequence->program);
  const PerformanceTrack& track = performance.tracks.front();
  const auto tempos = eventsOfType<TempoPerformanceEvent>(track);
  const auto masters = eventsOfType<MasterLevelPerformanceEvent>(track);
  const auto ranges = eventsOfType<PitchBendRangePerformanceEvent>(track);
  const auto bends = eventsOfType<PitchBendPerformanceEvent>(track);
  const auto sourceBend = std::ranges::find_if(
      bends, [](const PitchBendPerformanceEvent* bend) { return bend->layer == kPrimaryPitchBendLayer; });
  const auto notes = eventsOfType<NotePerformanceEvent>(track);
  const auto reverbs = eventsOfType<ReverbPerformanceEvent>(track);
  expect(performance.diagnostics.empty() && !tempos.empty() &&
             tempos.back()->microsecondsPerQuarter == 92'160'000u / 0x80 && !masters.empty() &&
             std::abs(masters.back()->linearGain - 66.0 / 256.0) < 0.000001 && !ranges.empty() &&
             ranges.back()->cents == 500 && sourceBend != bends.end() &&
             std::abs((*sourceBend)->semitones - 2.5) < 0.000001 &&
             notes.size() == 1 && notes.front()->durationTicks == 5 * 256 &&
             std::abs(notes.front()->key - 2.5) < 0.000001 && !reverbs.empty() &&
             reverbs.back()->delayMilliseconds == 48.0 && reverbs.back()->leftGain == -0.5 &&
             reverbs.back()->feedback == 0.5 && reverbs.back()->send == 0.5,
         "Shien's sparse command table should preserve tempo, master gain, pitch presets, bends, echo, notes, and "
         "the inert F7 operand");
}

void shinNekketsuMixerSelectsItsPhysicalClock() {
  const DriverFixture fixture = DriverFixture::shinNekketsu();
  const auto layout = findLayout(ByteReader(SourceId{306}, fixture.data()));
  expect(layout && layout->traits.version == Version::ShinNekketsu &&
             !layout->traits.absolutePercussionPointers && layout->traits.timerMilliseconds() == 7.5,
         "Shin Nekketsu's direct-write pan mixer should retain standard pointers while selecting its 7.5 ms clock");
}

void cbCharaUsesTheEarlySparseDialect() {
  const DriverFixture fixture = DriverFixture::cbChara();
  const DriverFixture combatribes = DriverFixture::cbChara(0x28);
  const auto layout = findLayout(ByteReader(SourceId{307}, fixture.data()));
  const auto combatribesLayout = findLayout(ByteReader(SourceId{308}, combatribes.data()));
  const SessionSnapshot snapshot = scan(fixture.data());
  const Region* region = firstRegion(firstSoundBank(snapshot));
  const double expectedUnityKey = 72.0 - 12.0 * std::log2(4286.0 / 4096.0) - 24.0;
  const PerformanceSequence performance = render({0xc7, 0x5a, 0xe0}, Version::CbChara, 0x30);
  const PerformanceSequence combatribesPerformance = render({0xc7, 0x7f, 0xe0}, Version::Combatribes, 0x28);
  const auto tempos = eventsOfType<TempoPerformanceEvent>(performance.tracks.front());
  const auto combatribesTempos = eventsOfType<TempoPerformanceEvent>(combatribesPerformance.tracks.front());

  expect(layout && layout->traits.version == Version::CbChara && layout->spcDirAddress == 0x2000 &&
             layout->panTableAddress == 0x1100 && layout->traits.timerMilliseconds() == 6.0 &&
             layout->traits.fixedClockMask == 0x08 && layout->traits.echoMask == 0x10 &&
             layout->traits.absolutePercussionPointers &&
             canonicalCommand(Version::CbChara, 0xd9) == 0xcb && isCommand(Version::CbChara, 0xf2) &&
             !isCommand(Version::CbChara, 0xf3) && region &&
             std::abs(region->unityKey - expectedUnityKey) < 0.000001 && tempos.size() == 1 &&
             tempos.back()->microsecondsPerQuarter == 409'600 && combatribesLayout &&
             combatribesLayout->traits.version == Version::Combatribes && combatribesTempos.size() == 1 &&
             combatribesTempos.back()->microsecondsPerQuarter == 483'779,
         "early sparse revisions should preserve their distinct clocks and tempo handlers");
}

void loopingVoicePreludeRemainsSeparateFromItsVibratoCycle() {
  DriverFixture fixture;
  std::vector<u8> bytes = fixture.data();
  const std::vector<u8> source{
      0xd6, 0x10,        // two-semitone source wheel
      0xdd, 0x7f,        // source bend before the attack
      0xc0, 0xf9, 0x00,  // melodic descriptor $1500
      0x02, 0x04, 0x40, 0x80,
      0xdd, 0x5d,  // source bend changes while the scripted offset is live
      0xd0,
  };
  std::ranges::copy(source, bytes.begin() + 0x1400);
  const std::vector<u8> script{
      0xde, 0xfc, 0x00,              // DSP row $1600
      0xc5, 0xd2, 0xd8, 0xfe, 0xda,  // attack at -2 semitones
      0x01,
      0xce, 0x05, 0xd9, 0x67, 0x01, 0xdc, 0xfe, 0xcf,  // five-step rise to +3/256
      0xce, 0x0a, 0xdc, 0xfa, 0x01, 0xcf,              // one-shot volume fade
      0x0a,
      0xce, 0x06, 0xd9, 0xf7, 0x01, 0xcf,
      0xce, 0x0c, 0xd9, 0x09, 0x01, 0xcf,
      0xce, 0x06, 0xd9, 0xf7, 0x01, 0xcf,
      0xcb, 0xeb, 0xff,  // repeat the 24-tick +/-54/256 cycle
  };
  std::ranges::copy(script, bytes.begin() + 0x1501);

  const SessionSnapshot snapshot = scan(std::move(bytes));
  const Collection* collection = firstCollection(snapshot);
  const auto* bank = firstSoundBank(snapshot);
  const auto* sequence = collection == nullptr || !collection->selection.sequence
                             ? nullptr
                             : snapshot.asset<SequenceProgramAsset>(*collection->selection.sequence);
  const Region* region = firstRegion(bank);
  expect(snapshot.diagnostics().empty() && sequence != nullptr && region != nullptr &&
             region->modulation.vibrato && region->modulation.vibrato->delaySeconds &&
             std::abs(region->modulation.vibrato->maxDepthCents - 54 * (100.0 / 256.0)) < 0.000001 &&
             std::abs(region->modulation.vibrato->delaySeconds->minimum - 26 * 0.009875) < 0.000001 &&
             std::abs(region->modulation.vibrato->rateHertz.minimum - 1.0 / (24 * 0.009875)) < 0.000001,
         "a looping script's vibrato should use only its steady cycle, not its one-shot attack ramp" +
             (region && region->modulation.vibrato
                  ? " (depth=" + std::to_string(region->modulation.vibrato->maxDepthCents) +
                        ", delay=" +
                        std::to_string(region->modulation.vibrato->delaySeconds
                                           ? region->modulation.vibrato->delaySeconds->minimum
                                           : -1.0) +
                        ", rate=" + std::to_string(region->modulation.vibrato->rateHertz.minimum) + ")"
                  : std::string{" (missing vibrato)"}));

  const PerformanceSequence performance = SequenceVm().render(sequence->program);
  const PerformanceTrack& track = performance.tracks.front();
  const auto notes = eventsOfType<NotePerformanceEvent>(track);
  const auto bends = eventsOfType<PitchBendPerformanceEvent>(track);
  const auto expressions = eventsOfType<ExpressionPerformanceEvent>(track);
  const auto faded = std::ranges::find_if(expressions, [](const ExpressionPerformanceEvent* expression) {
    return expression->header.tick == 15 * 0x20 &&
           std::abs(expression->linearGain - 140.0 / 210.0) < 0.000001;
  });
  expect(performance.diagnostics.empty() && !notes.empty() && track.automations.empty() &&
             hasPitchBend(bends, kPrimaryPitchBendLayer, 0, 2.0 * 127.0 / 128.0) &&
             hasPitchBend(bends, kPrimaryPitchBendLayer, 2 * 0x100, 2.0 * 93.0 / 128.0) &&
             hasPitchBend(bends, kVoiceScriptPitchLayer, 5 * 0x20, 515.0 / 256.0) &&
             faded != expressions.end(),
         "the fixed-clock voice prelude should remain additive to source bends and separate from its steady vibrato");
}

void preAttackFinePitchRemainsRelativeToTheSourceNote() {
  DriverFixture fixture;
  std::vector<u8> bytes = fixture.data();

  // Shopping District instrument $1400 applies D9 $88 before KON. The
  // hardware borrows into the inherited source note rather than clamping the
  // isolated script offset to zero.
  const std::vector<u8> script{
      0xde, 0xfc, 0x00,  // DSP row $1600
      0xd9, 0x88,        // -120/256 semitone, relative to the source note
      0xda,
      0xd0,
  };
  std::ranges::copy(script, bytes.begin() + 0x1501);
  bytes[0x1605] = 14;

  const SessionSnapshot snapshot = scan(std::move(bytes));
  const Region* region = firstRegion(firstSoundBank(snapshot));
  const double pitchTableCorrection = 12.0 * std::log2(4286.0 / 4096.0);
  const double expectedUnityKey = 72.0 - (14.0 - 120.0 / 256.0 + pitchTableCorrection);

  expect(snapshot.diagnostics().empty() && region != nullptr &&
             std::abs(region->unityKey - expectedUnityKey) < 0.000001,
         "pre-attack fine pitch should borrow into the inherited source note instead of tuning the region sharp" +
             (region ? " (unity=" + std::to_string(region->unityKey) + ")" : std::string{" (missing region)"}));
}

void physicalVoiceScriptsCanBoundNotes() {
  std::vector<u8> bytes(kAramSize);
  bytes[0] = 4;
  bytes[1] = 0;
  bytes[2] = 0x40;
  bytes[3] = 0xc0;
  const u16 descriptorRelative = 0x0200 - 6;
  bytes[4] = static_cast<u8>(descriptorRelative);
  bytes[5] = static_cast<u8>(descriptorRelative >> 8);
  bytes[6] = 0x80;
  bytes[7] = 0xd0;

  bytes[0x0200] = 0;
  bytes[0x0201] = 0xde;
  const u16 rowRelative = 0x0300 - 0x0204;
  bytes[0x0202] = static_cast<u8>(rowRelative);
  bytes[0x0203] = static_cast<u8>(rowRelative >> 8);
  bytes[0x0204] = 0xda;
  bytes[0x0205] = 5;
  bytes[0x0206] = 0xdb;
  bytes[0x0207] = 0xd0;
  bytes[0x0301] = 0x8f;
  bytes[0x0302] = 0xe0;
  bytes[0x0304] = 3;

  const PerformanceSequence performance = render(std::move(bytes));
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  expect(notes.size() == 1 && notes.front()->maximumDurationMilliseconds &&
             std::abs(*notes.front()->maximumDurationMilliseconds - 5 * 0.009875 * 1000.0) < 0.000001,
         "a voice script's fixed-clock DB should bound a duration-zero note independently of sequence tempo");
}

void physicalVoiceScriptsCanRetriggerNotes() {
  std::vector<u8> bytes(kAramSize);
  bytes[0] = 4;
  bytes[1] = 20;
  bytes[2] = 0x40;
  bytes[3] = 0xc0;
  const u16 descriptorRelative = 0x0200 - 6;
  bytes[4] = static_cast<u8>(descriptorRelative);
  bytes[5] = static_cast<u8>(descriptorRelative >> 8);
  bytes[6] = 0x80;
  bytes[7] = 0xd0;

  bytes[0x0200] = 0;
  bytes[0x0201] = 0xde;
  const u16 rowRelative = 0x0300 - 0x0204;
  bytes[0x0202] = static_cast<u8>(rowRelative);
  bytes[0x0203] = static_cast<u8>(rowRelative >> 8);
  bytes[0x0204] = 0xc5;
  bytes[0x0205] = 0xf0;
  bytes[0x0206] = 0xda;
  bytes[0x0207] = 2;
  bytes[0x0208] = 0xdb;
  bytes[0x0209] = 1;
  bytes[0x020a] = 0xdc;
  bytes[0x020b] = 0xf0;
  bytes[0x020c] = 0xd8;
  bytes[0x020d] = 1;
  bytes[0x020e] = 0xda;
  bytes[0x020f] = 3;
  bytes[0x0210] = 0xdb;
  bytes[0x0211] = 0xd0;
  bytes[0x0301] = 0x8f;
  bytes[0x0302] = 0xe0;

  const PerformanceSequence performance = render(std::move(bytes));
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  const auto bends = eventsOfType<PitchBendPerformanceEvent>(performance.tracks.front());
  const auto resets = std::ranges::count_if(bends, [](const PitchBendPerformanceEvent* bend) {
    return bend->layer == kVoiceScriptPitchLayer && bend->semitones == 0.0;
  });
  expect(performance.diagnostics.empty() && notes.size() == 2 && notes[0]->header.tick == 0 &&
             notes[0]->maximumDurationMilliseconds &&
             std::abs(*notes[0]->maximumDurationMilliseconds - 2 * 9.875) < 0.000001 &&
             notes[1]->header.tick == 3 * 0x20 && notes[1]->maximumDurationMilliseconds &&
             std::abs(*notes[1]->maximumDurationMilliseconds - 3 * 9.875) < 0.000001 &&
             std::abs(notes[1]->key - notes[0]->key - 1.0) < 0.000001 &&
             std::abs(notes[1]->linearVelocity - 0.5 * 224.0 / 240.0) < 0.000001 && resets == 2,
         "hardware voice scripts should preserve repeated KON/KOFF envelope attacks, pitch, volume, and fixed-clock "
         "timing");
}

void liveSongSelectionAndHardwareSoundEffectsAreRecovered() {
  DriverFixture fixture;
  std::vector<u8> pending = fixture.data();
  pending[0x1204] = 0x20;
  pending[0x1205] = 0x13;
  pending[0x1320] = 0;
  const u16 trackRelative = static_cast<u16>(0x1400 - 0x1323);
  pending[0x1321] = static_cast<u8>(trackRelative);
  pending[0x1322] = static_cast<u8>(trackRelative >> 8);
  pending[0x1323] = 0xff;
  pending[0xf4] = 2;
  const auto pendingLayout = findLayout(ByteReader(SourceId{303}, pending));
  expect(pendingLayout && pendingLayout->songIndex == 2 && pendingLayout->songHeaderAddress == 0x1320,
         "a pending positive CPU command should select its real song slot instead of stale slot one");

  std::vector<u8> sfx = fixture.data();
  for (u32 track = 0; track < kTrackCount; ++track) {
    sfx[0x0212 + track] = 0xff;
  }
  sfx[0x38] = 0x15;
  sfx[0x3a] = 0x7f;
  sfx[0x3b] = 0x10;
  sfx[0x122a] = 0x00;
  sfx[0x122b] = 0x17;
  sfx[0x1700] = 0xe8;
  sfx[0x1701] = 0;
  sfx[0x1702] = 0xfc;
  sfx[0x1703] = 0;
  sfx[0x1704] = 0xff;
  sfx[0x1800] = 0xde;
  sfx[0x1801] = 0xfd;
  sfx[0x1802] = 0;
  sfx[0x1803] = 0xc5;
  sfx[0x1804] = 0xf0;
  sfx[0x1805] = 0xd7;
  sfx[0x1806] = 0x2e;
  sfx[0x1807] = 0xda;
  sfx[0x1808] = 5;
  sfx[0x1809] = 0xd9;
  sfx[0x180a] = 0x40;
  sfx[0x180b] = 0xdc;
  sfx[0x180c] = 0xf0;
  sfx[0x180d] = 2;
  sfx[0x180e] = 0xdb;
  sfx[0x180f] = 0xd0;
  sfx[0x1900] = 0;
  sfx[0x1901] = 0x8f;
  sfx[0x1902] = 0xe0;

  const ByteReader reader(SourceId{304}, sfx);
  const auto sfxLayout = findLayout(reader);
  expect(sfxLayout && sfxLayout->songIndex == 0x15 && sfxLayout->tracks.empty() &&
             sfxLayout->sfxVoices.size() == 1 && sfxLayout->sfxVoices.front().scriptAddress == 0x1800,
         "the last hardware-only command should recover its direct voice script after source tracks end");
  SequenceParse parsed = decodeSequence(RetainedSource::copyOf(reader), *sfxLayout, AssetId{400});
  sfx = std::vector<u8>{};
  const PerformanceSequence performance = SequenceVm().render(parsed.program);
  const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
  const auto instruments = eventsOfType<InstrumentPerformanceEvent>(performance.tracks.front());
  const auto expressions = eventsOfType<ExpressionPerformanceEvent>(performance.tracks.front());
  const auto bends = eventsOfType<PitchBendPerformanceEvent>(performance.tracks.front());
  expect(performance.diagnostics.empty() && notes.size() == 1 && notes.front()->maximumDurationMilliseconds &&
             std::abs(*notes.front()->maximumDurationMilliseconds - 7 * 9.875) < 0.000001 && instruments.size() == 1 &&
             std::get<InstrumentIdentity>(instruments.front()->instrument).key == (kDirectInstrumentFlag | 0x1800) &&
             performance.tracks.front().automations.empty() &&
             hasPitchBend(bends, kVoiceScriptPitchLayer, 5 * 0x20, 0.25) && expressions.size() == 2 &&
             expressions.front()->header.tick == 0 && expressions.front()->linearGain == 1.0 &&
             expressions.back()->header.tick == 5 * 0x20 &&
             std::abs(expressions.back()->linearGain - 224.0 / 240.0) < 0.000001,
         "a hardware-only sound effect should render its fixed-clock voice, direct scripted instrument, and finite "
         "pitch/volume script");
}

}  // namespace

void runMoriSnesModuleTests() {
  expectScanSharesPlaybackSource(module(), DriverFixture().data());
  eventTimingAndAuditedCommandsRenderPhysically();
  zeroDurationNotesReuseTheDriverVoice();
  cbCharaEqualPriorityVoiceCannotStealAnotherTrack();
  fixedClockModeUsesTimerDurations();
  sourceVoiceScriptChangesFutureReleaseBehavior();
  scannerBuildsScriptedSynthModulation();
  inspectorSeeksInMidiTicks();
  shinNekketsuMixerSelectsItsPhysicalClock();
  cbCharaUsesTheEarlySparseDialect();
  shienDialectUsesItsDriverTimingAndPointers();
  loopingVoicePreludeRemainsSeparateFromItsVibratoCycle();
  preAttackFinePitchRemainsRelativeToTheSourceNote();
  physicalVoiceScriptsCanBoundNotes();
  physicalVoiceScriptsCanRetriggerNotes();
  liveSongSelectionAndHardwareSoundEffectsAreRecovered();
}
