#pragma once
// Value-only natural FD0 type/decision lifecycle. No computed normal oracle,
// synthetic guest invocation, return override, or arbitrary callback coverage.
#include "collector_writer_census.h"

namespace thps8::collector_orientation {
using Words = collector_writer::Words;
using Controls = collector_writer::Controls;
using Snapshot = collector_writer::Snapshot;
using Callback = collector_writer::Callback;
using Gate = collector_writer::Gate;
using Budget = collector_writer::Budget;
using collector_writer::Serial;
using collector_writer::ValidStride;
inline constexpr unsigned kLimit = 128;
inline constexpr std::uint32_t kTypePc = 0x82201030; // AFTER literal type-helper return.
inline constexpr std::uint32_t kDecisionPc = 0x82201174; // AFTER fcmpu, BEFORE branch1178.
struct Identity {
  collector_writer::Identity parent{};
  std::uint64_t callback_ordinal = 0, token = 0;
  bool operator==(const Identity&) const = default;
};
inline bool ValidIdentity(const Identity& id, const Callback& cb) noexcept {
  return collector_writer::ValidIdentity(id.parent) && Serial(id.callback_ordinal) &&
         Serial(id.token) && cb.ordinal == id.callback_ordinal &&
         collector_writer::CallbackMatches(id.parent, cb);
}
struct Comparison {
  std::uint64_t dot_f64 = 0, threshold_f64 = 0;
  std::uint32_t cr6 = 0; // Actual SDK nibble LT8/GT4/EQ2/UN1; anomalies stay raw.
  Controls controls{};
};
struct Record {
  Identity identity{};
  Callback entry{};
  Words context_words{}; // Live record {child,key,transform,parent}; numeric only.
  std::uint64_t invocation = 0, publication = 0;
  std::uint32_t type = 0, ultimate = 0;
  Controls type_controls{};
  Comparison comparison{};
  Snapshot scratch{}, published{}, after{};
  bool begun = false, scratch_seen = false, type_seen = false, decision_seen = false,
       publication_seen = false, normal_return = false, after_seen = false,
       invalidated = false, nested = false;
  void Invalidate(bool reentry = false) noexcept { invalidated = true; nested |= reentry; }
  bool Begin(const Identity& id, const Callback& cb, const Words& context,
             std::uint64_t serial, std::uint64_t slot) noexcept {
    if (begun || invalidated || !ValidIdentity(id, cb) || !Serial(serial) || slot > kLimit) {
      Invalidate(); return false;
    }
    identity = id; entry = cb; context_words = context;
    invocation = serial; publication = slot; begun = true; return true;
  }
  bool Active(const Identity& live) const noexcept {
    return begun && !invalidated && !normal_return && live == identity;
  }
  bool Scratch(const Identity& live, const Snapshot& value) noexcept {
    if (!Active(live) || scratch_seen || type_seen || decision_seen || publication_seen) {
      Invalidate(); return false;
    }
    scratch = value; scratch_seen = true; return true;
  }
  bool Type(const Identity& live, std::uint32_t value, Controls controls) noexcept {
    if (!Active(live) || !scratch_seen || type_seen || decision_seen || publication_seen) {
      Invalidate(); return false;
    }
    type = value; type_controls = controls; type_seen = true; return true;
  }
  bool Decision(const Identity& live, const Comparison& value) noexcept {
    if (!Active(live) || !type_seen || decision_seen || publication_seen) {
      Invalidate(); return false;
    }
    comparison = value; decision_seen = true;
    // Type !=6 or malformed CR is a raw contract anomaly, not identity failure.
    return true;
  }
  bool Published(const Identity& live, const Snapshot& value, std::uint32_t context) noexcept {
    if (!Active(live) || !scratch_seen || !type_seen || publication_seen) {
      Invalidate(); return false;
    }
    published = value; ultimate = context; publication_seen = true; return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    if (begun) normal_return = true;
  }
  bool After(const Identity& live, const Snapshot& value) noexcept {
    if (!begun || !normal_return || after_seen || invalidated || live != identity) {
      Invalidate(); return false;
    }
    after = value; after_seen = true; return true;
  }
  bool CompleteStages() const noexcept {
    return (!scratch_seen || type_seen) && (!type_seen || type != 6 || decision_seen);
  }
  bool Qualified(bool live) const noexcept {
    return begun && publication && publication <= kLimit && normal_return && after_seen &&
           !invalidated && !nested && live && CompleteStages();
  }
  bool Less() const noexcept { return decision_seen && (comparison.cr6 & 8); }
  const char* Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !live) return "invalid_identity";
    if (!normal_return) return "callback_unwind";
    if (!after_seen || !CompleteStages()) return "missing_stage";
    if (!scratch_seen) return "no_scratch_returned";
    if (!decision_seen) return "non_orientation_type_returned";
    return "orientation_comparison_observed";
  }
};
} // namespace thps8::collector_orientation
