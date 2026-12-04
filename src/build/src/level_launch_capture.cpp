#include "level_launch_capture.h"

#include <limits>

namespace thps8::level_launch {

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
    if (counters_ == nullptr)
      return;
    if (original_called_ && !returned_) {
      counters_->faults_.fetch_add(1, std::memory_order_relaxed);
      counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
    }
  }
  void BeforeOriginal() noexcept { original_called_ = true; }
  void Returned() noexcept {
    returned_ = true;
    if (counters_ != nullptr) {
      counters_->returns_.fetch_add(1, std::memory_order_relaxed);
      counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
    }
  }

private:
  CaptureCounters *counters_ = nullptr;
  bool original_called_ = false;
  bool returned_ = false;
};

namespace {

bool AddOffset(std::uint32_t address, std::uint32_t offset,
               std::uint32_t &result) noexcept {
  if (address > std::numeric_limits<std::uint32_t>::max() - offset) {
    return false;
  }
  result = address + offset;
  return true;
}

bool ReadWordOnce(const CaptureOps &ops, std::uint32_t address,
                  std::uint32_t &value) noexcept {
  if (ops.read == nullptr)
    return false;
  std::uint8_t bytes[4]{};
  try {
    if (!ops.read(ops.read_context, address, bytes, sizeof(bytes)))
      return false;
  } catch (...) {
    if (ops.counters != nullptr) {
      ops.counters->RecordDiagnosticReadFault();
    }
    return false;
  }
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}

bool ReadByteOnce(const CaptureOps &ops, std::uint32_t address,
                  std::uint8_t &value) noexcept {
  if (ops.read == nullptr)
    return false;
  try {
    return ops.read(ops.read_context, address, &value, sizeof(value));
  } catch (...) {
    if (ops.counters != nullptr) {
      ops.counters->RecordDiagnosticReadFault();
    }
    return false;
  }
}

void ReadStableEntryPair(const CaptureOps &ops, std::uint32_t pre_address,
                         std::uint32_t &global_manager,
                         std::uint32_t &pre_level_id, ReadState &global_state,
                         ReadState &pre_state) noexcept {
  std::uint32_t global_first = 0;
  std::uint32_t pre_first = 0;
  std::uint32_t global_second = 0;
  std::uint32_t pre_second = 0;
  const bool global_first_valid =
      ReadWordOnce(ops, kManagerGlobalAddress, global_first);
  const bool pre_first_valid = ReadWordOnce(ops, pre_address, pre_first);
  const bool global_second_valid =
      ReadWordOnce(ops, kManagerGlobalAddress, global_second);
  const bool pre_second_valid = ReadWordOnce(ops, pre_address, pre_second);
  if (!global_first_valid || !pre_first_valid || !global_second_valid ||
      !pre_second_valid) {
    global_state = ReadState::Unavailable;
    pre_state = ReadState::Unavailable;
    return;
  }
  if (global_first != global_second || pre_first != pre_second) {
    global_state = ReadState::Torn;
    pre_state = ReadState::Torn;
    return;
  }
  global_manager = global_first;
  pre_level_id = pre_first;
  global_state = ReadState::Stable;
  pre_state = ReadState::Stable;
}

void ReadStablePostPair(const CaptureOps &ops, std::uint32_t id_address,
                        std::uint32_t flag_address,
                        std::uint32_t &post_level_id,
                        std::uint8_t &post_launch_flag, ReadState &id_state,
                        ReadState &flag_state) noexcept {
  std::uint32_t id_first = 0;
  std::uint8_t flag_first = 0;
  std::uint32_t id_second = 0;
  std::uint8_t flag_second = 0;
  const bool id_first_valid = ReadWordOnce(ops, id_address, id_first);
  const bool flag_first_valid = ReadByteOnce(ops, flag_address, flag_first);
  const bool id_second_valid = ReadWordOnce(ops, id_address, id_second);
  const bool flag_second_valid = ReadByteOnce(ops, flag_address, flag_second);
  if (!id_first_valid || !flag_first_valid || !id_second_valid ||
      !flag_second_valid) {
    id_state = ReadState::Unavailable;
    flag_state = ReadState::Unavailable;
    return;
  }
  if (id_first != id_second || flag_first != flag_second) {
    id_state = ReadState::Torn;
    flag_state = ReadState::Torn;
    return;
  }
  post_level_id = id_first;
  post_launch_flag = flag_first;
  id_state = ReadState::Stable;
  flag_state = ReadState::Stable;
}

} // namespace

void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t manager,
                           std::uint32_t requested_level_id, CallerClass caller,
                           BoundaryOwnerToken producer) {
  CaptureAccountingScope accounting(ops.counters);
  Observation observation{.caller = caller, .level_id = requested_level_id};
  if (manager == 0) {
    observation.manager_class = ManagerClass::Null;
  } else if ((manager & 3u) != 0) {
    observation.manager_class = ManagerClass::Misaligned;
  } else if (manager > std::numeric_limits<std::uint32_t>::max() - 0x9Cu) {
    observation.manager_class = ManagerClass::AddressOverflow;
  } else {
    observation.manager_class = ManagerClass::Usable;
  }

  if (ops.observe != nullptr) {
    std::uint32_t global_manager = 0;
    std::uint32_t address = 0;
    std::uint32_t pre_level_id = 0;
    if (observation.manager_class == ManagerClass::Usable &&
        AddOffset(manager, 0x98u, address)) {
      ReadStableEntryPair(ops, address, global_manager, pre_level_id,
                          observation.manager_global_state,
                          observation.pre_level_id_state);
    }
    observation.manager_matches_global =
        observation.manager_global_state == ReadState::Stable &&
        global_manager == manager;
    observation.pre_level_id_matches =
        observation.pre_level_id_state == ReadState::Stable &&
        pre_level_id == requested_level_id;
  }

  accounting.BeforeOriginal();
  ops.original(ops.original_context, guest_context, base, manager,
               requested_level_id);
  accounting.Returned();
  if (ops.observe == nullptr)
    return;

  std::uint32_t address = 0;
  std::uint32_t flag_address = 0;
  std::uint32_t post_level_id = 0;
  std::uint8_t post_launch_flag = 0;
  if (observation.manager_class == ManagerClass::Usable &&
      AddOffset(manager, 0x9Cu, address) &&
      AddOffset(manager, 0x3Du, flag_address)) {
    ReadStablePostPair(ops, address, flag_address, post_level_id,
                       post_launch_flag, observation.post_level_id_state,
                       observation.post_launch_flag_state);
  }
  observation.post_level_id_matches =
      observation.post_level_id_state == ReadState::Stable &&
      post_level_id == requested_level_id;

  observation.post_launch_flag_matches =
      observation.post_launch_flag_state == ReadState::Stable &&
      post_launch_flag == 1;

  try {
    ops.observe(ops.observation_context, observation, producer);
  } catch (...) {
    if (ops.counters != nullptr) {
      ops.counters->RecordSinkFault();
    }
  }
}

CaptureCounterSnapshot CaptureCounters::Snapshot() const noexcept {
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

} // namespace thps8::level_launch
