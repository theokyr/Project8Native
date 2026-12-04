#include "title_state_trace.h"

#include <array>
#include <stdexcept>

namespace thps8::state {
namespace {

template <typename Enum, std::size_t Size>
std::string_view Lookup(Enum value,
                        const std::array<std::string_view, Size>& names,
                        std::string_view type) {
  const auto index = static_cast<std::size_t>(value);
  if (index >= names.size()) {
    throw std::invalid_argument(std::string("unknown ") + std::string(type));
  }
  return names[index];
}

constexpr std::array<std::string_view,
                     static_cast<std::size_t>(EventKind::Count)>
    kEventKindNames = {
    "snapshot_published", "phase_changed",       "identity_changed",
    "scheduler_suspended", "scheduler_resumed", "history_reset",
    "shutdown_started",    "shutdown_completed", "invalid_observation",
};

constexpr std::array<std::string_view, kStateDomainCount> kDomainNames = {
    "phase",          "frontend",       "gameplay",       "pause_modal",
    "loading",        "movie",          "cinematic",      "level_zone",
    "skater",         "camera",         "replay",         "nail_the_trick",
    "bail_ragdoll",   "goal_tutorial",  "save_load",      "profile_sign_in",
    "particle_emitter", "ui_tree",      "renderer",       "shutdown",
};

constexpr std::array<std::string_view,
                     static_cast<std::size_t>(HistoryResetReason::Count)>
    kHistoryResetNames = {
    "spawn",                   "despawn",
    "identity_reuse",          "warp",
    "teleport",                "respawn",
    "camera_identity_cut",     "camera_shot_cut",
    "camera_projection_cut",   "hierarchy_parent_change",
    "skeleton_topology_change", "animation_hard_reset",
    "emitter_pool_reset",      "ui_tree_replacement",
    "replay_seek",             "replay_reset",
    "pause_transition",        "source_invalidated",
    "level_generation",
    "load_generation",         "renderer_recovery",
    "shutdown",
};

constexpr std::array<std::string_view,
                     static_cast<std::size_t>(DiagnosticCode::Count)>
    kDiagnosticNames = {
    "none",
    "wrong_writer",
    "invalid_phase",
    "invalid_domain",
    "zero_identity",
    "suspension_reason_missing",
    "invalid_suspension_reason",
    "resume_reason_present",
    "invalid_history_reset_reason",
    "invalid_shutdown_transition",
    "observation_after_shutdown",
};

constexpr std::array<std::string_view, 4> kSuspensionReasonNames = {
    "os_suspend", "debugger_stop", "loading", "device_recovery",
};

static_assert(kEventKindNames.size() == static_cast<std::size_t>(EventKind::Count));
static_assert(kDomainNames.size() == static_cast<std::size_t>(StateDomain::Count));
static_assert(kHistoryResetNames.size() == kHistoryResetReasons.size());
static_assert(kHistoryResetNames.size() ==
              static_cast<std::size_t>(HistoryResetReason::Count));
static_assert(kDiagnosticNames.size() ==
              static_cast<std::size_t>(DiagnosticCode::Count));

void ValidateId(std::string_view value, std::string_view label) {
  if (value.empty() || value.size() > 160) {
    throw std::invalid_argument(std::string(label) +
                                " must be a non-empty opaque token");
  }
  for (const unsigned char ch : value) {
    const bool ascii_alphanumeric =
        (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9');
    if (!(ascii_alphanumeric || ch == '.' || ch == '_' || ch == '-' ||
          ch == ':' || ch == '+')) {
      throw std::invalid_argument(std::string(label) +
                                  " contains a non-token character");
    }
  }
  // Pointer-shaped tokens are not evidence identities.
  if (value.size() > 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
    throw std::invalid_argument(std::string(label) +
                                " must not be a pointer-shaped value");
  }
}

void AppendQuoted(std::string& out, std::string_view value) {
  out.push_back('"');
  for (const unsigned char ch : value) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (ch < 0x20) {
          constexpr char hex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(hex[ch >> 4]);
          out.push_back(hex[ch & 0xf]);
        } else {
          out.push_back(static_cast<char>(ch));
        }
    }
  }
  out.push_back('"');
}

template <typename Enum, std::size_t Size>
void AppendEnumManifest(std::string& out, std::string_view type,
                        const std::array<std::string_view, Size>& names) {
  for (std::size_t index = 0; index < names.size(); ++index) {
    out += "{\"record\":\"enum\",\"type\":";
    AppendQuoted(out, type);
    out += ",\"value\":" + std::to_string(index) + ",\"name\":";
    AppendQuoted(out, names[index]);
    out += "}\n";
  }
}

void AppendOptionalName(std::string& out, std::string_view key,
                        const std::optional<StateDomain>& value) {
  out += ",\"" + std::string(key) + "\":";
  if (value) AppendQuoted(out, StableName(*value)); else out += "null";
}

void AppendOptionalName(std::string& out, std::string_view key,
                        const std::optional<HistoryResetReason>& value) {
  out += ",\"" + std::string(key) + "\":";
  if (value) AppendQuoted(out, StableName(*value)); else out += "null";
}

void AppendSuspensionReason(
    std::string& out,
    const std::optional<SchedulerSuspensionReason>& value) {
  out += ",\"suspension_reason\":";
  if (value) {
    AppendQuoted(out, Lookup(*value, kSuspensionReasonNames,
                             "SchedulerSuspensionReason"));
  } else {
    out += "null";
  }
}

}  // namespace

