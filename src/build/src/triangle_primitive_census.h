#pragma once

// V304 value-only passive witness. No SDK calls, guest reads/writes, arithmetic
// oracle, callbacks, borrowed pointers, or mutation of V299/V301 observer state.
// Guest addresses and thread identity below are numeric comparison tokens only.
#include "collision_query_census.h"
#include <array>
#include <cstdint>
#include <limits>

namespace thps8::triangle_primitive {
using Words = std::array<std::uint32_t, 4>;
inline constexpr unsigned kLimit = 128;
inline constexpr std::uint32_t kDefaultStride = 256;

struct Hit {
  Words normal{};
  std::uint32_t fraction = 0, index = 0; // H+16 and H+32, NOT H+20.
  bool operator==(const Hit&) const = default;
};
struct Controls {
  std::uint32_t host = 0, guest = 0;
  bool native_backend = false;
  bool operator==(const Controls&) const = default;
};
struct Input {
  std::array<Words, 3> vertices{};
  std::array<Words, 2> endpoints{};
  Hit initial{}; // Normal/index are opaque, possibly uninitialized-looking bits.
  std::uint32_t depth = 0; // H+64 index depth, not observer or traversal nesting.
  Controls controls{};
  bool operator==(const Input&) const = default;
};
struct Output {
  Hit result{};
  std::uint32_t predicate = 0, depth = 0;
  Controls controls{};
  bool operator==(const Output&) const = default;
};
struct Identity {
  collision_query::TraversalOrigin origin{};
  std::uint64_t core_entry = 0, leaf_id = 0, frame_id = 0,
                parent_frame_id = 0, chain_id = 0;
  unsigned frame_depth = 0;
  std::uint32_t frame_sp = 0, t = 0, k = 0, record = 0,
                leaf = 0, child = 0, collector = 0, metadata = 0,
                resource16 = 0, resource20 = 0;
  bool operator==(const Identity&) const = default;
};

inline bool Serial(std::uint64_t value) noexcept {
  return value && value != UINT64_MAX;
}
inline void Increment(std::uint64_t& value, bool& saturated) noexcept {
  if (value == UINT64_MAX) saturated = true;
  else ++value;
}
inline std::uint64_t ReserveSerial(std::uint64_t& value, bool& saturated) noexcept {
  if (value >= UINT64_MAX - 1) {
    saturated = true;
    return 0;
  }
  return ++value;
}
inline bool Range(std::uint32_t address, std::uint32_t bytes,
                  std::uint32_t alignment = 1) noexcept {
  return address && bytes && alignment && !(alignment & (alignment - 1)) &&
         !(address & (alignment - 1)) && address <= UINT32_MAX - (bytes - 1);
}
inline bool ValidIdentity(const Identity& id) noexcept {
  const auto& origin = id.origin;
  return core_clock::Qualified(origin.identity) &&
         Serial(origin.identity.iteration) && Serial(origin.identity.ticket) &&
         Serial(origin.query_id) && Serial(origin.child_visit) &&
         Serial(origin.object_visit) && Serial(id.core_entry) &&
         Serial(id.leaf_id) && Serial(id.frame_id) && Serial(id.chain_id) &&
         id.frame_depth && id.frame_depth <= 64 &&
         (id.frame_depth == 1 ? id.parent_frame_id == 0 :
          Serial(id.parent_frame_id) && id.parent_frame_id < id.frame_id) &&
         Range(origin.identity.component, 416, 16) &&
         origin.query == origin.identity.component + 192 &&
         Range(origin.cache, 52, 4) && Range(id.frame_sp, 1232, 16) &&
         id.frame_sp > 368 && Range(id.frame_sp - 368, 160, 16) &&
         Range(id.t, 104, 16) && Range(id.k, 16, 16) &&
         id.record == id.frame_sp + 224 &&
         Range(id.leaf, 24, 4) && Range(id.child, 64, 16) &&
         Range(id.collector, 8, 4) && Range(id.resource16, 16, 4) &&
         Range(id.resource20, 36, 4);
  // Metadata is an opaque copied token, not dereferenced here; zero is allowed.
}
inline bool SupportedControls(Controls controls) noexcept {
  const auto a = controls.host, b = controls.guest;
  return controls.native_backend && !((a | b) & ~0xFFFFu) &&
         !((a | b) & 0x6000) && (a & 0x1F80) == 0x1F80 &&
         (b & 0x1F80) == 0x1F80 && !((a ^ b) & 0xE040);
  // Sticky status bits may differ. Flush controls may legitimately CHANGE
  // between input and output; qualify each seam independently, never equate them.
}
inline bool EntryMatches(const Identity& id, std::uint64_t caller,
                         std::uint64_t target, std::uint32_t sp,
                         std::uint32_t a3, std::uint32_t a4, std::uint32_t a5,
                         std::uint32_t a6, std::uint32_t r24,
                         std::uint32_t r30, std::uint32_t r31) noexcept {
  return ValidIdentity(id) && caller == 0x8245E2DC && target == 0x82453BE0 &&
         sp == id.frame_sp - 208 && a3 == sp + 80 && a4 == id.child &&
         a5 == id.t + 32 && a6 == sp + 96 && r24 == id.t &&
         r30 == id.record && r31 == id.collector;
}
inline bool SeamMatches(const Identity& id, std::uint32_t sp,
                        std::uint32_t out, std::uint32_t segment,
                        std::uint32_t child, std::uint32_t hit) noexcept {
  return ValidIdentity(id) && sp == id.frame_sp - 368 &&
         out == id.frame_sp - 128 && segment == id.t + 32 &&
         child == id.child && hit == id.frame_sp - 112;
}

inline bool ValidStride(std::uint32_t stride) noexcept {
  return stride && stride <= 1024;
}
inline bool Selected(std::uint64_t invocation, std::uint32_t stride) noexcept {
  return Serial(invocation) && ValidStride(stride) &&
         (invocation <= 8 || invocation % stride == 0);
}
enum class Kind { Invalid, Skip, Publish, Suppressed };
struct Decision {
  Kind kind = Kind::Invalid;
  std::uint64_t invocation = 0, publication = 0;
};
struct Budget {
  std::uint64_t admitted = 0, selected = 0, reserved = 0,
                suppressed = 0, skipped = 0;
  bool saturated = false;
  Decision Next(std::uint32_t stride) noexcept {
    if (!ValidStride(stride)) return {};
    const auto invocation = ReserveSerial(admitted, saturated);
    if (!invocation) return {};
    if (!Selected(invocation, stride)) {
      Increment(skipped, saturated);
      return {Kind::Skip, invocation, 0};
    }
    Increment(selected, saturated);
    if (reserved >= kLimit) {
      Increment(suppressed, saturated);
      return {Kind::Suppressed, invocation, 0};
    }
    // Reserved includes censored/unwound sampled invocations. Actual successful
    // log publication is a separate runtime counter; there is no refund.
    return {Kind::Publish, invocation, ++reserved};
  }
};

struct Gate {
  std::uint64_t generation = 0;
  unsigned depth = 0;
  bool saturated = false;
  std::uint64_t Enter() noexcept {
    if (depth == std::numeric_limits<unsigned>::max()) {
      saturated = true;
      return 0;
    }
    ++depth;
    const auto token = ReserveSerial(generation, saturated);
    return depth == 1 && !saturated ? token : 0;
  }
  void Exit() noexcept {
    if (!depth) { saturated = true; return; }
    --depth;
  }
  bool Matches(std::uint64_t token) const noexcept {
    return !saturated && depth == 1 && Serial(token) && token == generation;
  }
};

struct Record {
  Identity identity{};
  std::uint64_t invocation = 0, publication = 0;
  Input input{};
  Output output{};
  bool begun = false, input_seen = false, output_seen = false,
       normal_return = false, invalidated = false, nested = false;

