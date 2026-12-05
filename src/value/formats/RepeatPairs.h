/*
 * VGMTrans (c) 2002-2026
 * Licensed under the zlib license,
 * refer to the included LICENSE.txt file
 */

#pragma once

#include "value/model/MetadataModel.h"

#include <map>
#include <vector>

namespace vgmtrans::formats {

struct PairedRepeat {
  core::Address bodyStart;
  core::Address afterEnd;
  u32 totalPlays;
  u8 slot;

  [[nodiscard]] bool isInfinite() const { return totalPlays == 0; }
};

// A break belongs to the innermost open repeat. Its destination is known once that repeat closes.
class RepeatPairs {
public:
  [[nodiscard]] size_t depth() const { return open_.size(); }

  void begin(u32 command, core::Address bodyStart, u32 totalPlays, u8 slot) {
    open_.push_back({.command = command, .repeat = {.bodyStart = bodyStart, .totalPlays = totalPlays, .slot = slot}});
  }

  void addBreak(u32 command) {
    if (!open_.empty()) {
      open_.back().breaks.push_back(command);
    }
  }

  const PairedRepeat* end(u32 command, core::Address afterEnd) {
    if (open_.empty()) {
      return nullptr;
    }
    auto& open = open_.back();
    open.repeat.afterEnd = afterEnd;
    byCommand_.emplace(open.command, open.repeat);
    for (const u32 branch : open.breaks) {
      byCommand_.emplace(branch, open.repeat);
    }
    const auto match = byCommand_.emplace(command, open.repeat).first;
    open_.pop_back();
    return &match->second;
  }

  [[nodiscard]] const PairedRepeat* find(u32 command) const {
    const auto match = byCommand_.find(command);
    return match == byCommand_.end() ? nullptr : &match->second;
  }

private:
  struct OpenRepeat {
    u32 command;
    PairedRepeat repeat;
    std::vector<u32> breaks;
  };
  std::vector<OpenRepeat> open_;
  std::map<u32, PairedRepeat> byCommand_;
};

}  // namespace vgmtrans::formats
