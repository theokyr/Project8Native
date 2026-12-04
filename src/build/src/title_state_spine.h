#pragma once

#include "title_state_types.h"

#include <deque>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

namespace thps8::state {

// Opaque capability identifying the proven guest writer. It deliberately has
// no wire representation: consumers may only establish it from an in-process
// guest identity and compare it for equality.
class WriterToken final {
 public:
  [[nodiscard]] static constexpr WriterToken FromOpaqueIdentity(
      std::uintptr_t identity) noexcept {
    return WriterToken(identity);
  }

  [[nodiscard]] constexpr bool valid() const noexcept { return value_ != 0; }
  friend constexpr bool operator==(WriterToken, WriterToken) noexcept =
      default;

 private:
  explicit constexpr WriterToken(std::uintptr_t value) noexcept
      : value_(value) {}

  std::uintptr_t value_ = 0;
};

// Single-writer reducer with multi-reader immutable snapshots and trace reads.
// Writer authority follows a proven guest identity and is independent of the
// host std::thread which happens to execute that guest XThread.
class TitleStateSpine {
 public:
  explicit TitleStateSpine(WriterToken writer_token,
                           std::size_t event_capacity = 1024);

  TitleStateSpine(const TitleStateSpine&) = delete;
  TitleStateSpine& operator=(const TitleStateSpine&) = delete;

  [[nodiscard]] ReduceResult Reduce(const Observation& observation,
                                    WriterToken writer_token);
  struct BatchReduceResult {
    bool accepted = false;
    bool state_changed = false;
    Snapshot snapshot;
    DiagnosticCode diagnostic = DiagnosticCode::None;
    std::string detail;
    std::size_t failed_index = 0;
    std::vector<ReduceResult> reductions;
  };
  // Reduces the entire fixed observation span as one transaction. A rejected
  // writer or observation leaves snapshots, events, and every generation
  // exactly as they were before the call.
  [[nodiscard]] BatchReduceResult ReduceBatch(
      std::span<const Observation> observations, WriterToken writer_token);
  [[nodiscard]] Snapshot Current() const;
  [[nodiscard]] TraceRead Read(EventCursor cursor,
                               std::size_t max_events = 256) const;
  [[nodiscard]] ConsumerRead ReadConsumer(EventCursor cursor,
                                          std::size_t max_events = 256) const;
  [[nodiscard]] EventCursor TailCursor() const;

 private:
  [[nodiscard]] TraceRead ReadLocked(EventCursor cursor,
                                     std::size_t max_events) const;
  [[nodiscard]] ReduceResult Invalid(DiagnosticCode code, std::string detail,
                                     bool publish);
  [[nodiscard]] ReduceResult ReduceLocked(const Observation& observation);
  void AdvanceDomain(StateDomain domain);
  void ApplyHistoryReset(HistoryResetReason reason);
  void Publish(EventKind kind, std::optional<StateDomain> domain = std::nullopt,
               std::optional<HistoryResetReason> reset = std::nullopt,
               std::optional<SchedulerSuspensionReason> suspension =
                   std::nullopt,
               DiagnosticCode diagnostic = DiagnosticCode::None,
               std::string detail = {}, bool changes_snapshot = true,
               std::optional<Generation> explicit_snapshot_before =
                   std::nullopt);
  void PublishSnapshot();

  const std::size_t event_capacity_;
  const WriterToken writer_token_;
  mutable std::mutex mutex_;
  TitleStateSnapshot state_;
  Snapshot published_;
  std::deque<StateEvent> events_;
  Generation next_event_generation_ = 1;
};

}  // namespace thps8::state
