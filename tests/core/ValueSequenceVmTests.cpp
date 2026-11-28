/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "../MidiTestSupport.h"
#include "../TestSupport.h"
#include "DiagnosticTestSupport.h"
#include "SequenceTestSupport.h"

#include "../PerformanceTestSupport.h"
#include "value/validation/SequenceValidation.h"

#include <algorithm>
#include <array>
#include <limits>

using namespace vgmtrans::core;

namespace {

void sequenceVmExecutesSourceCommandsAndStopsAtPlayOnceLoop() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .streams = {{.channels = {7}}},
      .startAddress = Address{0},
  };

  const std::array<u8, 2> programBytes{0x80, 0x05};
  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x02, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, programBytes.size()), programBytes);
  track.commands.back().annotation = SourceAnnotationId{10};
  const CommandId noteCommandId = addProbeCommand(track, Address{2}, probeRange(2, noteBytes.size()), noteBytes);
  track.commands.back().annotation = SourceAnnotationId{11};
  addProbeCommand(track, Address{5}, probeRange(5, jumpBytes.size()), jumpBytes);
  track.commands.back().annotation = SourceAnnotationId{12};
  addProbeCommand(track, Address{8}, probeRange(8, endBytes.size()), endBytes);
  track.commands.back().annotation = SourceAnnotationId{13};

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(),
         "sequence VM should render the probe sequence without diagnostics" +
             (performance.diagnostics.empty() ? std::string{} : ": " + performance.diagnostics.front().message));
  expect(performance.tracks.size() == 1, "sequence VM should render one performance track");
  const PerformanceTrack& renderedTrack = performance.tracks[0];
  expect(renderedTrack.id == TrackId{0} && renderedTrack.sourceTrackNumber == 7,
         "performance track should use positional identity while preserving its source track number");
  expect(renderedTrack.endTick == 12,
         "default play-once loop policy should stop at the first repeated command; end tick was " +
             std::to_string(renderedTrack.endTick));
  expect(renderedTrack.events.size() == 2, "VM should emit program and note events before the loop repeats");

  const auto* instrument = std::get_if<InstrumentPerformanceEvent>(&renderedTrack.events[0]);
  expect(instrument != nullptr && std::get<InstrumentAddress>(instrument->instrument).program == 5,
         "program command should emit a target-neutral instrument event");
  expect(instrument->header.sourceCommand == SourceCommandRef{TrackId{0}, CommandId{0}} && instrument->header.tick == 0,
         "instrument event should link to the source command and tick");

  const auto* note = std::get_if<NotePerformanceEvent>(&renderedTrack.events[1]);
  expect(note != nullptr, "note command should emit a target-neutral note event");
  expect(note->key == 64.0 && note->linearVelocity == 0.5 && note->durationTicks == 12,
         "note event should use driver state and config context while staying MIDI-neutral");
  expect(note->header.sourceCommand == SourceCommandRef{TrackId{0}, noteCommandId} &&
             note->header.sourceCommand != instrument->header.sourceCommand && note->header.tick == 0,
         "note event should link back to the source command that emitted it");
  auto movedNote = note->header;
  movedNote.track = TrackId{8};
  expect(movedNote.sourceCommand == note->header.sourceCommand && movedNote.sourceCommand.track != movedNote.track,
         "moving a performance event should preserve its original command");

  expect(performance.sourceSpans ==
             std::vector<SourcePlaybackSpan>{
                 {.annotation = SourceAnnotationId{10}, .beginTick = 0, .endTick = 1},
                 {.annotation = SourceAnnotationId{11}, .beginTick = 0, .endTick = 12},
             },
         "source timeline should preserve point and note durations while trimming the final loop boundary");
}

void sequenceVmRoutesOneStreamAcrossIndependentChannels() {
  struct ChannelState {
    int key = 60;
  };
  struct StreamState {
    explicit StreamState(const SequenceProgram& source)
        : tempo(source.behavior.initialTempoMicrosecondsPerQuarter) {}
    void beginSection(bool) { ++entries; }
    u32 tempo;
    u32 entries = 0;
    u32 notes = 0;
  };
  struct Playback : SequencePlayback<ChannelState, StreamState> {
    void beginSection(bool first) {
      expect(first, "a standalone stream should enter its initial section");
      out.instrument(0, 7);
    }
    void note() {
      out.noteOn(track.key++, 1.0);
      ++stream.notes;
    }
    void release() { out.noteOff(track.key - 1); }
    void tempo() { out.tempo(stream.tempo + stream.notes + stream.entries); }
  };
  TrackProgram track{.streams = {{.channels = {4, 9}}}, .startAddress = Address{0}};
  auto add = [&](std::optional<u32> channel, u32 delay, void (Playback::*method)()) {
    const auto index = static_cast<u32>(track.commands.size());
    appendTestCommand(track, Address{index}, 0, {}, 9u, CommandFlow::fallthroughTo(Address{index + 1}),
                      SourceAnnotationId{index});
    track.commands.back().execution = {
        .body = detail::makeCommandBody<Playback>(method), .channel = channel, .delayTicks = delay};
  };
  add(9, 5, &Playback::note);
  add(4, 0, &Playback::note);
  add(99, 2, &Playback::note);  // An absent channel still consumes its source delta.
  add(9, 4, &Playback::release);
  add(4, 3, &Playback::release);
  add({}, 0, &Playback::tempo);  // Source channel metadata must not route global commands.
  track.commands.back().flow = CommandFlow::end(Address{6});
  const SequenceProgram program{.runtime = makeCompiledRuntime<Playback>(), .tracks = {track}};
  expect(program.streamCount() == 1 && validateSequenceProgram(program).empty(),
         "one execution stream should declare two independent output channels");
  const auto performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty() && performance.tracks.size() == 2 && performance.sourceSpans.size() == 6,
         "routed commands should execute and receive source spans once per stream");
  for (size_t i = 0; i < 2; ++i) {
    const auto& output = performance.tracks[i];
    const auto& initial = std::get<InstrumentPerformanceEvent>(output.events[0]);
    const auto& note = std::get<NotePerformanceEvent>(output.events[1]);
    expect(initial.header.tick == 0 && note.header.tick == 5 && note.key == 60 &&
               note.durationTicks == (i == 0 ? 9 : 6) && output.endTick == 14,
           "channels should initialize before the first delay and keep note state and releases independent");
    expect(note.header.sourceCommand == SourceCommandRef{TrackId{0}, CommandId{i == 0 ? 1u : 0u}},
           "channel output should retain its shared stream's source command");
  }
  expect(std::get<TempoPerformanceEvent>(performance.tracks[0].events.back()).microsecondsPerQuarter == 500003,
         "stream state should initialize and enter once before routed commands execute");
}

void sequenceVmTimesCommandsThatEmitNoPerformanceEvents() {
  constexpr u32 waitTicks = 1u << 24;
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .execute = [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter&,
                            VmApi&) { return command.address.value == 0 ? Effects::wait(waitTicks) : Effects{}; },
  };
  TrackProgram track{.startAddress = Address{0}};
  appendTestCommand(track, Address{0}, 0, {}, {}, CommandFlow::fallthroughTo(Address{1}), SourceAnnotationId{20});
  appendTestCommand(track, Address{1}, 0, {}, 6u, CommandFlow::end(Address{2}), SourceAnnotationId{21});
  const SequenceProgram program{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.tracks[0].events.empty(),
         "eventless source-timeline fixture should not invent musical performance events");
  expect(performance.sourceSpans ==
             std::vector<SourcePlaybackSpan>{
                 {.annotation = SourceAnnotationId{20}, .beginTick = 0, .endTick = waitTicks},
                 {.annotation = SourceAnnotationId{21}, .channel = 6, .beginTick = waitTicks, .endTick = waitTicks + 1},
             },
         "source timeline should preserve eventless command timing and semantic channels");
}

void sequenceVmPreservesPitchMotionThroughNoteRelease() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .execute =
                  [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out, VmApi&) {
                    if (command.address.value != 0) {
                      return Effects{};
                    }
                    const PerformanceNoteId note = out.note(60, 1.0, 2);
                    out.pitchSlide(note, 60, 64, 4);
                    return Effects::wait(8);
                  },
  };
  TrackProgram track{.startAddress = Address{0}};
  appendTestCommand(track, Address{0}, 0, {}, {}, CommandFlow::fallthroughTo(Address{1}));
  appendTestCommand(track, Address{1}, 0, {}, {}, CommandFlow::end(Address{2}));

  const PerformanceSequence performance = SequenceVm().render(SequenceProgram{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  });
  expect(performance.tracks[0].automations.size() == 1 && performance.tracks[0].automations[0].realization.endTick == 4,
         "sequence finalization should preserve pitch motion beyond note-off for a sounding release tail");
}

void sequenceVmReplaysInfiniteLoopsWhenRequested() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x00, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, jumpBytes.size()), jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm(SequenceVmOptions{
                                                         .loopPolicy = LoopPolicy::PlayOnce,
                                                         .sequenceLoops = 2,
                                                     })
                                              .render(program);
  expect(performance.diagnostics.empty(), "configured loop-count fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 36, "two requested loop repeats should produce three playthroughs");
  for (u64 tick : {0ULL, 12ULL, 24ULL}) {
    expect(countProbeNotesAt(performance.tracks[0], tick) == 1,
           "configured loop-count fixture should emit a note at tick " + std::to_string(tick));
  }
}

