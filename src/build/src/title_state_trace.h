#pragma once

#include "title_state_types.h"

#include <string>
#include <string_view>

namespace thps8::state {

inline constexpr unsigned kTitleStateTraceVersion = 1;

struct TraceIdentity {
  std::string build_id;
  std::string media_id;
  std::string evidence_id;
};

// Stable wire names. Unknown/sentinel values are rejected rather than emitted
// as integers so an enum addition cannot silently change the trace contract.
[[nodiscard]] std::string_view StableName(EventKind value);
[[nodiscard]] std::string_view StableName(StateDomain value);
[[nodiscard]] std::string_view StableName(HistoryResetReason value);
[[nodiscard]] std::string_view StableName(DiagnosticCode value);

// Produces deterministic JSON Lines. The document contains a versioned header,
// a complete enum manifest, then either an explicit gap/resync record or event
// records. Caller-supplied IDs are deliberately restricted to opaque tokens;
// paths, whitespace and pointer-shaped values are rejected.
[[nodiscard]] std::string SerializeTitleStateTrace(
    const TraceIdentity& identity, const TraceRead& trace);

}  // namespace thps8::state
