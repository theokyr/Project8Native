#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

namespace thps8::native_render {

// Pure CP-thread-confined mechanism, NOT connected to SDK upload/draw hooks.
// Callers must validate the clear's shader/fetch/layout and provide trusted
// buffer-generation and exact per-window GPU-page write identities. No guest
// memory reads, residency hashes, SDK entry pointers, allocations or GPU calls.
class RetailClearPayloadCache {
 public:
  static constexpr uint32_t kCapacity = 64;
  static constexpr uint32_t kPayloadBytes = 84;
  static constexpr uint32_t kBufferBytes = 0x20000000;

  struct Key {
    uint64_t buffer_generation = 0;
    uint32_t base = 0;
    // Exact original physical-fetch descriptor, not a binding-array index.
    uint32_t descriptor_0 = 0, descriptor_1 = 0;
    bool operator==(const Key&) const = default;
  };
  struct Handle {
    uint64_t buffer_generation = 0, registration = 0;
    uint32_t slot = kCapacity;
    bool operator==(const Handle&) const = default;
  };
  struct DrawToken {
    uint64_t buffer_generation = 0, serial = 0;
    bool operator==(const DrawToken&) const = default;
  };
  struct Snapshot {
    Key key{};
    Handle registration{};
    DrawToken current_draw{};
    // Original successful staging transaction, NEVER relabelled as this draw.
    uint64_t upload_serial = 0, page_write_sequence = 0;
    std::array<uint8_t, kPayloadBytes> bytes{};
  };

  // Generations strictly increase across actual buffer lifetimes. Reusing a
  // VkBuffer handle or restarting a counter is not a new trusted generation.
  bool BindBuffer(uint64_t generation) noexcept {
    if (!generation || generation <= generation_) {
      InvalidateBuffer();
      return false;
    }
    Clear();
    generation_ = generation;
    bound_ = true;
    last_registration_ = last_upload_ = last_draw_ = 0;
    return true;
  }
  void InvalidateBuffer() noexcept {
    Clear();
    bound_ = false;
  }
  // Retire registrations but do not recycle their identities in this lifetime.
  void Clear() noexcept {
    slots_ = {};
    next_eviction_ = 0;
    upload_active_ = false;
    active_draw_ = {};
  }

  Handle Register(const Key& key) noexcept {
    if (!bound_ || upload_active_ || key.buffer_generation != generation_ ||
        !RangeValid(key.base, kPayloadBytes)) return {};
    for (uint32_t i = 0; i < kCapacity; ++i) {
      if (slots_[i].handle.registration && slots_[i].key == key)
        return slots_[i].handle;
    }
    if (last_registration_ == std::numeric_limits<uint64_t>::max()) {
      InvalidateBuffer();
      return {};
    }
    const uint32_t index = next_eviction_;
    next_eviction_ = (next_eviction_ + 1) % kCapacity;
    Slot& slot = slots_[index];
    slot = {};
    slot.key = key;
    slot.handle = {generation_, ++last_registration_, index};
    return slot.handle;
  }

  // Enumerate exact registered windows for caller-side MaxWriteSeq queries.
  bool Window(uint32_t index, Key* key, Handle* handle) const noexcept {
    if (key) *key = {};
    if (handle) *handle = {};
    if (!bound_ || !key || !handle || index >= kCapacity ||
        !slots_[index].handle.registration) return false;
    *key = slots_[index].key;
    *handle = slots_[index].handle;
    return true;
  }

  bool BeginUpload(uint64_t serial) noexcept {
    if (!bound_ || upload_active_ || !serial || serial <= last_upload_) {
      InvalidatePublications();
      upload_active_ = false;
      return false;
    }
    last_upload_ = serial;
    upload_active_ = true;
    for (auto& slot : slots_) {
      slot.touched = false;
      slot.pending = {};
      slot.coverage = {};
    }
    return true;
  }