void sequenceVmStopsDeclaredLoopBeforeTargetReplay() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 2> programBytes{0x80, 0x05};
  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> loopBytes{0xfb, 0x00, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, programBytes.size()), programBytes);
  addProbeCommand(track, Address{2}, probeRange(2, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{5}, probeRange(5, loopBytes.size()), loopBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence playOnce = SequenceVm().render(program);
  expect(playOnce.diagnostics.empty(), "declared-loop fixture should not report diagnostics");
  expect(playOnce.tracks[0].endTick == 12, "declared-loop should stop at the loop command by default");
  expect(playOnce.tracks[0].events.size() == 2,
         "declared-loop should not replay target setup events when no loops are requested");

  const PerformanceSequence oneLoop = SequenceVm(SequenceVmOptions{
                                                     .loopPolicy = LoopPolicy::PlayOnce,
                                                     .sequenceLoops = 1,
                                                 })
                                          .render(program);
  expect(oneLoop.tracks[0].endTick == 24, "declared-loop should honor one requested loop repeat");
  expect(countProbeNotesAt(oneLoop.tracks[0], 0) == 1 && countProbeNotesAt(oneLoop.tracks[0], 12) == 1,
         "declared-loop should replay the target only while loop budget remains");
}

void sequenceVmPreservesLoopsWithCommandDelays() {
  const SequenceProgramConfig config = probeSequenceConfig();
  for (const auto semantics : {JumpSemantics::DeclaredLoop, JumpSemantics::LoopCandidate, JumpSemantics::Normal}) {
    TrackProgram track{.streams = {{.channels = {7, 9}}}, .startAddress = Address{0}};
    const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
    const std::array<u8, 3> loopBytes{0xfb, 0x00, 0x00};
    const CommandId noteCommand = addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
    track.commands.back().execution.channel = 9;
    track.commands.back().execution.delayTicks = 3;
    const CommandId loopCommand = addProbeCommand(track, Address{3}, probeRange(3, loopBytes.size()), loopBytes);
    track.commands.back().execution.delayTicks = 5;
    track.commands.back().flow.defaultTransition.jumpSemantics = semantics;
    const SequenceProgram program{
        .runtime = probeSequenceRuntime(),
        .timebase = config.timebase,
        .behavior = config.behavior,
        .tracks = {track},
    };
    const auto preserved = SequenceVm(LoopPolicy::Preserve).render(program);
    expect(preserved.diagnostics.empty(), "preserved loop with command delays should not report diagnostics");
    for (const auto& channel : preserved.tracks) {
      const auto* start = probeMarkerAt(channel, "Loop Start", 0);
      const auto* end = probeMarkerAt(channel, "Loop End", 20);
      expect(channel.endTick == 20 && start && start->header.sourceCommand.id == noteCommand && end &&
                 end->header.sourceCommand.id == loopCommand,
             "every channel should preserve the whole loop, including delays before its first and last commands");
    }
    const auto repeated = SequenceVm({.loopPolicy = LoopPolicy::PlayOnce, .sequenceLoops = 1}).render(program);
    expect(repeated.diagnostics.empty() && repeated.tracks[0].endTick == 40 && repeated.tracks[1].endTick == 40 &&
               countProbeNotesAt(repeated.tracks[1], 3) == 1 && countProbeNotesAt(repeated.tracks[1], 23) == 1,
           "repeating a shared stream should consume each command delay once per pass");
  }
}

void sequenceVmLoopCandidateRequiresVisitedDestination() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{10},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpToStartBytes{0xfc, 0x00, 0x00};
  const std::array<u8, 3> jumpToBodyBytes{0xfc, 0x00, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, jumpToStartBytes.size()), jumpToStartBytes);
  addProbeCommand(track, Address{10}, probeRange(10, jumpToBodyBytes.size()), jumpToBodyBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "loop-candidate fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 12,
         "loop-candidate should allow an unvisited backward destination and stop after it repeats");
  expect(countProbeNotesAt(performance.tracks[0], 0) == 1,
         "loop-candidate should not replay the loop target after detecting the visited destination");

  SequenceProgram explicitLoopsOnly = program;
  explicitLoopsOnly.behavior.inferLoopsFromRepeatedState = false;
  const PerformanceSequence explicitPerformance = SequenceVm().render(explicitLoopsOnly);
  expect(explicitPerformance.tracks[0].endTick == 12,
         "disabling repeated-state inference should preserve explicit loop-candidate detection");
}

void sequenceVmLoopCandidateIgnoresRepeatState() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 3> jumpToRepeatBytes{0xfe, 0x14, 0x00};
  const std::array<u8, 3> loopCandidateBytes{0xfc, 0x00, 0x00};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x02, 0x0a, 0x00};

  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, jumpToRepeatBytes.size()), jumpToRepeatBytes);
  addProbeCommand(track, Address{10}, probeRange(10, loopCandidateBytes.size()), loopCandidateBytes);
  addProbeCommand(track, Address{20}, probeRange(20, repeatBytes.size()), repeatBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "loop-candidate repeat-state fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 12,
         "loop-candidate should honor a prior loop target even when a repeat counter is active");
  expect(countProbeNotesAt(performance.tracks[0], 0) == 1 && countProbeNotesAt(performance.tracks[0], 12) == 0,
         "loop-candidate should stop at the declared loop instead of replaying the target under repeat state");
}

void sequenceVmPreservesLoopCandidateAsPerformanceMarkers() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfc, 0x00, 0x00};
  const CommandId noteCommand = addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  const CommandId jumpCommand = addProbeCommand(track, Address{3}, probeRange(3, jumpBytes.size()), jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm(LoopPolicy::Preserve).render(program);
  expect(performance.diagnostics.empty(), "preserved loop-candidate fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 12, "preserved loop-candidate should stop after the first pass");

  const MarkerPerformanceEvent* loopStart = probeMarkerAt(performance.tracks[0], "Loop Start", 0);
  const MarkerPerformanceEvent* loopEnd = probeMarkerAt(performance.tracks[0], "Loop End", 12);
  expect(loopStart != nullptr && loopStart->header.sourceCommand.id == noteCommand,
         "preserved loop-candidate should mark the visited destination as loop start");
  expect(loopEnd != nullptr && loopEnd->header.sourceCommand.id == jumpCommand,
         "preserved loop-candidate should mark the jump command as loop end");
}

void sequenceVmPreservesLoopsAsPerformanceMarkers() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .streams = {{.channels = {7}}},
      .startAddress = Address{0},
  };

  const std::array<u8, 2> programBytes{0x80, 0x05};
  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x02, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, programBytes.size()), programBytes);
  const CommandId noteCommand = addProbeCommand(track, Address{2}, probeRange(2, noteBytes.size()), noteBytes);
  const CommandId jumpCommand = addProbeCommand(track, Address{5}, probeRange(5, jumpBytes.size()), jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm(LoopPolicy::Preserve).render(program);
  expect(performance.diagnostics.empty(), "preserve-loop VM fixture should not report diagnostics");
  expect(performance.tracks.size() == 1, "preserve-loop VM fixture should render one track");
  const PerformanceTrack& renderedTrack = performance.tracks[0];
  expect(renderedTrack.endTick == 12, "preserve-loop VM should stop after discovering the first runtime loop");

  const auto countNotesAt = [&](u64 tick) {
    return std::ranges::count_if(renderedTrack.events, [tick](const PerformanceEvent& event) {
      const auto* note = std::get_if<NotePerformanceEvent>(&event);
      return note != nullptr && note->header.tick == tick;
    });
  };
  expect(countNotesAt(0) == 1 && countNotesAt(12) == 0,
         "preserve-loop VM should emit one pass without replaying the loop body");

  const auto markerAt = [&](std::string_view text, u64 tick) -> const MarkerPerformanceEvent* {
    for (const auto& event : renderedTrack.events) {
      const auto* marker = std::get_if<MarkerPerformanceEvent>(&event);
      if (marker != nullptr && marker->text == text && marker->header.tick == tick) {
        return marker;
      }
    }
    return nullptr;
  };
  const MarkerPerformanceEvent* loopStart = markerAt("Loop Start", 0);
  const MarkerPerformanceEvent* loopEnd = markerAt("Loop End", 12);
  expect(loopStart != nullptr && loopStart->header.sourceCommand.id == noteCommand,
         "preserve-loop VM should link loop-start marker to the repeated command");
  expect(loopEnd != nullptr && loopEnd->header.sourceCommand.id == jumpCommand,
         "preserve-loop VM should link loop-end marker to the command that jumped back");

  const MidiSequence midi = renderTestMidi(performance);
  const auto countMidiMarkers = [&](std::string_view text, u64 tick) {
    return std::ranges::count_if(midi.tracks[0].events, [text, tick](const MidiEvent& event) {
      const auto* marker = midiMeta(event, 6);
      return marker != nullptr &&
             std::string_view(reinterpret_cast<const char*>(marker->data.data()), marker->data.size()) == text &&
             event.tick == tick;
    });
  };
  expect(countMidiMarkers("Loop Start", 0) == 1 && countMidiMarkers("Loop End", 12) == 1,
         "performance MIDI renderer should preserve neutral loop markers");
}

