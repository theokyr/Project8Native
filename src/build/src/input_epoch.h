#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace thps8::input {

using Tick = std::uint64_t;
using Generation = std::uint64_t;
using DeviceId = std::uint64_t;

// ActionId is deliberately opaque. The title-derived action census belongs in
// a separate evidence-backed layer; this foundation must not invent it.
struct ActionId {
  std::uint32_t value = 0;

  friend bool operator==(const ActionId&, const ActionId&) = default;
};

struct ActionLevel {
  ActionId action;
  std::int32_t value = 0;
  bool active = false;
  // Producers latch every semantic transition due for this tick. Both may be
  // true when a complete tap begins and ends between adjacent tick boundaries.
  bool pressed_latched = false;
  bool released_latched = false;
};

struct SemanticActionState {
  ActionId action;
  std::int32_t value = 0;
  bool active = false;
  bool pressed = false;
  bool released = false;
};

struct DeviceTransition {
  DeviceId device = 0;
  bool connected = false;
  std::uint64_t source_sequence = 0;
};

struct DeviceState {
  DeviceId device = 0;
  bool connected = false;
  Generation connection_epoch = 0;
};

// Metadata needed to prove that a tick-indexed recording was consumed in the
// same deterministic order. Hash values are opaque identities supplied by the
// authoritative simulation/replay layers, not host pointers or timestamps.
struct ReplayMetadata {
  std::uint32_t format_version = 2;
  std::uint64_t source_sequence_begin = 0;
  std::uint64_t source_sequence_end = 0;  // exclusive
  std::uint64_t content_identity_hash = 0;
  std::uint64_t build_identity_hash = 0;
  std::uint64_t rng_state_hash = 0;
  std::uint64_t async_commit_hash = 0;
};

// The producer supplies the complete semantic level set for this tick. Omitted
// actions are inactive. Device transitions retain source order; contributors
// are canonicalized into a unique, sorted set in the published snapshot.
struct TickInput {
  Tick tick = 0;
  std::vector<ActionLevel> semantic_levels;
  std::vector<DeviceTransition> device_transitions;
  std::vector<DeviceId> contributing_devices;
  ReplayMetadata replay;
};

struct InputEpochSnapshot {
  Tick tick = 0;
  Generation input_generation = 0;
  Generation device_epoch = 0;
  std::vector<SemanticActionState> semantic_actions;
  std::vector<DeviceState> devices;
  std::vector<DeviceId> contributing_devices;
  ReplayMetadata replay;
  std::uint64_t deterministic_hash = 0;
};

using Snapshot = std::shared_ptr<const InputEpochSnapshot>;

enum class DiagnosticCode : std::uint8_t {
  None,
  WrongWriter,
  TickOutOfOrder,
  GenerationExhausted,
  InvalidActionId,
  DuplicateAction,
  InvalidDeviceId,
  InvalidDeviceTransition,
  DeviceSequenceOutOfOrder,
  DuplicateContributor,
  ContributorDisconnected,
  InvalidReplayVersion,
  InvalidReplaySequenceRange,
};

struct PublishResult {
  bool accepted = false;
  Snapshot snapshot;
  DiagnosticCode diagnostic = DiagnosticCode::None;
};

struct HistoryCursor {
  // Zero attaches at the oldest retained generation. Otherwise this is the
  // next input generation requested by the reader.
  Generation next = 0;
};

struct HistoryGap {
  Generation requested = 0;
  Generation oldest_available = 0;
  Generation next_after_resync = 0;
  Snapshot resync_snapshot;
};

struct HistoryRead {
  HistoryCursor cursor;
  std::vector<Snapshot> snapshots;
  std::optional<HistoryGap> gap;
};

// Single-writer publisher with immutable multi-reader snapshots. Publishing is
// exactly once per consecutive simulation tick; repeated title polls retain the
// same shared snapshot and therefore cannot consume an edge more than once.
class InputEpochTimeline {
 public:
  explicit InputEpochTimeline(Tick first_tick = 0,
                              std::size_t history_capacity = 1024);

  InputEpochTimeline(const InputEpochTimeline&) = delete;
  InputEpochTimeline& operator=(const InputEpochTimeline&) = delete;

  [[nodiscard]] PublishResult Publish(const TickInput& input);
  [[nodiscard]] Snapshot Current() const;
  [[nodiscard]] HistoryRead Read(HistoryCursor cursor,
                                 std::size_t max_snapshots = 256) const;
  [[nodiscard]] HistoryCursor TailCursor() const;

 private:
  [[nodiscard]] PublishResult Reject(DiagnosticCode diagnostic) const;

  const std::size_t history_capacity_;
  const std::thread::id writer_thread_;
  mutable std::mutex mutex_;
  Tick next_tick_;
  Generation next_generation_ = 1;
  Generation device_epoch_ = 0;
  std::uint64_t last_device_source_sequence_ = 0;
  std::vector<ActionLevel> previous_active_levels_;
  std::vector<DeviceState> devices_;
  Snapshot published_;
  std::deque<Snapshot> history_;
};

}  // namespace thps8::input
