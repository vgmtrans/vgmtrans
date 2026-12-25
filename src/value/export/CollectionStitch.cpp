/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "value/export/CollectionStitch.h"

#include "value/export/CollectionBinding.h"
#include "value/export/ExportDiagnostics.h"
#include "value/export/midi/MidiExporter.h"
#include "value/export/midi/ModulationAnalysis.h"
#include "value/export/midi/PerformanceMidiRenderer.h"
#include "value/export/synth/ModulationScaling.h"
#include "value/export/synth/SynthExportData.h"
#include "value/model/SessionSnapshot.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>

namespace vgmtrans::core {

namespace {

constexpr u32 kDefaultPpqn = 48;
constexpr u32 kMaximumPpqn = 1920;

struct StitchPart {
  std::shared_ptr<const PreparedCollection> prepared;
  std::reference_wrapper<const ResolvedPerformance> performance;
  u64 startTick = 0;
};

void append(std::vector<Diagnostic>& destination, const std::vector<Diagnostic>& source) {
  destination.insert(destination.end(), source.begin(), source.end());
}

void fail(CollectionStitchResult& result, std::string message) {
  const Diagnostic diagnostic = exportError(std::move(message));
  result.midi.diagnostics.push_back(diagnostic);
  result.soundFont.diagnostics.push_back(diagnostic);
}

void mergeModulationUsage(MidiModulationUsage& destination, const MidiModulationUsage& source) {
  destination.vibratoDepth = std::max(destination.vibratoDepth, source.vibratoDepth);
  destination.vibratoRate = std::max(destination.vibratoRate, source.vibratoRate);
  destination.tremoloDepth = std::max(destination.tremoloDepth, source.tremoloDepth);
  destination.tremoloRate = std::max(destination.tremoloRate, source.tremoloRate);
}

[[nodiscard]] std::optional<StitchPart> preparePart(
    CollectionId collection, const SessionSnapshot& snapshot, const ExportRequest& request,
    u32 firstBank, std::vector<Diagnostic>& diagnostics) {
  auto binding = bindCollection(snapshot, collection);
  append(diagnostics, binding.diagnostics);
  if (!binding.collection) {
    return std::nullopt;
  }
  const auto& bound = *binding.collection;
  if (!bound.hasSequence()) {
    diagnostics.push_back(exportError("A stitched collection does not contain a sequence"));
    return std::nullopt;
  }
  if (bound.soundBanks().empty()) {
    diagnostics.push_back(exportError("A stitched collection does not contain instruments"));
    return std::nullopt;
  }

  auto prepared = std::make_shared<PreparedCollection>(std::move(*binding.collection), CollectionPreparationOptions{
      .sequence = request.sequence,
      .instruments = {.dynamicEnvelopes = request.dynamicEnvelopes == DynamicEnvelopePolicy::InstrumentVariants,
                      .signedStereo = true,
                      .onlyUsedInstruments = request.exportOnlyUsedInstruments,
                      .firstBank = firstBank},
      .modulationConversion = request.modulationConversion,
      .modulationScaling = request.modulationScaling,
  });
  const auto* performance = prepared->performance();
  if (!performance) {
    append(diagnostics, prepared->diagnostics);
    return std::nullopt;
  }
  if (!performance->valid()) {
    append(diagnostics, performance->performance().diagnostics);
    return std::nullopt;
  }
  return StitchPart{.prepared = std::move(prepared), .performance = *performance};
}

void appendInitialChannelState(MidiTrack& track, u64 tick, u8 channel, u16 bank, bool writeBankLsb) {
  constexpr u16 defaultVolume = 100u << 7;
  constexpr u16 defaultExpression = 127u << 7;
  constexpr u8 defaultSoundController = 64;

  track.events.push_back(midi::controller(tick, channel, MidiController::PolyMode, 0));
  track.events.push_back(midi::bankSelect(tick, channel, bank, writeBankLsb));
  track.events.push_back(midi::programChange(tick, channel, 0));
  midi::appendController14(track, tick, channel, MidiController::ChannelVolume, defaultVolume);
  track.events.push_back(midi::controller(tick, channel, MidiController::Pan, 64));
  midi::appendController14(track, tick, channel, MidiController::Expression, defaultExpression);
  track.events.push_back(midi::controller(tick, channel, MidiController::Reverb, 0));
  midi::appendRpn(track, tick, channel, 0, 1, 8192, 8);
  midi::appendRpn(track, tick, channel, 0, 2, 8192, 8);
  midi::appendRpn(track, tick, channel, 0, 0, 2u << 7);
  track.events.push_back(midi::pitchBend(tick, channel, 0));
  track.events.push_back(midi::controller(tick, channel, MidiController::Modulation, 0));
  track.events.push_back(midi::controller(tick, channel, MidiController::VibratoRate, defaultSoundController));
  track.events.push_back(midi::controller(tick, channel, MidiController::VibratoDelay, defaultSoundController));
  track.events.push_back(midi::controller(tick, channel, MidiController::TremoloDepth, 0));
  track.events.push_back(midi::controller(tick, channel, MidiController::TremoloRate, defaultSoundController));
  track.events.push_back(midi::controller(tick, channel, MidiController::TremoloDelay, defaultSoundController));
  track.events.push_back(midi::controller(tick, channel, MidiController::Portamento, 0));
  midi::appendController14(track, tick, channel, MidiController::PortamentoTime, 0, true);
  track.events.push_back(midi::controller(tick, channel, MidiController::PortamentoControl, 0));
  track.events.push_back(midi::controller(tick, channel, MidiController::Legato, 0));
}

[[nodiscard]] u32 normalizedPpqn(u32 ppqn) {
  return ppqn == 0 ? kDefaultPpqn : ppqn;
}

[[nodiscard]] u32 commonPpqn(const std::vector<StitchPart>& parts) {
  u32 common = 0;
  for (const auto& part : parts) {
    const u32 ppqn = normalizedPpqn(part.performance.get().performance().timebase.midiDivision());
    if (common == 0) {
      common = ppqn;
      continue;
    }
    const u64 multiple = std::lcm<u64>(common, ppqn);
    common = multiple <= kMaximumPpqn ? static_cast<u32>(multiple) : std::max(common, ppqn);
  }
  return normalizedPpqn(common);
}

[[nodiscard]] std::optional<u64> scaled(u64 tick, u32 sourcePpqn, u32 targetPpqn) {
  const u64 whole = tick / sourcePpqn;
  const u64 fraction = ((tick % sourcePpqn) * targetPpqn + sourcePpqn / 2) / sourcePpqn;
  if (whole > (std::numeric_limits<u64>::max() - fraction) / targetPpqn) {
    return std::nullopt;
  }
  return whole * targetPpqn + fraction;
}

[[nodiscard]] u64 eventEnd(const MidiEvent& event) {
  const auto* note = std::get_if<NoteDuration>(&event.payload);
  return addTicks(event.tick, note != nullptr ? note->duration : 0);
}

[[nodiscard]] bool retime(MidiEvent& event, u32 sourcePpqn, u32 targetPpqn, u64 start) {
  const auto tick = scaled(event.tick, sourcePpqn, targetPpqn);
  if (!tick || *tick > std::numeric_limits<u64>::max() - start) {
    return false;
  }
  if (auto* note = std::get_if<NoteDuration>(&event.payload)) {
    const auto end = scaled(eventEnd(event), sourcePpqn, targetPpqn);
    if (!end || *end < *tick || *end - *tick > std::numeric_limits<u32>::max()) {
      return false;
    }
    note->duration = static_cast<u32>(*end - *tick);
  }
  event.tick = *tick + start;
  return true;
}

[[nodiscard]] std::optional<MidiSequence> composeMidi(std::vector<StitchPart>& parts,
                                                      const ExportRequest& request,
                                                      const MidiModulationUsage& modulationUsage) {
  MidiSequence midi;
  midi.timebase.ppqn = commonPpqn(parts);
  const auto& midiOptions = request.sequence.midi;
  midi.bankSelectStyle = midiOptions.bankSelectStyle;
  u64 cursor = 0;
  for (size_t partIndex = 0; partIndex < parts.size(); ++partIndex) {
    auto& part = parts[partIndex];
    part.startTick = cursor;
    auto partMidi = renderMidiSequence(part.performance.get(), midiOptions,
                                      request.modulationConversion, &part.prepared->modulation);
    applyMidiModulationScaling(partMidi, modulationUsage, request.modulationScaling);
    const u32 sourcePpqn = normalizedPpqn(partMidi.timebase.ppqn);
    u64 end = 0;
    std::unordered_set<u8> initializedPorts;
    for (size_t trackIndex = 0; trackIndex < partMidi.tracks.size(); ++trackIndex) {
      auto& track = partMidi.tracks[trackIndex];
      // The renderer assigns tracks in fixed port/channel order for every part.
      const auto assignment = midiChannelAssignment(trackIndex, midiOptions);
      const auto port = midiOptions.writePortMetaEvents ? static_cast<u8>(std::min<size_t>(assignment.port, 255)) : u8{0};
      if (trackIndex == midi.tracks.size()) {
        auto& destination = midi.tracks.emplace_back();
        destination.name = "Port " + std::to_string(assignment.port + 1) + ", Channel " +
                           std::to_string(assignment.channel + 1);
        if (midiOptions.writePortMetaEvents) {
          destination.events.push_back(midi::meta(0, 0x21, {port}, -5));
        }
      }
      auto& destination = midi.tracks[trackIndex];
      if (partIndex != 0) {
        const size_t firstReset = destination.events.size();
        if (trackIndex == 0) {
          destination.events.push_back(midi::meta(cursor, 0x51, {0x07, 0xa1, 0x20}));  // 120 BPM
          destination.events.push_back(midi::meta(cursor, 0x58, {4, 2, 24, 8}));  // 4/4
        }
        // Reset port-wide volume once, before any explicit volume on that port.
        if (initializedPorts.insert(port).second) {
          destination.events.push_back(midi::masterVolume(cursor, 16383));
        }
        const bool hasChannelEvents = std::ranges::any_of(track.events, [](const MidiEvent& event) {
          return std::visit([](const auto& payload) { return requires { payload.channel; }; }, event.payload);
        });
        if (hasChannelEvents) {
          const u16 bank = static_cast<u16>(part.performance.get().bankMapping().at(0));
          appendInitialChannelState(destination, cursor, assignment.channel, bank,
                                    midiOptions.bankSelectStyle == MidiBankSelectStyle::MsbAndLsb);
        }
        for (size_t index = firstReset; index < destination.events.size(); ++index) {
          destination.events[index].stitchOrder = partIndex * 2 - 1;
        }
      }
      end = std::max(end, track.endTick);
      for (auto& event : track.events) {
        if (const auto* meta = std::get_if<MidiMetaMessage>(&event.payload); meta && meta->type == 0x21) {
          continue;
        }
        end = std::max(end, eventEnd(event));
        if (!retime(event, sourcePpqn, midi.timebase.ppqn, cursor)) {
          return std::nullopt;
        }
        event.stitchOrder = partIndex * 2;
        destination.events.push_back(std::move(event));
      }
    }
    append(midi.diagnostics, partMidi.diagnostics);
    const auto duration = scaled(end, sourcePpqn, midi.timebase.ppqn);
    if (!duration || *duration > std::numeric_limits<u64>::max() - cursor) {
      return std::nullopt;
    }
    cursor += *duration;
  }
  for (auto& track : midi.tracks) {
    track.endTick = cursor;
  }
  return midi;
}

}  // namespace

CollectionStitchResult stitchCollections(const SessionSnapshot& snapshot, const SourceStore& sources,
                                         std::span<const CollectionId> collections, const ExportRequest& request) {
  CollectionStitchResult result{
      .midi = Artifact{.filename = "stitched-collections.mid", .mediaType = "audio/midi"},
      .soundFont = Artifact{.filename = "stitched-collections.sf2", .mediaType = "audio/soundfont"},
  };
  if (collections.size() < 2) {
    fail(result, "At least two collections are required for stitched export");
    return result;
  }

  std::vector<StitchPart> parts;
  parts.reserve(collections.size());
  std::vector<SynthBankSelection> synthBanks;
  std::vector<const SamplePoolAsset*> samples;
  std::unordered_set<AssetId> includedSamples;
  MidiModulationUsage modulationUsage;
  u32 nextBank = 0;
  for (const CollectionId collection : collections) {
    if (const auto previous = std::ranges::find(parts, collection, [](const StitchPart& part) {
          return part.prepared->id;
        }); previous != parts.end()) {
      parts.push_back(*previous);
      continue;
    }
    auto prepared = preparePart(collection, snapshot, request, nextBank, result.midi.diagnostics);
    if (!prepared) {
      result.soundFont.diagnostics = result.midi.diagnostics;
      return result;
    }
    auto& part = *prepared;
    const auto& performance = part.performance.get();
    nextBank = performance.nextBank();
    mergeModulationUsage(modulationUsage, part.prepared->modulationUsage);
    auto selected = selectSynthBanks(performance);
    synthBanks.insert(synthBanks.end(), std::make_move_iterator(selected.begin()), std::make_move_iterator(selected.end()));
    for (const auto* pool : part.prepared->samplePools) {
      if (includedSamples.insert(pool->metadata.id).second) {
        samples.push_back(pool);
      }
    }
    parts.push_back(std::move(part));
  }

  auto midi = composeMidi(parts, request, modulationUsage);
  if (!midi) {
    fail(result, "Stitched MIDI timeline exceeds the supported tick range");
    return result;
  }
  result.midi.bytes = encodeMidiFile(*midi);
  append(result.midi.diagnostics, midi->diagnostics);

  auto soundFont = buildSoundFont2(
      SynthExportInput{
          .name = "Stitched Collections",
          .soundBanks = std::move(synthBanks),
          .samplePools = samples,
          .filterSamplesToReferencedInstruments = request.exportOnlyUsedInstruments,
          .midiModulationUsage = &modulationUsage,
          .modulationScaling = request.modulationScaling,
          .modulationConversion = request.modulationConversion,
          .sampleFiltering = request.sampleFiltering,
      },
      sources);
  result.soundFont.bytes = std::move(soundFont.bytes);
  result.soundFont.diagnostics = result.midi.diagnostics;
  append(result.soundFont.diagnostics, soundFont.diagnostics);

  result.parts.reserve(parts.size());
  for (const auto& part : parts) {
    auto& exportedPart = result.parts.emplace_back(CollectionStitchPart{
        .collection = part.prepared->id,
        .startTick = part.startTick,
    });
    for (const auto& [source, target] : part.performance.get().bankMapping()) {
      exportedPart.banks.push_back({source, target});
    }
  }
  return result;
}

}  // namespace vgmtrans::core
