#pragma once

#include "retail_ui_probe.h"
#include <array>
#include <limits>

namespace thps8::retail_ui {

struct ArenaEpoch {
  uint32_t arena = 0, slot = 0;
  uint64_t serial = 0;
  bool operator==(const ArenaEpoch&) const = default;
};
struct CloneMember {
  uint32_t clone = 0;
  PrimitiveMatch original;
};
struct UiCommandRecord {
  uint32_t command = 0, head = 0, observation = 0;
  uint64_t generation = 0;
  bool capture_admitted = false;
  bool cancelled = false;
  ArenaEpoch commands, clones;
  Status scope = Status::Unavailable;
  size_t count = 0;
  std::array<CloneMember, 256> members{};
};

// Caller supplies synchronization. Tokens exist only after an observed reset
// completes; a cyclic guest slot number alone is never an allocation epoch.
// Capacity exhaustion invalidates epochs; no forgotten live-address tombstone
// may later masquerade as a fresh publication in the same allocation epoch.
class UiCommandEpochs {
 public:
  ArenaEpoch BeginReset(uint32_t arena, uint32_t slot) noexcept {
    if (!arena || slot >= 8) { Invalidate(); return {}; }
    Slot* target = nullptr;
    for (auto& item : slots_) {
      if (item.key.arena == arena && item.key.slot == slot) { target = &item; break; }
      if (!item.key.arena && !target) target = &item;
    }
    const auto serial = Next();
    if (!target || !serial) { Invalidate(); return {}; }
    *target = {{arena, slot, serial}, false, true};
    return target->key;
  }
  void FinishReset(ArenaEpoch key) noexcept {
    if (!key.serial) return;
    for (auto& slot : slots_) if (slot.key == key && slot.resetting) {
      slot.ready = true; slot.resetting = false;
    }
  }
  ArenaEpoch Epoch(uint32_t arena, uint32_t index) const noexcept {
    for (const auto& slot : slots_)
      if (slot.ready && slot.key.arena == arena && slot.key.slot == index) return slot.key;
    return {};
  }
  bool Current(ArenaEpoch key) const noexcept {
    return key.serial && Epoch(key.arena, key.slot) == key;
  }
  uint64_t Publish(UiCommandRecord record) noexcept {
    if (!record.command || !record.head || record.count > record.members.size() ||
        !Current(record.commands) || !Current(record.clones)) return 0;
    for (auto& item : records_) {
      if (item.command != record.command) continue;
      if (Current(item.commands) && Current(item.clones)) {
        // A second publication to live storage is ambiguous, not an update.
        for (auto& slot : slots_) if (slot.key == item.commands) slot.ready = false;
        item = {}; return 0;
      }
      item = {};
    }
    record.generation = Next();
    record.capture_admitted = false;
    record.cancelled = false;
    if (!record.generation) { Invalidate(); return 0; }
    for (auto& item : records_) {
      if (!item.generation || !Current(item.commands) || !Current(item.clones)) {
        item = record; return record.generation;
      }
    }
    Invalidate(); return 0;
  }
  bool Claim(uint32_t command, uint32_t head, UiCommandRecord& out) const noexcept {
    out = {};
    for (const auto& item : records_) {
      if (item.command != command || item.head != head || !item.generation || item.cancelled ||
          !Current(item.commands) || !Current(item.clones)) continue;
      out = item; return true;
    }
    return false;
  }
  void Cancel(uint64_t generation) noexcept {
    // Keep the address tombstone until its epoch retires, even after unwind.
    for (auto& item : records_) if (generation && item.generation == generation) item.cancelled = true;
  }
  bool AdmitCapture(uint64_t generation) noexcept {
    for (auto& item : records_) {
      if (generation && item.generation == generation && !item.cancelled && !item.capture_admitted &&
          Current(item.commands) && Current(item.clones)) {
        item.capture_admitted = true; return true;
      }
    }
    return false;
  }
  bool Live(uint64_t generation) const noexcept {
    for (const auto& item : records_)
      if (generation && item.generation == generation && !item.cancelled &&
          Current(item.commands) && Current(item.clones)) return true;
    return false;
  }
  void Invalidate() noexcept {
    slots_.fill({}); records_.fill({});
  }
 private:
  uint64_t Next() noexcept {
    if (serial_ == std::numeric_limits<uint64_t>::max()) return 0;
    return ++serial_;
  }
  struct Slot { ArenaEpoch key; bool ready = false, resetting = false; };
  std::array<Slot, 16> slots_{};
  std::array<UiCommandRecord, 8> records_{};
  uint64_t serial_ = 0;
};

inline PrimitiveMatch MatchClone(const UiCommandRecord& record, uint32_t clone) noexcept {
  PrimitiveMatch result;
  result.status = record.scope;
  if (record.scope != Status::Complete) return result;
  if (record.count > record.members.size()) { result.status = Status::Malformed; return result; }
  result.status = Status::Missing;
  bool found = false;
  for (size_t i = 0; clone && i < record.count; ++i) {
    if (record.members[i].clone != clone) continue;
    if (found) { result = {}; result.status = Status::Malformed; return result; }
    result = record.members[i].original; found = true;
  }
  return result;
}

}  // namespace thps8::retail_ui