std::string_view StableName(EventKind value) {
  return Lookup(value, kEventKindNames, "EventKind");
}
std::string_view StableName(StateDomain value) {
  return Lookup(value, kDomainNames, "StateDomain");
}
std::string_view StableName(HistoryResetReason value) {
  return Lookup(value, kHistoryResetNames, "HistoryResetReason");
}
std::string_view StableName(DiagnosticCode value) {
  return Lookup(value, kDiagnosticNames, "DiagnosticCode");
}

std::string SerializeTitleStateTrace(const TraceIdentity& identity,
                                     const TraceRead& trace) {
  ValidateId(identity.build_id, "build_id");
  ValidateId(identity.media_id, "media_id");
  ValidateId(identity.evidence_id, "evidence_id");

  std::string out =
      "{\"record\":\"header\",\"format\":\"thps8-title-state-trace\","
      "\"version\":" + std::to_string(kTitleStateTraceVersion) +
      ",\"build_id\":";
  AppendQuoted(out, identity.build_id);
  out += ",\"media_id\":";
  AppendQuoted(out, identity.media_id);
  out += ",\"evidence_id\":";
  AppendQuoted(out, identity.evidence_id);
  out += "}\n";

  AppendEnumManifest<EventKind>(out, "EventKind", kEventKindNames);
  AppendEnumManifest<StateDomain>(out, "StateDomain", kDomainNames);
  AppendEnumManifest<HistoryResetReason>(out, "HistoryResetReason",
                                         kHistoryResetNames);
  AppendEnumManifest<DiagnosticCode>(out, "DiagnosticCode", kDiagnosticNames);

  if (trace.gap) {
    const auto& gap = *trace.gap;
    if (!gap.resync_snapshot) {
      throw std::invalid_argument("trace gap requires a resync snapshot");
    }
    out += "{\"record\":\"gap\",\"requested\":" +
           std::to_string(gap.requested) + ",\"oldest_available\":" +
           std::to_string(gap.oldest_available) +
           ",\"next_after_resync\":" +
           std::to_string(gap.next_after_resync) +
           ",\"snapshot_generation\":" +
           std::to_string(gap.resync_snapshot->snapshot_generation) +
           ",\"history_generation\":" +
           std::to_string(gap.resync_snapshot->history_generation) + "}\n";
  }

  for (const auto& event : trace.events) {
    out += "{\"record\":\"event\",\"event_generation\":" +
           std::to_string(event.event_generation) +
           ",\"snapshot_generation_before\":" +
           std::to_string(event.snapshot_generation_before) +
           ",\"snapshot_generation_after\":" +
           std::to_string(event.snapshot_generation_after) +
           ",\"history_generation\":" +
           std::to_string(event.history_generation) + ",\"kind\":";
    AppendQuoted(out, StableName(event.kind));
    AppendOptionalName(out, "domain", event.domain);
    AppendOptionalName(out, "history_reset_reason", event.history_reset_reason);
    AppendSuspensionReason(out, event.suspension_reason);
    out += ",\"diagnostic\":";
    AppendQuoted(out, StableName(event.diagnostic));
    // Deliberately omit free-form detail: typed diagnostics are sufficient for
    // a contract ledger and cannot accidentally disclose host paths.
    out += "}\n";
  }
  out += "{\"record\":\"cursor\",\"next\":" +
         std::to_string(trace.cursor.next) + "}\n";
  return out;
}

}  // namespace thps8::state