void sequenceVmUsesProgramCommandLimit() {
  const SequenceProgramConfig config = probeSequenceConfig(SequenceProgramBehavior{
      .commandLimit = 2,
  });
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 2> programBytes{0x80, 0x05};
  const std::array<u8, 3> noteBytes{0x90, 0x04, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x02, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, programBytes.size()), programBytes);
  addProbeCommand(track, Address{2}, probeRange(2, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{5}, probeRange(5, jumpBytes.size()), jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm(LoopPolicy::Preserve).render(program);
  expect(performance.diagnostics.size() == 1 &&
             performance.diagnostics[0].message ==
                 "Sequence VM command limit reached: track=0, address=$0005, tick=12, executed=2, limit=2",
         "sequence VM should report the track, address, tick, and active command limit");
  expect(performance.tracks[0].events.size() == 2,
         "config command limit should stop execution before the looping jump command");
  expect(performance.tracks[0].endTick == 12, "command-limit stop should preserve ticks from commands already run");
}

void sequenceVmRequiresCommandBudgetBeforeEnteringASection() {
  std::vector<std::string> callbacks;
  const SequenceRuntime runtime{
      .createProgramState = [&](const SequenceProgram&) { return &callbacks; },
      .createStreamState = [&](const SequenceProgram&) { return &callbacks; },
      .beginStreamSection = [](std::any& state, bool first) {
        (*std::any_cast<std::vector<std::string>*>(state)).push_back(first ? "first stream" : "later stream");
      },
      .beginTrackSection = [](bool first, std::any& state, std::any&, PerformanceEmitter& out, VmApi&) {
        (*std::any_cast<std::vector<std::string>*>(state)).push_back(first ? "first track" : "later track");
        out.instrument(0, first ? 7 : 8);
      },
      .execute = [](const SourceCommand& command, std::any& state, std::any&, PerformanceEmitter& out, VmApi&) {
        (*std::any_cast<std::vector<std::string>*>(state)).push_back("command");
        if (command.opcode == 1) {
          out.note(60, 1.0, 2);
          return Effects::wait(2);
        }
        return Effects{};
      },
      .tick = [](std::any& state, std::any&, PerformanceEmitter& out, VmApi&) {
        (*std::any_cast<std::vector<std::string>*>(state)).push_back("tick");
        out.expression(0.5);
      },
  };
  TrackProgram track;
  for (u32 address : {0u, 10u}) {
    appendTestCommand(track, Address{address}, 1, {}, {}, CommandFlow::fallthroughTo(Address{address + 1}),
                      SourceAnnotationId{100 + address});
    track.commands.back().execution.delayTicks = 3;
    appendTestCommand(track, Address{address + 1}, 0, {}, {}, CommandFlow::endSection(Address{address + 2}));
  }
  SequenceProgram program{
      .runtime = runtime,
      .behavior = {.initialLevel = 0.25},
      .tracks = {track},
      .sectionPlaylist = SectionPlaylist{.commands = {
          {.address = Address{0}, .fallthrough = Address{1}, .kind = PlaylistCommandKind::PlaySection,
           .streamStarts = {Address{0}}},
          {.address = Address{1}, .fallthrough = Address{2}, .kind = PlaylistCommandKind::PlaySection,
           .streamStarts = {Address{10}}},
          {.address = Address{2}},
      }},
  };
  for (u32 limit : {0u, 1u, 2u, 4u}) {
    callbacks.clear();
    program.behavior.commandLimit = limit;
    const auto performance = SequenceVm().render(program);
    const auto instruments = eventsOfType<InstrumentPerformanceEvent>(performance.tracks.front());
    const auto notes = eventsOfType<NotePerformanceEvent>(performance.tracks.front());
    const size_t entries = limit == 0 ? 0 : limit == 4 ? 2 : 1;
    expect(instruments.size() == entries && notes.size() == entries &&
               std::ranges::count(callbacks, "later stream") == (limit == 4 ? 1 : 0) &&
               performance.diagnostics.size() == (limit == 4 ? 0 : 1),
           "exhausted command budget should stop section hooks and bodies at the existing command boundary");
    expect(eventsOfType<LevelPerformanceEvent>(performance.tracks.front()).size() == 1,
           "declared initial state should remain independent of source execution budget");
    if (limit == 0) {
      expect(callbacks.empty() && performance.sourceSpans.empty() && performance.tracks.front().endTick == 0,
             "a denied first command should neither enter its section nor consume its leading delay");
      continue;
    }
    expect(callbacks[0] == "first stream" && callbacks[1] == "first track" &&
               std::ranges::count(callbacks, "tick") == (limit == 4 ? 10 : 5) &&
               instruments.front()->header.tick == 0 &&
               instruments.front()->header.sourceCommand == SourceCommandRef{TrackId{0}, CommandId{0}} &&
               instruments.front()->header.sourceAnnotation == SourceAnnotationId{100} &&
               notes.front()->header.tick == 3,
           "eligible hooks should keep their order and provenance before the leading delay and tick callbacks");
    if (limit == 4) {
      expect(instruments[1]->header.tick == 5 && instruments[1]->header.sourceCommand.id == CommandId{2} &&
                 notes[1]->header.tick == 8 && performance.tracks.front().endTick == 10,
             "an eligible later section should preserve its shared boundary and leading delay");
    } else {
      expect(performance.tracks.front().endTick == 5,
             "exhaustion during a wait or at the next section should preserve the preceding command's timing");
    }
  }
  callbacks.clear();
  program.tracks.front().commands.clear();
  program.sectionPlaylist.reset();
  const auto empty = SequenceVm().render(program);
  expect(callbacks.empty() && empty.diagnostics.empty() && empty.tracks.front().events.size() == 1,
         "empty tracks should retain declared defaults without entering a section");
}

void sequenceVmUsesInitialTempoAndGlobalEventOrder() {
  const SequenceProgramConfig tempoConfig = probeSequenceConfig(SequenceProgramBehavior{
      .initialTempoMicrosecondsPerQuarter = 750'000,
  });
  const SequenceProgram defaultTempoProgram{
      .runtime = probeSequenceRuntime(),
      .timebase = tempoConfig.timebase,
      .behavior = tempoConfig.behavior,
  };
  expect(SequenceVm().render(defaultTempoProgram).initialTempoMicrosecondsPerQuarter == 750'000,
         "sequence VM should retain a config's source initial tempo");

  SequenceProgram overriddenTempoProgram = defaultTempoProgram;
  overriddenTempoProgram.behavior.initialTempoMicrosecondsPerQuarter = 600'000;
  expect(SequenceVm().render(overriddenTempoProgram).initialTempoMicrosecondsPerQuarter == 600'000,
         "a parsed program should be able to override its config's initial tempo");

  const SequenceProgramConfig orderConfig = probeSequenceConfig();
  const auto makeTrack = [&](u32 trackNumber, u32 address, u8 program) {
    TrackProgram track{
        .streams = {{.channels = {trackNumber}}},
        .startAddress = Address{address},
    };
    const std::array<u8, 2> bytes{0x80, program};
    addProbeCommand(track, Address{address}, probeRange(address, bytes.size()), bytes);
    return track;
  };
  const SequenceProgram orderedProgram{
      .runtime = probeSequenceRuntime(),
      .timebase = orderConfig.timebase,
      .behavior = orderConfig.behavior,
      .tracks = {makeTrack(0, 0, 1), makeTrack(1, 16, 2)},
  };
  const PerformanceSequence ordered = SequenceVm().render(orderedProgram);
  const auto& first = std::get<InstrumentPerformanceEvent>(ordered.tracks[0].events.front());
  const auto& second = std::get<InstrumentPerformanceEvent>(ordered.tracks[1].events.front());
  expect(first.header.sequence < second.header.sequence,
         "sequence VM event order should be song-wide so same-tick global state changes order across channels");
}

void sequenceVmEmitsProgramInitialChannelState() {
  const SequenceProgramConfig config = probeSequenceConfig(
      SequenceProgramBehavior{
          .initialSourceInstrument = InstrumentIdentity{.domain = "probe", .key = 7},
          .initialLevel = 0.0,
          .initialExpression = 0.5,
          .initialReverbSend = 0.0,
          .initialMonoModeChannels = 0,
      },
      StereoBalance{0.25, 0.75});
  TrackProgram track{
      .streams = {{.channels = {4}}},
      .startAddress = Address{0},
  };

  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, endBytes.size()), endBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.tracks.size() == 1, "initial-default fixture should render one track");
  const auto& events = performance.tracks[0].events;
  expect(events.size() == 6, "VM should emit program initial channel state before source commands");

  const auto* reverb = std::get_if<ReverbPerformanceEvent>(&events[0]);
  expect(reverb != nullptr && reverb->send == 0.0 && !reverb->header.sourceCommand.valid(),
         "initial reverb should preserve explicit zero and should not pretend to come from a source command");
  const auto* level = std::get_if<LevelPerformanceEvent>(&events[1]);
  expect(level != nullptr && level->linearGain == 0.0 && !level->header.sourceCommand.valid(),
         "initial level should preserve explicit zero and should not pretend to come from a source command");
  const auto* expression = std::get_if<ExpressionPerformanceEvent>(&events[2]);
  expect(expression != nullptr && expression->linearGain == 0.5 && !expression->header.sourceCommand.valid(),
         "initial expression should preserve its physical gain and should not pretend to come from a source command");
  const auto* balance = std::get_if<StereoBalancePerformanceEvent>(&events[3]);
  expect(balance != nullptr && balance->leftGain == 0.25 && balance->rightGain == 0.75 &&
             !balance->header.sourceCommand.valid(),
         "initial stereo balance should preserve physical channel gains without inventing a source command");
  const auto* mono = std::get_if<MonoModePerformanceEvent>(&events[4]);
  expect(mono != nullptr && mono->channels == 0 && !mono->header.sourceCommand.valid(),
         "initial mono mode should preserve explicit zero and should not pretend to come from a source command");
  const auto* instrument = std::get_if<InstrumentPerformanceEvent>(&events[5]);
  expect(instrument != nullptr &&
             std::get<InstrumentIdentity>(instrument->instrument) == InstrumentIdentity{.domain = "probe", .key = 7} &&
             !instrument->header.sourceCommand.valid(),
         "initial source instrument should preserve its identity without inventing a source command");

  const MidiSequence midi = renderTestMidi(performance);
  const auto renderedPort = ::midiPort(midi.tracks[0].events[0]);
  expect(renderedPort && *renderedPort == 0, "performance renderer should emit MIDI port metadata");
  const auto* midiReverb = midiController(midi.tracks[0].events[1], MidiController::Reverb);
  expect(midiReverb != nullptr && midiReverb->channel == 0 && midiReverb->value == 0,
         "performance renderer should lower initial reverb to MIDI CC91");
  expect(isMidiController(midi.tracks[0].events[2], MidiController::ChannelVolume) &&
             isMidiController(midi.tracks[0].events[3], MidiController::Expression),
         "performance renderer should lower initial level and expression to their distinct MIDI controllers");
  const auto* midiMono = midiController(midi.tracks[0].events[6], MidiController::MonoMode);
  expect(midiMono != nullptr && midiMono->channel == 0 && midiMono->value == 0,
         "performance renderer should lower initial mono mode to MIDI CC126");
}