  // Feed only bytes already copied into a real staging mapping. Arbitrarily
  // large upload chunks may overlap a registered interior 84-byte window.
  bool ObserveCopiedBytes(uint32_t destination, const uint8_t* staged,
                          uint32_t length) noexcept {
    if (!bound_ || !upload_active_ || !RangeValid(destination, length) ||
        (length && (!staged || reinterpret_cast<uintptr_t>(staged) >
            std::numeric_limits<uintptr_t>::max() - length))) {
      InvalidatePublications();
      upload_active_ = false;
      return false;
    }
    if (!length) return true;
    const uint32_t end = destination + length;
    for (auto& slot : slots_) {
      if (!slot.handle.registration) continue;
      const uint32_t first = destination > slot.key.base ? destination : slot.key.base;
      const uint32_t slot_end = slot.key.base + kPayloadBytes;
      const uint32_t last = end < slot_end ? end : slot_end;
      if (first >= last) continue;
      slot.touched = true;
      slot.valid = false;
      const uint32_t offset = first - slot.key.base;
      const uint32_t count = last - first;
      std::memcpy(slot.pending.data() + offset, staged + (first - destination), count);
      for (uint32_t i = offset; i < offset + count; ++i) slot.coverage[i] = true;
    }
    return true;
  }

  // Sequences correspond to Window(slot)'s exact range AFTER real upload
  // stamping; never use a later residency-entry restamp/adopted hash identity.
  // Return value reports transaction success, NOT publication completeness.
  // Each window still requires complete coverage and a nonzero exact sequence;
  // ReadCurrent is the sole authority that a reusable publication exists.
  bool FinishUpload(bool success,
                    const std::array<uint64_t, kCapacity>& page_sequences) noexcept {
    if (!bound_ || !upload_active_) {
      InvalidatePublications();
      return false;
    }
    upload_active_ = false;
    for (uint32_t i = 0; i < kCapacity; ++i) {
      Slot& slot = slots_[i];
      if (!slot.touched) continue;
      bool complete = success && page_sequences[i] != 0;
      for (bool covered : slot.coverage) complete &= covered;
      if (!complete) continue;
      slot.bytes = slot.pending;
      slot.upload_serial = last_upload_;
      slot.page_sequence = page_sequences[i];
      slot.valid = true;
    }
    return success;
  }

  DrawToken BeginDraw(uint64_t serial) noexcept {
    if (!bound_ || active_draw_.serial || !serial || serial <= last_draw_) {
      active_draw_ = {};
      return {};
    }
    last_draw_ = serial;
    active_draw_ = {generation_, serial};
    return active_draw_;
  }
  bool EndDraw(DrawToken token) noexcept {
    const bool matched = token.serial && token == active_draw_;
    active_draw_ = {};
    return matched;
  }

  bool ReadCurrent(DrawToken draw, Handle handle, const Key& key,
                   uint64_t current_page_sequence, Snapshot* out) noexcept {
    if (!out) return false;
    *out = {};
    if (!bound_ || upload_active_ || !draw.serial || draw != active_draw_ ||
        handle.slot >= kCapacity || !handle.registration ||
        handle.buffer_generation != generation_) return false;
    Slot& slot = slots_[handle.slot];
    // A stale handle cannot invalidate a newly registered occupant.
    if (slot.handle != handle) return false;
    if (key != slot.key || !current_page_sequence ||
        current_page_sequence != slot.page_sequence) {
      slot.valid = false;
      return false;
    }
    if (!slot.valid) return false;
    out->key = slot.key;
    out->registration = slot.handle;
    out->current_draw = draw;
    out->upload_serial = slot.upload_serial;
    out->page_write_sequence = slot.page_sequence;
    out->bytes = slot.bytes;
    return true;
  }

 private:
  struct Slot {
    Key key{};
    Handle handle{};
    std::array<uint8_t, kPayloadBytes> bytes{}, pending{};
    std::array<bool, kPayloadBytes> coverage{};
    uint64_t upload_serial = 0, page_sequence = 0;
    bool valid = false, touched = false;
  };
  static bool RangeValid(uint32_t base, uint32_t length) noexcept {
    return base <= kBufferBytes && length <= kBufferBytes - base;
  }
  void InvalidatePublications() noexcept {
    for (auto& slot : slots_) slot.valid = false;
  }

  std::array<Slot, kCapacity> slots_{};
  uint64_t generation_ = 0, last_registration_ = 0, last_upload_ = 0, last_draw_ = 0;
  uint32_t next_eviction_ = 0;
  bool bound_ = false, upload_active_ = false;
  DrawToken active_draw_{};
};

}  // namespace thps8::native_render
