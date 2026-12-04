#include "level_launch_followup_capture.h"

#include <limits>

namespace thps8::level_launch_followup {

class CaptureAccountingScope {
public:
  explicit CaptureAccountingScope(CaptureCounters *counters) noexcept
      : counters_(counters) {
    if (counters_ == nullptr)
      return;
    counters_->entries_.fetch_add(1, std::memory_order_relaxed);
    counters_->original_calls_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_add(1, std::memory_order_relaxed);
  }
  CaptureAccountingScope(const CaptureAccountingScope &) = delete;
  CaptureAccountingScope &operator=(const CaptureAccountingScope &) = delete;
  ~CaptureAccountingScope() {
    if (counters_ == nullptr || returned_)
      return;
    counters_->faults_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
  }
  void Returned() noexcept {
    returned_ = true;
    if (counters_ == nullptr)
      return;
    counters_->returns_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
  }

private:
  CaptureCounters *counters_ = nullptr;
  bool returned_ = false;
};

namespace {

ManagerClass ClassifyManager(std::uint32_t manager) noexcept {
  if (manager == 0)
    return ManagerClass::Null;
  if ((manager & 3u) != 0)
    return ManagerClass::Misaligned;
  if (manager > std::numeric_limits<std::uint32_t>::max() - 0x9Cu) {
    return ManagerClass::AddressOverflow;
  }
  return ManagerClass::Usable;
}

bool ReadWord(const CaptureOps &ops, std::uint32_t address,
              std::uint32_t &value) noexcept {
  if (ops.read == nullptr)
    return false;
  std::uint8_t bytes[4]{};
  try {
    if (!ops.read(ops.read_context, address, bytes, sizeof(bytes)))
      return false;
  } catch (...) {
    if (ops.counters != nullptr)
      ops.counters->RecordDiagnosticReadFault();
    return false;
  }
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}

bool ReadByte(const CaptureOps &ops, std::uint32_t address,
              std::uint8_t &value) noexcept {
  if (ops.read == nullptr)
    return false;
  try {
    return ops.read(ops.read_context, address, &value, sizeof(value));
  } catch (...) {
    if (ops.counters != nullptr)
      ops.counters->RecordDiagnosticReadFault();
    return false;
  }
}

struct Pass {
  bool manager_valid = false;
  bool request_valid = false;
  bool stored_valid = false;
  bool flag_valid = false;
  std::uint32_t manager = 0;
  std::uint32_t request = 0;
  std::uint32_t stored = 0;
  std::uint8_t flag = 0;
  ManagerClass manager_class = ManagerClass::Null;
};

Pass ReadPass(const CaptureOps &ops) noexcept {
  Pass pass;
  pass.manager_valid = ReadWord(ops, kManagerGlobalAddress, pass.manager);
  if (!pass.manager_valid)
    return pass;
  pass.manager_class = ClassifyManager(pass.manager);
  if (pass.manager_class != ManagerClass::Usable)
    return pass;
  pass.request_valid = ReadWord(ops, pass.manager + 0x98u, pass.request);
  pass.stored_valid = ReadWord(ops, pass.manager + 0x9Cu, pass.stored);
  pass.flag_valid = ReadByte(ops, pass.manager + 0x3Du, pass.flag);
  return pass;
}

ReadState State(bool first_valid, bool second_valid, bool equal) noexcept {
  if (!first_valid || !second_valid)
    return ReadState::Unavailable;
  return equal ? ReadState::Stable : ReadState::Torn;
}

struct SnapshotRead {
  Snapshot snapshot{};
  std::uint32_t manager = 0;
  bool manager_stable = false;
};

SnapshotRead ReadSnapshot(const CaptureOps &ops) noexcept {
  const auto first = ReadPass(ops);
  const auto second = ReadPass(ops);
  SnapshotRead read;
  auto &result = read.snapshot;
  result.manager_global_state = State(first.manager_valid, second.manager_valid,
                                      first.manager == second.manager);
  if (result.manager_global_state == ReadState::Stable) {
    result.manager_class = first.manager_class;
  }
  result.request_token_state = State(first.request_valid, second.request_valid,
                                     first.request == second.request);
  result.stored_request_state = State(first.stored_valid, second.stored_valid,
                                      first.stored == second.stored);
  result.launch_flag_state =
      State(first.flag_valid, second.flag_valid, first.flag == second.flag);
  if (result.request_token_state == ReadState::Stable) {
    result.request_token = first.request;
  }
  if (result.stored_request_state == ReadState::Stable) {
    result.stored_request = first.stored;
  }
  if (result.launch_flag_state == ReadState::Stable) {
    result.launch_flag_byte = first.flag;
  }
  const bool unavailable =
      result.manager_global_state == ReadState::Unavailable ||
      result.request_token_state == ReadState::Unavailable ||
      result.stored_request_state == ReadState::Unavailable ||
      result.launch_flag_state == ReadState::Unavailable;
  const bool torn = result.manager_global_state == ReadState::Torn ||
                    result.request_token_state == ReadState::Torn ||
                    result.stored_request_state == ReadState::Torn ||
                    result.launch_flag_state == ReadState::Torn;
  result.coherent_state = unavailable
                              ? ReadState::Unavailable
                              : (torn ? ReadState::Torn : ReadState::Stable);
  read.manager_stable = result.manager_global_state == ReadState::Stable;
  if (read.manager_stable) read.manager = first.manager;
  return read;
}

} // namespace

void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, BoundaryOwnerToken producer) {
  CaptureAccountingScope accounting(ops.counters);
  Observation observation;
  SnapshotRead pre;
  if (ops.observe != nullptr) {
    pre = ReadSnapshot(ops);
    observation.pre = pre.snapshot;
  }

  ops.original(ops.original_context, guest_context, base);
  accounting.Returned();
  if (ops.observe == nullptr)
    return;

  const auto post = ReadSnapshot(ops);
  observation.post = post.snapshot;
  if (pre.manager_stable && post.manager_stable) {
    observation.manager_relation = pre.manager == post.manager
                                       ? ManagerRelation::Same
                                       : ManagerRelation::Changed;
  }
  try {
    ops.observe(ops.observation_context, observation, producer);
  } catch (...) {
    if (ops.counters != nullptr)
      ops.counters->RecordSinkFault();
  }
}

CaptureCounterSnapshot CaptureCounters::SnapshotCounters() const noexcept {
  return {.entries = entries_.load(std::memory_order_relaxed),
          .original_calls = original_calls_.load(std::memory_order_relaxed),
          .returns = returns_.load(std::memory_order_relaxed),
          .faults = faults_.load(std::memory_order_relaxed),
          .inflight = inflight_.load(std::memory_order_relaxed),
          .diagnostic_read_faults =
              diagnostic_read_faults_.load(std::memory_order_relaxed),
          .sink_faults = sink_faults_.load(std::memory_order_relaxed)};
}

void CaptureCounters::RecordDiagnosticReadFault() noexcept {
  diagnostic_read_faults_.fetch_add(1, std::memory_order_relaxed);
}

void CaptureCounters::RecordSinkFault() noexcept {
  sink_faults_.fetch_add(1, std::memory_order_relaxed);
}

} // namespace thps8::level_launch_followup