void sequenceVmEmitsInitialMasterLevelOnce() {
  const SequenceProgramConfig config = probeSequenceConfig(SequenceProgramBehavior{
      .initialMasterLevel = 0.25,
      .initialChannelPan = 0.0,
      .initialPitchBendRangeSemitones = 255,
  });
  const auto makeTrack = [&](u32 id) {
    TrackProgram track{.streams = {{.channels = {id}}}, .startAddress = Address{0}};
    const std::array<u8, 1> endBytes{0xff};
    addProbeCommand(track, Address{0}, probeRange(id, endBytes.size()), endBytes);
    return track;
  };
  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {makeTrack(3), makeTrack(4)},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  const auto first = std::ranges::find_if(performance.tracks[0].events, [](const PerformanceEvent& event) {
    return std::holds_alternative<MasterLevelPerformanceEvent>(event);
  });
  const auto second = std::ranges::find_if(performance.tracks[1].events, [](const PerformanceEvent& event) {
    return std::holds_alternative<MasterLevelPerformanceEvent>(event);
  });
  expect(first != performance.tracks[0].events.end() &&
             std::get<MasterLevelPerformanceEvent>(*first).linearGain == 0.25 &&
             !std::get<MasterLevelPerformanceEvent>(*first).header.sourceCommand.valid() &&
             second == performance.tracks[1].events.end(),
         "VM should initialize song-wide master gain once, independently of per-track levels");

  u64 order = 0;
  for (const auto& track : performance.tracks) {
    const auto& pan = std::get<ChannelPanPerformanceEvent>(track.events[track.id.value == 0 ? 1 : 0]);
    const auto& bendRange = std::get<PitchBendRangePerformanceEvent>(track.events.back());
    expect(pan.position == 0.0 && bendRange.cents == 25500,
           "initial state should retain explicit zero pan and the full source bend range");
    for (const auto& event : track.events) {
      const auto& header = performanceEventHeader(event);
      expect(header.track == track.id && header.tick == 0 && header.sequence == order++ &&
                 !header.sourceCommand.valid() && !header.sourceAnnotation.valid() && !header.automation,
             "initial events should keep global ordering and track identity without fabricated source provenance");
    }
  }
}

void sequenceVmExposesSubroutineStateFromItsCallStack() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .execute =
                  [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out, VmApi& vm) {
                    if (command.address.value != 0) {
                      out.instrument(0, vm.inSubroutine() ? 1 : 0);
                    }
                    return Effects{};
                  },
  };
  TrackProgram track{.startAddress = Address{0}};
  appendTestCommand(track, Address{0}, 0, {}, {}, CommandFlow::call(Address{10}, Address{1}));
  appendTestCommand(track, Address{1}, 0, {}, {}, CommandFlow::end(Address{2}));
  appendTestCommand(track, Address{10}, 0, {}, {}, CommandFlow::return_(Address{11}));

  const SequenceProgram program{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };
  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.tracks[0].events.size() == 2,
         "subroutine-state fixture should visit the called command and its continuation");
  const auto& called = std::get<InstrumentPerformanceEvent>(performance.tracks[0].events[0]);
  const auto& continued = std::get<InstrumentPerformanceEvent>(performance.tracks[0].events[1]);
  expect(std::get<InstrumentAddress>(called.instrument).program == 1 &&
             std::get<InstrumentAddress>(continued.instrument).program == 0,
         "VM should expose call-stack state inside a subroutine and clear it after return");
}

void sequenceVmAllowsRepeatedCallsToSameSubroutine() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> callBytes{0xc0, 0x0a, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  const std::array<u8, 3> noteBytes{0x90, 0x05, 0x04};
  const std::array<u8, 1> returnBytes{0xfd};
  addProbeCommand(track, Address{0}, probeRange(0, callBytes.size()), callBytes);
  addProbeCommand(track, Address{3}, probeRange(3, callBytes.size()), callBytes);
  addProbeCommand(track, Address{6}, probeRange(6, endBytes.size()), endBytes);
  addProbeCommand(track, Address{10}, probeRange(10, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{13}, probeRange(13, returnBytes.size()), returnBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "sequence VM repeated-call fixture should not report diagnostics");
  expect(performance.tracks[0].events.size() == 2,
         "sequence VM should allow two call sites to reuse the same subroutine");
  expect(performance.tracks[0].endTick == 8, "sequence VM should return from both subroutine calls");

  for (u64 tick : {0ULL, 4ULL}) {
    const bool found = std::ranges::any_of(performance.tracks[0].events, [tick](const PerformanceEvent& event) {
      const auto* note = std::get_if<NotePerformanceEvent>(&event);
      return note != nullptr && note->header.tick == tick && note->durationTicks == 4;
    });
    expect(found, "sequence VM should emit the shared subroutine note at tick " + std::to_string(tick));
  }
}

void sequenceVmReplaysFiniteRepeatBlocks() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x03, 0x00, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{8}, probeRange(8, endBytes.size()), endBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "sequence VM finite repeat fixture should not report diagnostics");
  expect(performance.tracks[0].events.size() == 3, "sequence VM should replay a finite repeat block");
  expect(performance.tracks[0].endTick == 36, "sequence VM should advance through each repeated note");

  for (u64 tick : {0ULL, 12ULL, 24ULL}) {
    const bool found = std::ranges::any_of(performance.tracks[0].events, [tick](const PerformanceEvent& event) {
      const auto* note = std::get_if<NotePerformanceEvent>(&event);
      return note != nullptr && note->header.tick == tick;
    });
    expect(found, "sequence VM should emit repeated notes at each playback tick");
  }
}

void sequenceVmRepeatReplayUsesCommandAddressesNotSourceOffsets() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{1003},
  };

  const std::array<u8, 3> jumpToOutsideBytes{0xfe, 0xd0, 0x07};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x02, 0xe8, 0x03};
  const std::array<u8, 3> jumpToSelfBytes{0xfe, 0xd0, 0x07};

  addProbeCommand(track, Address{1000}, probeRange(100, jumpToOutsideBytes.size()), jumpToOutsideBytes);
  addProbeCommand(track, Address{1003}, probeRange(103, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{2000}, probeRange(200, jumpToSelfBytes.size()), jumpToSelfBytes);

  SequenceProgram program = config.makeProgram();
  program.runtime = probeSequenceRuntime();
  program.behavior.commandLimit = 8;
  program.tracks = {track};

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(),
         "repeat replay should keep finite state distinct and still detect the unrelated jump loop");
}

void sequenceVmDetectsCycleWhenRepeatCommandsReuseOneCounter() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x01};
  const std::array<u8, 5> shortRepeatBytes{0xf0, 0x00, 0x02, 0x00, 0x00};
  const std::array<u8, 5> outerRepeatBytes{0xf0, 0x00, 0x04, 0x00, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, shortRepeatBytes.size()), shortRepeatBytes);
  addProbeCommand(track, Address{8}, probeRange(8, outerRepeatBytes.size()), outerRepeatBytes);
  addProbeCommand(track, Address{13}, probeRange(13, endBytes.size()), endBytes);

  SequenceProgram program = config.makeProgram();
  program.runtime = probeSequenceRuntime();
  program.behavior.commandLimit = 100;
  program.tracks = {track};

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "reused repeat counters should terminate through normal loop detection");
  expect(performance.tracks[0].events.size() == 4,
         "the VM should preserve the first playthrough before stopping the reused-counter cycle");
  expect(performance.tracks[0].endTick == 4, "the VM should stop when command, stack, and repeat-counter state recur");
}

