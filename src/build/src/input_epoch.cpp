#include "input_epoch.h"

#include <algorithm>
#include <limits>
#include <type_traits>

namespace thps8::input {
namespace {

constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

class StableHash {
 public:
  template <typename T>
  void AddUnsigned(T value) {
    static_assert(std::is_unsigned_v<T>);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
      AddByte(static_cast<std::uint8_t>(value & 0xffu));
      value >>= 8u;
    }
  }

  void AddSigned(std::int32_t value) {
    AddUnsigned(static_cast<std::uint32_t>(value));
  }

  void AddBool(bool value) { AddByte(value ? 1u : 0u); }
  [[nodiscard]] std::uint64_t Finish() const { return value_; }

 private:
  void AddByte(std::uint8_t value) {
    value_ ^= value;
    value_ *= kFnvPrime;
  }

  std::uint64_t value_ = kFnvOffset;
};

bool ActionLess(const ActionLevel& left, const ActionLevel& right) {
  return left.action.value < right.action.value;
}

bool ActionStateLess(const SemanticActionState& left,
                     const SemanticActionState& right) {
  return left.action.value < right.action.value;
}

bool DeviceLess(const DeviceState& left, const DeviceState& right) {
  return left.device < right.device;
}

std::uint64_t HashSnapshot(const InputEpochSnapshot& snapshot) {
  StableHash hash;
  hash.AddUnsigned(snapshot.tick);
  hash.AddUnsigned(snapshot.input_generation);
  hash.AddUnsigned(snapshot.device_epoch);
  hash.AddUnsigned(static_cast<std::uint64_t>(snapshot.semantic_actions.size()));
  for (const auto& action : snapshot.semantic_actions) {
    hash.AddUnsigned(action.action.value);
    hash.AddSigned(action.value);
    hash.AddBool(action.active);
    hash.AddBool(action.pressed);
    hash.AddBool(action.released);
  }
  hash.AddUnsigned(static_cast<std::uint64_t>(snapshot.devices.size()));
  for (const auto& device : snapshot.devices) {
    hash.AddUnsigned(device.device);
    hash.AddBool(device.connected);
    hash.AddUnsigned(device.connection_epoch);
  }
  hash.AddUnsigned(
      static_cast<std::uint64_t>(snapshot.contributing_devices.size()));
  for (DeviceId device : snapshot.contributing_devices) {
    hash.AddUnsigned(device);
  }
  hash.AddUnsigned(snapshot.replay.format_version);
  hash.AddUnsigned(snapshot.replay.source_sequence_begin);
  hash.AddUnsigned(snapshot.replay.source_sequence_end);
  hash.AddUnsigned(snapshot.replay.content_identity_hash);
  hash.AddUnsigned(snapshot.replay.build_identity_hash);
  hash.AddUnsigned(snapshot.replay.rng_state_hash);
  hash.AddUnsigned(snapshot.replay.async_commit_hash);
  return hash.Finish();
}

}  // namespace

InputEpochTimeline::InputEpochTimeline(Tick first_tick,
                                       std::size_t history_capacity)
    : history_capacity_(std::max<std::size_t>(1, history_capacity)),
      writer_thread_(std::this_thread::get_id()),
      next_tick_(first_tick) {}

PublishResult InputEpochTimeline::Reject(DiagnosticCode diagnostic) const {
  return {.accepted = false,
          .snapshot = published_,
          .diagnostic = diagnostic};
}

