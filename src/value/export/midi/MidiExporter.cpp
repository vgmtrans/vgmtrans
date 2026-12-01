/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#include "value/export/midi/MidiExporter.h"
#include "value/export/BinaryWriter.h"
#include "value/sequence/PerformanceModel.h"

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <string>
#include <type_traits>

namespace vgmtrans::core {

u64 midiTick(Timebase timebase, u64 tick) noexcept {
  const u64 source = std::max<u32>(timebase.ppqn, 1);
  const u64 target = std::max<u32>(timebase.midiDivision(), 1);
  if (source == target) return tick;
  const u64 whole = tick / source;
  const u64 fraction = ((tick % source) * target + source / 2) / source;
  if (whole > std::numeric_limits<u64>::max() / target) {
    return std::numeric_limits<u64>::max();
  }
  return addTicks(whole * target, fraction);
}

namespace {

struct MidiMessage {
  // Priority orders simultaneous events into stable MIDI-friendly order. For example,
  // bank select should precede program changes, and end-of-track should be last.
  u64 tick = 0;
  int priority = 0;
  std::vector<u8> bytes;
  size_t stitchOrder = 0;
};

void writeVariableLength(std::vector<u8>& bytes, u64 value) {
  // Standard MIDI files encode delta times as big-endian base-128 variable-length values.
  std::array<u8, 10> buffer;  // At most ten seven-bit groups for a u64.
  auto first = buffer.end();
  *--first = static_cast<u8>(value & 0x7f);
  while ((value >>= 7) != 0) {
    *--first = static_cast<u8>((value & 0x7f) | 0x80);
  }
  bytes.insert(bytes.end(), first, buffer.end());
}

[[nodiscard]] u8 data7(s32 value) {
  return static_cast<u8>(std::clamp<s32>(value, 0, 127));
}

[[nodiscard]] u8 channel4(u8 channel) {
  return static_cast<u8>(channel & 0x0f);
}

[[nodiscard]] std::vector<u8> metaEvent(u8 type, std::span<const u8> payload) {
  std::vector<u8> bytes{0xff, type};
  writeVariableLength(bytes, payload.size());
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  return bytes;
}

[[nodiscard]] std::vector<u8> textMetaEvent(u8 type, const std::string& text) {
  const auto* data = reinterpret_cast<const u8*>(text.data());
  return metaEvent(type, std::span<const u8>(data, text.size()));
}

[[nodiscard]] std::vector<u8> sysexEvent(std::span<const u8> payload) {
  std::vector<u8> bytes{0xf0};
  writeVariableLength(bytes, payload.size());
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  return bytes;
}

void addChannelMessage(std::vector<MidiMessage>& messages, u64 tick, int priority, const MidiChannelMessage& message) {
  const u8 channel = channel4(message.channel);
  switch (message.kind) {
    case MidiChannelMessageKind::ControlChange:
      messages.push_back({tick, priority, {static_cast<u8>(0xb0 | channel), message.parameter, data7(message.value)}});
      return;
    case MidiChannelMessageKind::ProgramChange:
      messages.push_back({tick, priority, {static_cast<u8>(0xc0 | channel), data7(message.value)}});
      return;
    case MidiChannelMessageKind::PitchBend: {
      const s32 value = std::clamp<s32>(message.value, -0x2000, 0x1fff) + 0x2000;
      messages.push_back({tick, priority,
                          {static_cast<u8>(0xe0 | channel), static_cast<u8>(value & 0x7f),
                           static_cast<u8>((value >> 7) & 0x7f)}});
      return;
    }
  }
}

void addEventMessages(std::vector<MidiMessage>& messages, const MidiEvent& event, Timebase timebase, u64& endTick) {
  const u64 tick = midiTick(timebase, event.tick);
  const size_t firstMessage = messages.size();
  std::visit(
      [&](const auto& payload) {
        using Payload = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<Payload, NoteDuration>) {
          const u64 noteEnd = std::max(midiTick(timebase, addTicks(event.tick, payload.duration)),
                                       addTicks(tick, payload.duration != 0));
          // Keep a zero-length output note's on/off pair in source order, including
          // a positive-duration note clipped at the last representable tick.
          const int noteOnPriority = noteEnd == tick ? 40 : event.priority;
          messages.push_back({tick, noteOnPriority,
                              {static_cast<u8>(0x90 | channel4(payload.channel)), data7(payload.key), payload.velocity}});
          // Close old gates before voice termination and the next
          // attack's controls. A later Note Off can revive a just-killed release
          // envelope in synthesizers that queue their DSP updates.
          messages.push_back({noteEnd,
                              noteEnd == tick ? 40 : midi::kNoteOffPriority,
                              {static_cast<u8>(0x80 | channel4(payload.channel)), data7(payload.key), 64}});
          endTick = std::max(endTick, noteEnd);
        } else if constexpr (std::is_same_v<Payload, BankSelect>) {
          const u8 status = static_cast<u8>(0xb0 | channel4(payload.channel));
          const u8 bankMsb = static_cast<u8>(payload.writeLsb ? (payload.bank >> 7) & 0x7f : payload.bank & 0x7f);
          messages.push_back({tick, event.priority,
                              {status, static_cast<u8>(MidiController::BankSelectMsb), bankMsb}});
          if (payload.writeLsb) {
            messages.push_back({tick, event.priority,
                                {status, static_cast<u8>(MidiController::BankSelectLsb),
                                 static_cast<u8>(payload.bank & 0x7f)}});
          }
        } else if constexpr (std::is_same_v<Payload, MidiChannelMessage>) {
          addChannelMessage(messages, tick, event.priority, payload);
        } else if constexpr (std::is_same_v<Payload, MidiMetaMessage>) {
          messages.push_back({tick, event.priority, metaEvent(payload.type, payload.data)});
        } else if constexpr (std::is_same_v<Payload, MidiSysExMessage>) {
          messages.push_back({tick, event.priority, sysexEvent(payload.data)});
        }
      },
      event.payload);
  for (size_t index = firstMessage; index < messages.size(); ++index) {
    messages[index].stitchOrder = event.stitchOrder;
  }
  endTick = std::max(endTick, tick);
}

void appendTrack(std::vector<u8>& bytes, const MidiTrack& track, Timebase timebase,
                 std::optional<MidiBankSelectStyle> reset) {
  // Convert absolute event ticks to SMF delta times after sorting all generated messages.
  std::vector<MidiMessage> messages;
  u64 endTick = midiTick(timebase, track.endTick);
  if (!track.name.empty()) {
    messages.push_back({0, -10, textMetaEvent(0x03, track.name)});
  }
  if (reset == MidiBankSelectStyle::MsbOnly) {
    constexpr std::array<u8, 10> gsReset{0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7};
    messages.push_back({0, -4, sysexEvent(gsReset)});
  } else if (reset == MidiBankSelectStyle::MsbAndLsb) {
    constexpr std::array<u8, 5> gm2Reset{0x7e, 0x7f, 0x09, 0x03, 0xf7};
    messages.push_back({0, -4, sysexEvent(gm2Reset)});
  }
  for (const auto& event : track.events) {
    addEventMessages(messages, event, timebase, endTick);
  }

  // Preserve insertion order for messages with the same tick and priority.
  std::ranges::stable_sort(messages, [](const MidiMessage& a, const MidiMessage& b) {
    if (a.tick != b.tick) {
      return a.tick < b.tick;
    }
    if (a.stitchOrder != b.stitchOrder) {
      return a.stitchOrder < b.stitchOrder;
    }
    return a.priority < b.priority;
  });
  messages.push_back({endTick, 1000, metaEvent(0x2f, std::span<const u8>())});

  writeAscii(bytes, "MTrk");
  const size_t sizeOffset = bytes.size();
  writeBe32(bytes, 0);
  u64 previousTick = 0;
  for (const auto& message : messages) {
    writeVariableLength(bytes, message.tick - previousTick);
    bytes.insert(bytes.end(), message.bytes.begin(), message.bytes.end());
    previousTick = message.tick;
  }

  // Fill the track length after writing directly into the final buffer.
  const u32 trackSize = static_cast<u32>(bytes.size() - sizeOffset - 4);
  for (u32 byte = 0; byte < 4; ++byte) {
    bytes[sizeOffset + byte] = static_cast<u8>(trackSize >> (24 - 8 * byte));
  }
}

}  // namespace

std::vector<u8> encodeMidiFile(const MidiSequence& sequence) {
  std::vector<u8> bytes;
  writeAscii(bytes, "MThd");
  writeBe32(bytes, 6);
  writeBe16(bytes, 1);
  writeBe16(bytes, static_cast<u16>(sequence.tracks.size()));
  writeBe16(bytes, static_cast<u16>(sequence.timebase.midiDivision()));

  std::array<bool, 256> initializedPorts{};
  for (const auto& track : sequence.tracks) {
    u8 port = 0;
    for (const auto& event : track.events) {
      if (const auto* meta = std::get_if<MidiMetaMessage>(&event.payload);
          meta && meta->type == 0x21 && meta->data.size() == 1) {
        port = meta->data.front();
        break;
      }
    }
    const auto reset = initializedPorts[port] ? std::nullopt : sequence.bankSelectStyle;
    appendTrack(bytes, track, sequence.timebase, reset);
    initializedPorts[port] = true;
  }
  return bytes;
}

}  // namespace vgmtrans::core