void sequenceVmExecutesNestedCallInsideRepeat() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> callBytes{0xc0, 0x14, 0x00};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x03, 0x00, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  const std::array<u8, 3> noteBytes{0x90, 0x05, 0x04};
  const std::array<u8, 1> returnBytes{0xfd};
  addProbeCommand(track, Address{0}, probeRange(0, callBytes.size()), callBytes);
  addProbeCommand(track, Address{3}, probeRange(3, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{8}, probeRange(8, endBytes.size()), endBytes);
  addProbeCommand(track, Address{20}, probeRange(20, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{23}, probeRange(23, returnBytes.size()), returnBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "nested call-repeat fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 12, "VM should return from a nested call during each repeat iteration");
  for (u64 tick : {0ULL, 4ULL, 8ULL}) {
    expect(countProbeNotesAt(performance.tracks[0], tick) == 1,
           "VM should emit the repeated subroutine note at tick " + std::to_string(tick));
  }
}

void sequenceVmExecutesRepeatInsideCall() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> callBytes{0xc0, 0x14, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  const std::array<u8, 3> noteBytes{0x90, 0x05, 0x04};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x03, 0x14, 0x00};
  const std::array<u8, 1> returnBytes{0xfd};
  addProbeCommand(track, Address{0}, probeRange(0, callBytes.size()), callBytes);
  addProbeCommand(track, Address{3}, probeRange(3, endBytes.size()), endBytes);
  addProbeCommand(track, Address{20}, probeRange(20, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{23}, probeRange(23, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{28}, probeRange(28, returnBytes.size()), returnBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "repeat-inside-call fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 12, "VM should finish a repeated subroutine and return to the caller");
  for (u64 tick : {0ULL, 4ULL, 8ULL}) {
    expect(countProbeNotesAt(performance.tracks[0], tick) == 1,
           "VM should emit the subroutine repeat note at tick " + std::to_string(tick));
  }
}

void sequenceVmRunsRepeatBreakSideEffectsOnlyWhenBranchTaken() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 4> repeatBreakBytes{0xf1, 0x00, 0x0c, 0x00};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x03, 0x00, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, repeatBreakBytes.size()), repeatBreakBytes);
  addProbeCommand(track, Address{7}, probeRange(7, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{12}, probeRange(12, endBytes.size()), endBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "repeat-break fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 36, "repeat-break should skip the final repeat command");
  for (u64 tick : {0ULL, 12ULL, 24ULL}) {
    expect(countProbeNotesAt(performance.tracks[0], tick) == 1,
           "repeat-break fixture should emit note at tick " + std::to_string(tick));
  }

  const auto sideEffects = std::ranges::count_if(performance.tracks[0].events, [](const PerformanceEvent& event) {
    const auto* instrument = std::get_if<InstrumentPerformanceEvent>(&event);
    return instrument != nullptr && std::get<InstrumentAddress>(instrument->instrument).program == 99 &&
           instrument->header.tick == 36;
  });
  expect(sideEffects == 1, "repeat-break command should emit side effects only when the break branch is taken");
}

void sequenceVmRepeatBreakCanBranchToPreviouslyVisitedCode() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x14, 0x00};
  const std::array<u8, 4> repeatBreakBytes{0xf1, 0x00, 0x00, 0x00};
  const std::array<u8, 5> repeatBytes{0xf0, 0x00, 0x02, 0x14, 0x00};
  const std::array<u8, 1> endBytes{0xff};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{3}, probeRange(3, jumpBytes.size()), jumpBytes);
  addProbeCommand(track, Address{20}, probeRange(20, noteBytes.size()), noteBytes);
  addProbeCommand(track, Address{23}, probeRange(23, repeatBreakBytes.size()), repeatBreakBytes);
  addProbeCommand(track, Address{27}, probeRange(27, repeatBytes.size()), repeatBytes);
  addProbeCommand(track, Address{32}, probeRange(32, endBytes.size()), endBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "repeat-break branch-to-visited fixture should not report diagnostics");
  expect(countProbeNotesAt(performance.tracks[0], 36) == 1,
         "repeat-break should execute a branch target even if that command ran earlier");
  expect(performance.tracks[0].endTick == 48,
         "repeat-break branch-to-visited fixture should stop only after the branch target note plays");
}

void sequenceVmPreservesLoopMarkersForInteriorJumpTarget() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 2> programBytes{0x80, 0x05};
  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x05, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, programBytes.size()), programBytes);
  addProbeCommand(track, Address{2}, probeRange(2, noteBytes.size()), noteBytes);
  const CommandId loopStartCommand = addProbeCommand(track, Address{5}, probeRange(5, noteBytes.size()), noteBytes);
  const CommandId jumpCommand = addProbeCommand(track, Address{8}, probeRange(8, jumpBytes.size()), jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm(LoopPolicy::Preserve).render(program);
  expect(performance.diagnostics.empty(), "interior loop target fixture should not report diagnostics");
  expect(performance.tracks[0].endTick == 24, "interior loop target should stop at the repeated command");
  const MarkerPerformanceEvent* loopStart = probeMarkerAt(performance.tracks[0], "Loop Start", 12);
  const MarkerPerformanceEvent* loopEnd = probeMarkerAt(performance.tracks[0], "Loop End", 24);
  expect(loopStart != nullptr && loopStart->header.sourceCommand.id == loopStartCommand,
         "preserve-loop marker should attach to the interior repeated command");
  expect(loopEnd != nullptr && loopEnd->header.sourceCommand.id == jumpCommand,
         "preserve-loop marker should attach to the jump into the decoded block");
}

void sequenceVmDoesNotWrapCommandAddressOverflow() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{std::numeric_limits<u64>::max() - 1},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x04};
  addProbeCommand(track, Address{1}, SourceRange{}, noteBytes);
  addProbeCommand(track, Address{std::numeric_limits<u64>::max() - 1}, SourceRange{}, noteBytes);
  // The decoded continuation is authoritative and must not wrap to the other
  // command merely because address + source size would overflow.
  track.commands.back().flow.continuation = Address{std::numeric_limits<u64>::max()};

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.size() == 1 &&
             performance.diagnostics.front().message.find("continuation") != std::string::npos,
         "an unresolved authoritative continuation should produce one focused diagnostic");
  expect(performance.tracks[0].events.size() == 1 && performance.tracks[0].endTick == 4,
         "source-address fallthrough should not wrap around the address space");
}

SequenceProgramConfig authoritativeFlowProbeConfig() {
  return SequenceProgramConfig{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
}

SequenceRuntime authoritativeFlowProbeRuntime() {
  return SequenceRuntime{
              .execute =
                  [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out, VmApi& vm) {
                    if (command.opcode == 0xfe) {
                      return vm.jump(command.flow.continuation);
                    }
                    if (command.opcode == 0xfd) {
                      return vm.end();
                    }
                    if (command.opcode == 0xfc) {
                      return vm.fallthrough();
                    }
                    if (command.opcode != 0) {
                      out.note(command.opcode, 1.0, 1);
                    }
                    return Effects{};
                  },
  };
}

void sequenceVmUsesDecodedContinuationInsteadOfSizeOrStorageOrder() {
  const SequenceProgramConfig config = authoritativeFlowProbeConfig();
  TrackProgram track{.startAddress = Address{100}};
  appendTestCommand(track, Address{100}, 1, {}, {}, CommandFlow::fallthroughTo(Address{200}));
  appendTestCommand(track, Address{101}, 99, {}, {}, CommandFlow::end(Address{102}));
  appendTestCommand(track, Address{200}, 2, {}, {}, CommandFlow::end(Address{201}));

  const SequenceProgram program{
      .runtime = authoritativeFlowProbeRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };
  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty() && performance.tracks[0].events.size() == 2,
         "an explicit continuation should execute without inferred-successor diagnostics");
  expect(std::get<NotePerformanceEvent>(performance.tracks[0].events[0]).key == 1.0 &&
             std::get<NotePerformanceEvent>(performance.tracks[0].events[1]).key == 2.0,
         "execution should follow the decoded continuation rather than encoded size or adjacent storage");
}

void sequenceVmUsesDecodedCallContinuationAsReturnAddress() {
  const SequenceProgramConfig config = authoritativeFlowProbeConfig();
  TrackProgram track{.startAddress = Address{0}};
  appendTestCommand(track, Address{0}, 0, {}, {}, CommandFlow::call(Address{10}, Address{20}));
  appendTestCommand(track, Address{1}, 99, {}, {}, CommandFlow::end(Address{2}));
  appendTestCommand(track, Address{10}, 10, {}, {}, CommandFlow::return_(Address{11}));
  appendTestCommand(track, Address{20}, 20, {}, {}, CommandFlow::end(Address{21}));

  const SequenceProgram program{
      .runtime = authoritativeFlowProbeRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };
  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty() && performance.tracks[0].events.size() == 2,
         "a call with a noncontiguous continuation should return without diagnostics");
  expect(std::get<NotePerformanceEvent>(performance.tracks[0].events[0]).key == 10.0 &&
             std::get<NotePerformanceEvent>(performance.tracks[0].events[1]).key == 20.0,
         "call return should use the decoded continuation rather than address plus encoded size");
}

void sequenceVmPreservesExplicitJumpToContinuation() {
  const SequenceProgramConfig config = authoritativeFlowProbeConfig();
  TrackProgram track{.startAddress = Address{1}};
  CommandFlow explicitJump = CommandFlow::fallthroughTo(Address{1});
  appendTestCommand(track, Address{0}, 0xfe, {}, {}, std::move(explicitJump));
  appendTestCommand(track, Address{1}, 1, {}, {}, CommandFlow::fallthroughTo(Address{0}));

  const SequenceProgram program{
      .runtime = authoritativeFlowProbeRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };
  const PerformanceSequence performance = SequenceVm(LoopPolicy::Preserve).render(program);
  const auto notes = std::ranges::count_if(performance.tracks[0].events, [](const PerformanceEvent& event) {
    return std::holds_alternative<NotePerformanceEvent>(event);
  });
  const auto markers = std::ranges::count_if(performance.tracks[0].events, [](const PerformanceEvent& event) {
    return std::holds_alternative<MarkerPerformanceEvent>(event);
  });
  expect(performance.diagnostics.empty() && notes == 1 && markers == 2,
         "a runtime jump to the continuation should remain explicit for loop detection");
}

void sequenceVmPrefersRuntimeFlowAndOtherwiseUsesTheDecodedDefault() {
  const SequenceProgramConfig config = authoritativeFlowProbeConfig();
  const auto render = [&](u8 opcode, CommandFlow flow) {
    TrackProgram track{.startAddress = Address{0}};
    appendTestCommand(track, Address{0}, opcode, {}, {}, std::move(flow));
    return SequenceVm().render(SequenceProgram{
        .runtime = authoritativeFlowProbeRuntime(),
            .timebase = config.timebase,
        .behavior = config.behavior,
            .tracks = {track},
    });
  };

  const PerformanceSequence fallback = render(0, CommandFlow::end(Address{1}));
  expect(fallback.diagnostics.empty(), "a command without a runtime transition should use its decoded default");

  const PerformanceSequence override = render(0xfd, CommandFlow::end(Address{1}));
  expect(override.diagnostics.empty(), "a runtime transition should be able to replace its decoded default");

  TrackProgram track{.startAddress = Address{0}};
  CommandFlow explicitFallthrough = CommandFlow::end(Address{1});
  appendTestCommand(track, Address{0}, 0xfc, {}, {}, std::move(explicitFallthrough));
  appendTestCommand(track, Address{1}, 1, {}, {}, CommandFlow::end(Address{2}));
  const PerformanceSequence fallthrough = SequenceVm().render(SequenceProgram{
      .runtime = authoritativeFlowProbeRuntime(),
          .timebase = config.timebase,
      .behavior = config.behavior,
          .tracks = {track},
  });
  expect(fallthrough.diagnostics.empty() && fallthrough.tracks[0].events.size() == 1,
         "an explicit runtime fallthrough should select the decoded continuation");
}