PublishResult InputEpochTimeline::Publish(const TickInput& input) {
  if (std::this_thread::get_id() != writer_thread_) {
    std::lock_guard lock(mutex_);
    return Reject(DiagnosticCode::WrongWriter);
  }

  std::lock_guard lock(mutex_);
  if (input.tick != next_tick_) {
    return Reject(DiagnosticCode::TickOutOfOrder);
  }
  if (input.tick == std::numeric_limits<Tick>::max() ||
      next_generation_ == 0 ||
      next_generation_ == std::numeric_limits<Generation>::max()) {
    return Reject(DiagnosticCode::GenerationExhausted);
  }
  if (input.replay.format_version != 2) {
    return Reject(DiagnosticCode::InvalidReplayVersion);
  }
  const bool empty_sequence = input.replay.source_sequence_begin == 0 &&
                              input.replay.source_sequence_end == 0;
  const bool valid_sequence = input.replay.source_sequence_begin != 0 &&
                              input.replay.source_sequence_end >
                                  input.replay.source_sequence_begin;
  if (!empty_sequence && !valid_sequence) {
    return Reject(DiagnosticCode::InvalidReplaySequenceRange);
  }

  auto levels = input.semantic_levels;
  std::sort(levels.begin(), levels.end(), ActionLess);
  for (std::size_t i = 0; i < levels.size(); ++i) {
    if (levels[i].action.value == 0) {
      return Reject(DiagnosticCode::InvalidActionId);
    }
    if (i != 0 && levels[i - 1].action == levels[i].action) {
      return Reject(DiagnosticCode::DuplicateAction);
    }
  }

  auto devices = devices_;
  Generation device_epoch = device_epoch_;
  std::uint64_t previous_sequence = last_device_source_sequence_;
  for (const auto& transition : input.device_transitions) {
    if (transition.device == 0) {
      return Reject(DiagnosticCode::InvalidDeviceId);
    }
    if (transition.source_sequence == 0 ||
        transition.source_sequence <= previous_sequence) {
      return Reject(DiagnosticCode::DeviceSequenceOutOfOrder);
    }
    if (empty_sequence ||
        transition.source_sequence < input.replay.source_sequence_begin ||
        transition.source_sequence >= input.replay.source_sequence_end) {
      return Reject(DiagnosticCode::InvalidReplaySequenceRange);
    }
    previous_sequence = transition.source_sequence;
    auto it = std::lower_bound(devices.begin(), devices.end(),
                               DeviceState{.device = transition.device},
                               DeviceLess);
    const bool exists = it != devices.end() && it->device == transition.device;
    const bool currently_connected = exists && it->connected;
    if (currently_connected == transition.connected) {
      return Reject(DiagnosticCode::InvalidDeviceTransition);
    }
    if (device_epoch == std::numeric_limits<Generation>::max()) {
      return Reject(DiagnosticCode::GenerationExhausted);
    }
    ++device_epoch;
    if (exists) {
      it->connected = transition.connected;
      it->connection_epoch = device_epoch;
    } else {
      devices.insert(it, DeviceState{.device = transition.device,
                                     .connected = true,
                                     .connection_epoch = device_epoch});
    }
  }

  auto contributors = input.contributing_devices;
  std::sort(contributors.begin(), contributors.end());
  for (std::size_t i = 0; i < contributors.size(); ++i) {
    if (contributors[i] == 0) {
      return Reject(DiagnosticCode::InvalidDeviceId);
    }
    if (i != 0 && contributors[i - 1] == contributors[i]) {
      return Reject(DiagnosticCode::DuplicateContributor);
    }
    const auto device = std::lower_bound(
        devices.begin(), devices.end(), DeviceState{.device = contributors[i]},
        DeviceLess);
    if (device == devices.end() || device->device != contributors[i] ||
        !device->connected) {
      return Reject(DiagnosticCode::ContributorDisconnected);
    }
  }

  std::vector<SemanticActionState> actions;
  actions.reserve(levels.size() + previous_active_levels_.size());
  std::size_t current_index = 0;
  std::size_t previous_index = 0;
  while (current_index < levels.size() ||
         previous_index < previous_active_levels_.size()) {
    const bool have_current = current_index < levels.size();
    const bool have_previous = previous_index < previous_active_levels_.size();
    const bool take_current =
        have_current &&
        (!have_previous || levels[current_index].action.value <
                               previous_active_levels_[previous_index]
                                   .action.value);
    const bool take_previous =
        have_previous &&
        (!have_current || previous_active_levels_[previous_index].action.value <
                              levels[current_index].action.value);

    if (take_current) {
      const auto& current = levels[current_index++];
      actions.push_back({.action = current.action,
                         .value = current.value,
                         .active = current.active,
                         .pressed = current.active || current.pressed_latched,
                         .released = current.released_latched});
    } else if (take_previous) {
      const auto& previous = previous_active_levels_[previous_index++];
      actions.push_back({.action = previous.action,
                         .value = 0,
                         .active = false,
                         .pressed = false,
                         .released = previous.active});
    } else {
      const auto& current = levels[current_index++];
      const auto& previous = previous_active_levels_[previous_index++];
      actions.push_back({.action = current.action,
                         .value = current.value,
                         .active = current.active,
                         .pressed = (current.active && !previous.active) ||
                                    current.pressed_latched,
                         .released = (!current.active && previous.active) ||
                                     current.released_latched});
    }
  }
  std::sort(actions.begin(), actions.end(), ActionStateLess);

  InputEpochSnapshot snapshot{.tick = input.tick,
                              .input_generation = next_generation_,
                              .device_epoch = device_epoch,
                              .semantic_actions = std::move(actions),
                              .devices = std::move(devices),
                              .contributing_devices = std::move(contributors),
                              .replay = input.replay};
  snapshot.deterministic_hash = HashSnapshot(snapshot);
  auto immutable = std::make_shared<const InputEpochSnapshot>(std::move(snapshot));

  previous_active_levels_.clear();
  for (const auto& level : levels) {
    if (level.active) {
      previous_active_levels_.push_back(level);
    }
  }
  devices_ = immutable->devices;
  device_epoch_ = device_epoch;
  if (!input.device_transitions.empty()) {
    last_device_source_sequence_ = previous_sequence;
  }
  published_ = immutable;
  if (history_.size() == history_capacity_) {
    history_.pop_front();
  }
  history_.push_back(immutable);
  ++next_tick_;
  ++next_generation_;

  return {.accepted = true,
          .snapshot = std::move(immutable),
          .diagnostic = DiagnosticCode::None};
}

Snapshot InputEpochTimeline::Current() const {
  std::lock_guard lock(mutex_);
  return published_;
}

HistoryRead InputEpochTimeline::Read(HistoryCursor cursor,
                                     std::size_t max_snapshots) const {
  std::lock_guard lock(mutex_);
  HistoryRead result;
  if (history_.empty() || max_snapshots == 0) {
    result.cursor.next = cursor.next == 0 ? next_generation_ : cursor.next;
    return result;
  }

  const Generation oldest = history_.front()->input_generation;
  const Generation requested = cursor.next == 0 ? oldest : cursor.next;
  if (requested < oldest) {
    result.gap = HistoryGap{.requested = requested,
                            .oldest_available = oldest,
                            .next_after_resync = next_generation_,
                            .resync_snapshot = published_};
    result.cursor.next = next_generation_;
    return result;
  }

  for (const auto& snapshot : history_) {
    if (snapshot->input_generation < requested) {
      continue;
    }
    if (result.snapshots.size() == max_snapshots) {
      break;
    }
    result.snapshots.push_back(snapshot);
  }
  result.cursor.next = result.snapshots.empty()
                           ? std::max(requested, next_generation_)
                           : result.snapshots.back()->input_generation + 1;
  return result;
}

HistoryCursor InputEpochTimeline::TailCursor() const {
  std::lock_guard lock(mutex_);
  return {.next = next_generation_};
}

}  // namespace thps8::input