  void Invalidate(bool nested_entry = false) noexcept {
    invalidated = true;
    nested |= nested_entry;
  }
  bool Begin(const Identity& value, std::uint64_t serial,
             std::uint64_t slot) noexcept {
    if (begun || invalidated || !ValidIdentity(value) || !Serial(serial) ||
        slot > kLimit) {
      Invalidate();
      return false;
    }
    identity = value; invocation = serial; publication = slot; begun = true;
    return true;
  }
  bool CaptureInput(const Identity& live, const Input& value) noexcept {
    if (!begun || input_seen || output_seen || normal_return || invalidated) {
      Invalidate(); return false;
    }
    input = value; input_seen = true;
    if (live != identity || value.depth != 0) { Invalidate(); return false; }
    return true;
  }
  bool CaptureOutput(const Identity& live, const Output& value) noexcept {
    if (!begun || !input_seen || output_seen || normal_return || invalidated) {
      Invalidate(); return false;
    }
    output = value; output_seen = true;
    if (live != identity) {
      Invalidate(); return false;
    }
    // Do not enforce expected arithmetic/unchanged rejection here: a genuine
    // output mismatch must reach the offline verifier, not disappear as censor.
    // This includes an unexpected output depth or predicate byte.
    return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    if (begun) normal_return = true; // Literal return survives lost identity.
  }
  bool Qualified(bool identity_live) const noexcept {
    return begun && input_seen && output_seen && normal_return &&
           !invalidated && identity_live;
  }
  const char* Outcome(bool identity_live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !identity_live) return "invalid_identity";
    if (!normal_return) return "unwind";
    if (!input_seen) return "missing_input";
    if (!output_seen) return "missing_output";
    return "normal";
  }
};
} // namespace thps8::triangle_primitive