void sequenceVmReportsMissingJumpTargetAfterEmittedEvents() {
  const SequenceProgramConfig config = probeSequenceConfig();
  TrackProgram track{
      .startAddress = Address{0},
  };

  const std::array<u8, 3> noteBytes{0x90, 0x00, 0x0c};
  const std::array<u8, 3> jumpBytes{0xfe, 0x63, 0x00};
  addProbeCommand(track, Address{0}, probeRange(0, noteBytes.size()), noteBytes);
  const SourceRange jumpRange = probeRange(3, jumpBytes.size());
  addProbeCommand(track, Address{3}, jumpRange, jumpBytes);

  const SequenceProgram program{
      .runtime = probeSequenceRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track},
  };

  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.tracks[0].events.size() == 1 && performance.tracks[0].endTick == 12,
         "VM should preserve events emitted before a missing jump target");
  expectDiagnosticRange(performance.diagnostics, "Sequence jump target $0063 was not decoded", jumpRange);
}

struct ScheduledProbeProgramState {
  u32 sharedValue = 0;
};

std::any createScheduledProbeProgramState(const SequenceProgram&) {
  return ScheduledProbeProgramState{};
}

Effects executeScheduledProbe(const SourceCommand& command, std::any& programState, std::any&, PerformanceEmitter& out,
                              VmApi& vm) {
  auto& state = std::any_cast<ScheduledProbeProgramState&>(programState);
  if (command.address.value == 0 || command.address.value == 2) {
    state.sharedValue = command.opcode;
    return {};
  }
  if (command.address.value == 1) {
    return Effects::wait(command.opcode);
  }
  if (command.address.value == 10 || command.address.value == 11) {
    out.note(state.sharedValue, 1.0, 1);
    return Effects::wait(command.opcode);
  }
  return Effects{};
}

void sequenceVmSchedulesSemanticTracksAgainstOneProgramState() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .createProgramState = createScheduledProbeProgramState,
              .execute = executeScheduledProbe,
  };

  TrackProgram track0{.startAddress = Address{0}};
  appendTestCommand(track0, Address{0}, 7, {}, {}, CommandFlow::fallthroughTo(Address{1}));
  appendTestCommand(track0, Address{1}, 4, {}, {}, CommandFlow::fallthroughTo(Address{2}));
  appendTestCommand(track0, Address{2}, 9, {}, {}, CommandFlow::fallthroughTo(Address{3}));
  appendTestCommand(track0, Address{3}, 0, {}, {}, CommandFlow::end(Address{4}));

  TrackProgram track1{.streams = {{.channels = {1}}}, .startAddress = Address{10}};
  appendTestCommand(track1, Address{10}, 2, {}, {}, CommandFlow::fallthroughTo(Address{11}));
  appendTestCommand(track1, Address{11}, 0, {}, {}, CommandFlow::fallthroughTo(Address{12}));
  appendTestCommand(track1, Address{12}, 0, {}, {}, CommandFlow::end(Address{13}));

  const SequenceProgram program{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track0, track1},
  };
  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "semantic scheduler fixture should render without diagnostics");
  expect(performance.tracks.size() == 2 && performance.tracks[1].events.size() == 2,
         "semantic scheduler should preserve both tracks and their events");

  const auto& first = std::get<NotePerformanceEvent>(performance.tracks[1].events[0]);
  const auto& second = std::get<NotePerformanceEvent>(performance.tracks[1].events[1]);
  expect(first.header.tick == 0 && first.key == 7.0,
         "stable same-tick ordering should expose track zero's shared update to track one");
  expect(second.header.tick == 2 && second.key == 7.0,
         "the scheduler should not run a later-tick update before an earlier track event");
}

Effects executeScheduledLoopProbe(const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out,
                                  VmApi& vm) {
  switch (command.address.value) {
    case 0:
    case 100:
    case 110:
      out.note(60.0, 1.0, 6);
      return Effects::wait(4);
    case 1:
      return Effects{};
    case 101:
      return Effects{};
    case 111:
      return Effects{};
    default:
      return Effects{};
  }
}

void sequenceVmCoordinatesSemanticLoopsAtSequenceScope() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{.execute = executeScheduledLoopProbe};

  TrackProgram track0{.startAddress = Address{0}};
  appendTestCommand(track0, Address{0}, 0, {}, {}, CommandFlow::fallthroughTo(Address{1}));
  appendTestCommand(track0, Address{1}, 0, {}, {},
                       CommandFlow::jumpTo(Address{0}, Address{2}, JumpSemantics::LoopCandidate));

  // This track first jumps into an unvisited block. A per-track loop detector
  // stops track 0 too early while this track is still establishing its loop.
  TrackProgram track1{.startAddress = Address{100}};
  appendTestCommand(track1, Address{100}, 0, {}, {}, CommandFlow::fallthroughTo(Address{101}));
  appendTestCommand(track1, Address{101}, 0, {}, {},
                       CommandFlow::jumpTo(Address{110}, Address{102}, JumpSemantics::LoopCandidate));
  appendTestCommand(track1, Address{110}, 0, {}, {}, CommandFlow::fallthroughTo(Address{111}));
  appendTestCommand(track1, Address{111}, 0, {}, {},
                       CommandFlow::jumpTo(Address{110}, Address{112}, JumpSemantics::LoopCandidate));

  const SequenceProgram program{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {track0, track1},
  };

  const PerformanceSequence playOnce = SequenceVm().render(program);
  expect(playOnce.diagnostics.empty(), "sequence-wide semantic loop fixture should not report diagnostics");
  expect(playOnce.tracks[0].endTick == 8 && playOnce.tracks[1].endTick == 8,
         "semantic tracks should stop together at the longest loop-budget endpoint");
  for (const auto& track : playOnce.tracks) {
    expect(countProbeNotesAt(track, 0) == 1 && countProbeNotesAt(track, 4) == 1,
           "shorter semantic loops should keep playing while longer loops reach their endpoint");
    expect(countProbeNotesAt(track, 8) == 0,
           "semantic loop cutoff should remove events emitted at the repeated boundary");
    const auto crossingNote = std::ranges::find_if(track.events, [](const PerformanceEvent& event) {
      const auto* note = std::get_if<NotePerformanceEvent>(&event);
      return note != nullptr && note->header.tick == 4;
    });
    expect(crossingNote != track.events.end() && std::get<NotePerformanceEvent>(*crossingNote).durationTicks == 4,
           "semantic loop cutoff should clip notes that cross the common boundary");
  }

  const PerformanceSequence oneRepeat = SequenceVm(SequenceVmOptions{
                                                       .loopPolicy = LoopPolicy::PlayOnce,
                                                       .sequenceLoops = 1,
                                                   })
                                            .render(program);
  expect(oneRepeat.tracks[0].endTick == 12 && oneRepeat.tracks[1].endTick == 12,
         "one requested semantic loop should extend the longest sequence boundary once");
  expect(countProbeNotesAt(oneRepeat.tracks[0], 8) == 1 && countProbeNotesAt(oneRepeat.tracks[1], 8) == 1,
         "one requested semantic loop should replay every track together");
}

struct PlaylistProbeTrackState {
  u32 sectionsStarted = 0;
  u32 persistentValue = 0;
};

struct PlaylistProbePlayback : SequencePlayback<PlaylistProbeTrackState> {
  void beginSection(bool first) {
    expect(first == (track.sectionsStarted == 0), "section entry should identify the first visit");
    ++track.sectionsStarted;
  }

  Effects note(u8 duration) {
    ++track.persistentValue;
    out.noteOn(track.sectionsStarted * 10 + track.persistentValue, 1.0);
    return Effects::wait(duration);
  }
};

TrackProgram playlistProbeTrack(u32 trackId, std::initializer_list<std::pair<u32, u8>> sections) {
  TrackProgram track{
      .streams = {{.channels = {trackId}}},
      .startAddress = Address{sections.begin()->first},
  };
  for (const auto [address, duration] : sections) {
    appendTestCommand(track, Address{address}, duration, {}, {}, CommandFlow::fallthroughTo(Address{address + 1}));
    track.commands.back().execution.body =
        detail::makeCommandBody<PlaylistProbePlayback>(&PlaylistProbePlayback::note, duration);
    appendTestCommand(track, Address{address + 1}, 0, {}, {}, CommandFlow::endSection(Address{address + 2}));
  }
  return track;
}

SequenceProgramConfig playlistProbeConfig() {
  return SequenceProgramConfig{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
}

SequenceRuntime playlistProbeRuntime() {
  return makeCompiledRuntime<PlaylistProbePlayback>();
}

void sequenceVmSwitchesParallelSectionsAtTheFirstChannelEnd() {
  const SequenceProgramConfig config = playlistProbeConfig();
  TrackProgram shared = playlistProbeTrack(0, {{0, 8}, {100, 12}, {110, 4}});
  shared.streams = {{.channels = {0}}, {.channels = {1}}};
  const SequenceProgram program{
      .runtime = playlistProbeRuntime(),
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {shared},
      .sectionPlaylist =
          SectionPlaylist{
              .startAddress = Address{1000},
              .commands =
                  {
                      PlaylistCommand{
                          .address = Address{1000},
                          .fallthrough = Address{1002},
                          .kind = PlaylistCommandKind::PlaySection,
                          .target = Address{500},
                          .streamStarts = {Address{0}, Address{100}},
                      },
                      PlaylistCommand{
                          .address = Address{1002},
                          .fallthrough = Address{1004},
                          .kind = PlaylistCommandKind::PlaySection,
                          .target = Address{600},
                          .streamStarts = {std::nullopt, Address{110}},
                      },
                      PlaylistCommand{.address = Address{1004}},
                  },
          },
  };

  expect(validateSequenceProgram(program).empty(), "playlist entries should address execution streams");
  const PerformanceSequence performance = SequenceVm().render(program);
  expect(performance.diagnostics.empty(), "parallel section fixture should render without diagnostics");
  expect(performance.tracks.size() == 2 && performance.tracks[0].endTick == 12 && performance.tracks[1].endTick == 12,
         "the earliest section end should restart every channel at one shared tick");
  const auto& firstLongNote = std::get<NotePerformanceEvent>(performance.tracks[1].events[0]);
  const auto& secondSectionNote = std::get<NotePerformanceEvent>(performance.tracks[1].events[1]);
  expect(firstLongNote.header.sourceCommand == SourceCommandRef{TrackId{0}, CommandId{2}} &&
             firstLongNote.header.track == TrackId{1} && firstLongNote.key == 11.0,
         "shared commands should retain their source identity and each channel's independent state");
  expect(firstLongNote.header.tick == 0 && firstLongNote.durationTicks == 8,
         "a section switch should trim a longer sibling channel at the boundary");
  expect(secondSectionNote.header.tick == 8 && secondSectionNote.durationTicks == 4 && secondSectionNote.key == 22.0,
         "track state should persist while the section-begin hook resets transient state");

  auto laterStart = program;
  laterStart.sectionPlaylist->commands[0].streamStarts[0] = std::nullopt;
  laterStart.sectionPlaylist->commands[1].streamStarts[0] = Address{0};
  const auto later = SequenceVm().render(laterStart);
  const auto& initialNote = std::get<NotePerformanceEvent>(later.tracks[0].events[0]);
  expect(initialNote.header.tick == 12 && initialNote.key == 11.0,
         "an inactive track should initialize on its first actual section entry");
}

void sequenceVmExecutesFiniteAndInfiniteSectionPlaylistRepeats() {
  const SequenceProgramConfig config = playlistProbeConfig();
  const TrackProgram track = playlistProbeTrack(0, {{0, 4}});
  const auto makeProgram = [&](bool infinite) {
    return SequenceProgram{
        .runtime = playlistProbeRuntime(),
        .timebase = config.timebase,
        .behavior = config.behavior,
        .tracks = {track},
        .sectionPlaylist =
            SectionPlaylist{
                .startAddress = Address{1000},
                .commands =
                    {
                        PlaylistCommand{
                            .address = Address{1000},
                            .fallthrough = Address{1002},
                            .kind = PlaylistCommandKind::PlaySection,
                            .target = Address{500},
                            .streamStarts = {Address{0}},
                        },
                        PlaylistCommand{
                            .address = Address{1002},
                            .fallthrough = Address{1004},
                            .kind = PlaylistCommandKind::Repeat,
                            .target = Address{1000},
                            .additionalPlays = infinite ? 0u : 1u,
                        },
                        PlaylistCommand{.address = Address{1004}},
                    },
            },
    };
  };

  const PerformanceSequence finite = SequenceVm().render(makeProgram(false));
  expect(finite.tracks[0].endTick == 8 && finite.tracks[0].events.size() == 2,
         "a finite playlist repeat should play its destination the requested additional time");

  const PerformanceSequence playOnce = SequenceVm().render(makeProgram(true));
  expect(playOnce.tracks[0].endTick == 4 && playOnce.tracks[0].events.size() == 1,
         "an infinite playlist repeat should stop at its first loop boundary by default");

  const PerformanceSequence oneRepeat =
      SequenceVm(SequenceVmOptions{.loopPolicy = LoopPolicy::PlayOnce, .sequenceLoops = 1}).render(makeProgram(true));
  expect(oneRepeat.tracks[0].endTick == 8 && oneRepeat.tracks[0].events.size() == 2,
         "a requested playlist loop should replay every section once more");

  auto nested = makeProgram(true);
  nested.sectionPlaylist->startAddress = Address{998};
  nested.sectionPlaylist->commands.insert(nested.sectionPlaylist->commands.begin(),
      PlaylistCommand{.address = Address{998}, .fallthrough = Address{1004},
                      .kind = PlaylistCommandKind::Repeat, .target = Address{1000}, .additionalPlays = 2});
  const auto nestedRepeat =
      SequenceVm(SequenceVmOptions{.loopPolicy = LoopPolicy::PlayOnce, .sequenceLoops = 2}).render(nested);
  expect(nestedRepeat.diagnostics.empty() && nestedRepeat.tracks[0].endTick == 12 &&
             nestedRepeat.tracks[0].events.size() == 3,
         "an inner infinite playlist loop should replay while its outer finite counter remains active");
}

void sequenceVmPairsNoteOnAndNoteOffCommands() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .execute =
                  [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out, VmApi&) {
                    switch (command.address.value) {
                      case 0:
                        out.noteOn(60, 1.0);
                        return Effects::wait(4);
                      case 1:
                        out.noteOn(64, 0.5);
                        return Effects::wait(2);
                      case 2:
                        out.sustainPedal(true);
                        return Effects::wait(1);
                      case 3:
                        out.noteOff(60);
                        return Effects::wait(3);
                      case 4:
                        out.noteOff(64);
                        return Effects::wait(1);
                      case 5:
                        out.sustainPedal(false);
                        return Effects::wait(2);
                      case 6:
                        out.noteOn(67, 0.75);
                        return Effects::wait(3);
                      case 7:
                        out.noteOn(67, 0.25);
                        return Effects::wait(2);
                      case 8:
                        out.noteOff(70);
                        return Effects::wait(1);
                      default:
                        return Effects{};
                    }
                  },
  };

  TrackProgram track{.startAddress = Address{0}};
  for (u32 address = 0; address < 9; ++address) {
    appendTestCommand(track, Address{address}, 0, {}, {}, CommandFlow::fallthroughTo(Address{address + 1}),
                        SourceAnnotationId{100 + address});
  }
  appendTestCommand(track, Address{9}, 0, {}, {}, CommandFlow::end(Address{10}), SourceAnnotationId{109});

  const PerformanceSequence performance = SequenceVm().render(SequenceProgram{
      .runtime = runtime,
          .timebase = config.timebase,
      .behavior = config.behavior,
          .tracks = {track},
  });
  expect(performance.diagnostics.empty(), "Note On/Off pairing should not invent diagnostics for unmatched offs");
  expect(performance.tracks.size() == 1 && performance.tracks[0].endTick == 19,
         "Note On/Off pairing should retain the VM's ordinary track lifetime");

  std::vector<const NotePerformanceEvent*> notes;
  for (const auto& event : performance.tracks[0].events) {
    if (const auto* note = std::get_if<NotePerformanceEvent>(&event)) {
      notes.push_back(note);
    }
  }
  expect(notes.size() == 4, "Note On/Off pairing should emit one duration event per attack");
  expect(notes[0]->key == 60.0 && notes[0]->header.tick == 0 && notes[0]->durationTicks == 11 &&
             notes[1]->key == 64.0 && notes[1]->header.tick == 4 && notes[1]->durationTicks == 7,
         "the sustain pedal should defer released notes until the pedal rises");
  expect(notes[2]->key == 67.0 && notes[2]->header.tick == 13 && notes[2]->durationTicks == 3 &&
             notes[3]->key == 67.0 && notes[3]->header.tick == 16 && notes[3]->durationTicks == 3,
         "a repeated Note On should end the prior same-key voice and track end should close its replacement");

  const auto spanEnd = [&](u32 annotation) -> u64 {
    const auto found =
        std::ranges::find(performance.sourceSpans, SourceAnnotationId{annotation}, &SourcePlaybackSpan::annotation);
    return found != performance.sourceSpans.end() ? found->endTick : 0;
  };
  expect(spanEnd(100) == 11 && spanEnd(101) == 11 && spanEnd(106) == 16 && spanEnd(107) == 19,
         "closing an active note should revise its Note On command's source playback span");
}

void sequenceVmClosesActiveNotesAtLoopCutoff() {
  const SequenceProgramConfig config{
      .timebase = Timebase{.ppqn = 48},
      .behavior = SequenceProgramBehavior{},
  };
  const SequenceRuntime runtime{
              .execute =
                  [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter& out, VmApi&) {
                    if (command.address.value == 0) {
                      out.noteOn(72, 1.0);
                      return Effects::wait(4);
                    }
                    if (command.address.value == 100) {
                      out.noteOn(60, 1.0);
                      return Effects::wait(2);
                    }
                    return Effects{};
                  },
  };
  TrackProgram shortTrack{.startAddress = Address{100}};
  appendTestCommand(shortTrack, Address{100}, 0, {}, {}, CommandFlow::fallthroughTo(Address{101}),
                           SourceAnnotationId{210});
  appendTestCommand(shortTrack, Address{101}, 0, {}, {}, CommandFlow::end(Address{102}), SourceAnnotationId{211});

  TrackProgram loopTrack{.startAddress = Address{0}};
  appendTestCommand(loopTrack, Address{0}, 0, {}, {}, CommandFlow::fallthroughTo(Address{1}), SourceAnnotationId{200});
  appendTestCommand(loopTrack, Address{1}, 0, {}, {},
                    CommandFlow::jumpTo(Address{0}, Address{2}, JumpSemantics::LoopCandidate), SourceAnnotationId{201});

  const PerformanceSequence performance = SequenceVm().render(SequenceProgram{
      .runtime = runtime,
      .timebase = config.timebase,
      .behavior = config.behavior,
      .tracks = {shortTrack, loopTrack},
  });
  const auto* shortNote = std::get_if<NotePerformanceEvent>(&performance.tracks[0].events.front());
  const auto* loopNote = std::get_if<NotePerformanceEvent>(&performance.tracks[1].events.front());
  expect(performance.tracks[0].endTick == 4 && performance.tracks[0].events.size() == 1 && shortNote != nullptr &&
             shortNote->durationTicks == 2,
         "an inactive track should close active notes at its own endpoint, not a later sequence cutoff");
  expect(performance.tracks[1].endTick == 4 && performance.tracks[1].events.size() == 1 && loopNote != nullptr &&
             loopNote->durationTicks == 4,
         "a play-once loop cutoff should close active notes and remove the boundary replay");
  const auto loopSpan =
      std::ranges::find(performance.sourceSpans, SourceAnnotationId{200}, &SourcePlaybackSpan::annotation);
  const auto shortSpan =
      std::ranges::find(performance.sourceSpans, SourceAnnotationId{210}, &SourcePlaybackSpan::annotation);
  expect(loopSpan != performance.sourceSpans.end() && loopSpan->endTick == 4 &&
             shortSpan != performance.sourceSpans.end() && shortSpan->endTick == 2,
         "loop cutoff should retain the finalized Note On source span");
}

void sequenceVmStartsDormantStreamsAndInterruptsWaits() {
  SequenceProgram program{
      .runtime = {.execute = [](const SourceCommand& command, std::any&, std::any&,
                                PerformanceEmitter& out, VmApi& vm) {
        switch (command.address.value) {
          case 0:
            out.note(48, 1.0, 12);
            return Effects::wait(2);
          case 1: return vm.startStream(1, Address{100});
          case 2: return Effects::wait(3);
          case 3: return vm.startStream(1, Address{102});
          case 4: return Effects::wait(7);
          case 100:
            out.noteOn(60, 1.0);
            out.note(67, 1.0, 30);
            return Effects::wait(20);
          case 102: out.noteOn(64, 1.0); return Effects::wait(2);
          case 103: out.allNotesOff(); break;
        }
        return Effects{};
      }},
      .tracks = {{.startAddress = Address{0}},
                  {.streams = {{.channels = {1}, .initiallyActive = false}}, .startAddress = Address{100}}},
  };
  auto& caller = program.tracks[0];
  for (u32 i = 0; i < 5; ++i) {
    appendTestCommand(caller, Address{i}, 0, {}, {}, i == 4 ? CommandFlow::end(Address{5})
                                                          : CommandFlow::fallthroughTo(Address{i + 1}));
  }
  caller.commands.front().annotation = SourceAnnotationId{50};
  auto& child = program.tracks[1];
  appendTestCommand(child, Address{100}, 0, {}, {}, CommandFlow::fallthroughTo(Address{101}), SourceAnnotationId{100});
  appendTestCommand(child, Address{101}, 0, {}, {}, CommandFlow::end(Address{102}));
  appendTestCommand(child, Address{102}, 0, {}, {}, CommandFlow::fallthroughTo(Address{103}), SourceAnnotationId{102});
  appendTestCommand(child, Address{103}, 0, {}, {}, CommandFlow::end(Address{104}));
  const auto rendered = SequenceVm().render(program);
  const auto notes = eventsOfType<NotePerformanceEvent>(rendered.tracks[1]);
  expect(rendered.diagnostics.empty() && notes.size() == 3 && notes[0]->header.tick == 2 &&
             notes[0]->durationTicks == 3 && notes[1]->durationTicks == 3 &&
             notes[2]->header.tick == 5 && notes[2]->durationTicks == 2 &&
             rendered.tracks[1].endTick == 7,
         "stream starts must activate dormant streams at the caller tick and interrupt pending waits and notes");
  expect(rendered.sourceSpans == std::vector<SourcePlaybackSpan>{
             {.annotation = SourceAnnotationId{50}, .beginTick = 0, .endTick = 12},
             {.annotation = SourceAnnotationId{100}, .beginTick = 2, .endTick = 5},
             {.annotation = SourceAnnotationId{102}, .beginTick = 5, .endTick = 7}},
         "a restart must clip the interrupted command's source highlight at the replacement tick and preserve the caller's");

  program.runtime.execute = [](const SourceCommand&, std::any&, std::any&, PerformanceEmitter&, VmApi& vm) {
    return vm.startStream(99, Address{0});
  };
  expect(!SequenceVm().render(program).diagnostics.empty(), "invalid stream indexes must be diagnosed safely");
}

void synchronizedLoopRestoresTheRemainingStreamStartDelay() {
  SequenceProgram program{
      .runtime = {
          .beginTrackSection = [](bool first, std::any&, std::any&, PerformanceEmitter& out, VmApi&) {
            if (out.sourceTrackNumber() == 1) out.note(first ? 60 : 62, 1.0, 1);
          },
          .execute = [](const SourceCommand& command, std::any&, std::any&, PerformanceEmitter&, VmApi& vm) {
            if (command.address.value == 0) {
              auto launch = vm.startStream(1, Address{100}, 3);
              launch.advanceTicks = 1;
              return launch;
            }
            if (command.address.value == 1) return Effects::wait(4);
            return Effects{};
          },
          .tick = [](std::any&, std::any&, PerformanceEmitter& out, VmApi&) {
            expect(out.sourceTrackNumber() != 1, "a dormant stream must not tick while awaiting its start");
          }},
      .tracks = {{.startAddress = Address{0}}, {.streams = {{.channels = {1}, .initiallyActive = false}}}},
  };
  auto& caller = program.tracks[0];
  appendTestCommand(caller, Address{0}, 0, {}, {}, CommandFlow::fallthroughTo(Address{1}));
  appendTestCommand(caller, Address{1}, 0, {}, {}, CommandFlow::fallthroughTo(Address{2}));
  caller.commands.back().execution.coordinatorSignal = SequenceCoordinatorSignal::SynchronizedLoopStart;
  appendTestCommand(caller, Address{2}, 0, {}, {}, CommandFlow::end(Address{3}));
  caller.commands.back().execution.coordinatorSignal = SequenceCoordinatorSignal::SynchronizedLoopEnd;
  appendTestCommand(program.tracks[1], Address{100}, 0, {}, {}, CommandFlow::end(Address{101}));

  // The loop spans [1, 5). Its checkpoint has two ticks left until the child enters.
  const auto rendered = SequenceVm(SequenceVmOptions{.sequenceLoops = 1}).render(program);
  const auto entries = eventsOfType<NotePerformanceEvent>(rendered.tracks[1]);
  expect(rendered.diagnostics.empty() && entries.size() == 2 &&
             entries[0]->header.tick == 3 && entries[0]->key == 60 &&
             entries[1]->header.tick == 7 && entries[1]->key == 62,
         "each loop pass must enter the child once at the scheduled offset");
}

}  // namespace

void runValueSequenceVmTests() {
  sequenceVmExecutesSourceCommandsAndStopsAtPlayOnceLoop();
  sequenceVmRoutesOneStreamAcrossIndependentChannels();
  sequenceVmTimesCommandsThatEmitNoPerformanceEvents();
  sequenceVmPreservesPitchMotionThroughNoteRelease();
  sequenceVmReplaysInfiniteLoopsWhenRequested();
  sequenceVmStopsDeclaredLoopBeforeTargetReplay();
  sequenceVmPreservesLoopsWithCommandDelays();
  sequenceVmLoopCandidateRequiresVisitedDestination();
  sequenceVmLoopCandidateIgnoresRepeatState();
  sequenceVmPreservesLoopCandidateAsPerformanceMarkers();
  sequenceVmPreservesLoopsAsPerformanceMarkers();
  sequenceVmUsesProgramCommandLimit();
  sequenceVmRequiresCommandBudgetBeforeEnteringASection();
  sequenceVmUsesInitialTempoAndGlobalEventOrder();
  sequenceVmEmitsProgramInitialChannelState();
  sequenceVmEmitsInitialMasterLevelOnce();
  sequenceVmExposesSubroutineStateFromItsCallStack();
  sequenceVmAllowsRepeatedCallsToSameSubroutine();
  sequenceVmReplaysFiniteRepeatBlocks();
  sequenceVmRepeatReplayUsesCommandAddressesNotSourceOffsets();
  sequenceVmDetectsCycleWhenRepeatCommandsReuseOneCounter();
  sequenceVmExecutesNestedCallInsideRepeat();
  sequenceVmExecutesRepeatInsideCall();
  sequenceVmRunsRepeatBreakSideEffectsOnlyWhenBranchTaken();
  sequenceVmRepeatBreakCanBranchToPreviouslyVisitedCode();
  sequenceVmPreservesLoopMarkersForInteriorJumpTarget();
  sequenceVmDoesNotWrapCommandAddressOverflow();
  sequenceVmUsesDecodedContinuationInsteadOfSizeOrStorageOrder();
  sequenceVmUsesDecodedCallContinuationAsReturnAddress();
  sequenceVmPreservesExplicitJumpToContinuation();
  sequenceVmPrefersRuntimeFlowAndOtherwiseUsesTheDecodedDefault();
  sequenceVmReportsMissingJumpTargetAfterEmittedEvents();
  sequenceVmSchedulesSemanticTracksAgainstOneProgramState();
  sequenceVmCoordinatesSemanticLoopsAtSequenceScope();
  sequenceVmSwitchesParallelSectionsAtTheFirstChannelEnd();
  sequenceVmExecutesFiniteAndInfiniteSectionPlaylistRepeats();
  sequenceVmPairsNoteOnAndNoteOffCommands();
  sequenceVmClosesActiveNotesAtLoopCutoff();
  sequenceVmStartsDormantStreamsAndInterruptsWaits();
  synchronizedLoopRestoresTheRemainingStreamStartDelay();
}
