#pragma once

// Value-only, externally serialized observation of existing retail transfers.
// Numeric guest addresses are copied identifiers, never dereferenceable leases.
// No scheduling, GPU completion, render-safe permission or guest execution.
#include <array>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace thps8::render_handoff {
constexpr std::uint32_t kAllocatorCount = 6, kMaxSlots = 16;
// Roughly two minutes of 60 Hz transfers including twelve arena observations
// per iteration fits without changing fixed storage or sampling ledger events.
constexpr std::uint64_t kMaxEvents = 262144;
constexpr auto kSerialLimit = std::numeric_limits<std::uint64_t>::max()-1;
struct MainOrigin {
  std::uint64_t thread = 0, iteration = 0, ticket = 0;
  std::uint32_t main = 0;
  bool operator==(const MainOrigin&) const = default;
};
struct WorkerOrigin {
  std::uint64_t thread = 0, invocation = 0;
  std::uint32_t caller = 0;
  bool operator==(const WorkerOrigin&) const = default;
};
struct Lease {
  std::uint32_t allocator = 0, slot = 0, slot_count = 0;
  std::uint64_t binding = 0, generation = 0;
  bool known = false;
  bool operator==(const Lease&) const = default;
};
using LeaseSet = std::array<Lease, kAllocatorCount>;
enum class Transfer : std::uint8_t { None, Snapshot, Adoption, ListPublish, Take };
struct Token {
  std::uint64_t serial = 0, generation = 0;
  Transfer kind = Transfer::None;
  explicit operator bool() const noexcept { return serial != 0; }
  bool operator==(const Token&) const = default;
};
struct Generation {
  Token token{};
  MainOrigin origin{};
  std::uint64_t source_generation = 0;
  std::uint32_t head = 0;
  LeaseSet leases{};
  bool valid = false, leases_current = false;
  bool operator==(const Generation&) const = default;
};
struct Allocator {
  std::uint32_t address = 0, slot_count = 0, current_slot = 0;
  std::uint64_t binding = 0;
  std::array<std::uint64_t, kMaxSlots> generations{};
  bool bound = false;
};
struct Consumer {
  std::uint64_t serial = 0;
  WorkerOrigin worker{};
  std::uint32_t head = 0;
  std::uint64_t snapshot_adoption = 0, snapshot_publication = 0;
  std::uint64_t list_adoption = 0, list_publication = 0;
  MainOrigin snapshot_origin{}, list_origin{};
  LeaseSet leases{};
  // Model observations at the ORIGINAL held slots, not the allocator's
  // currently selected slots. Unknown rows retain raw identifiers; only known
  // bits grant observation credit. Epoch zero is a valid observed value.
  LeaseSet held_entry{}, held_finish{};
  std::uint32_t held_entry_observed_mask = 0, held_finish_observed_mask = 0;
  std::uint32_t held_entry_fresh_mask = 0, held_finish_fresh_mask = 0;
  std::uint32_t held_entry_valid_mask = 0, held_finish_valid_mask = 0;
  std::uint32_t held_binding_changed_mask = 0, held_generation_changed_mask = 0;
  bool entry_invalidated = false, entry_leases_unchanged = false, finish_leases_unchanged = false;
  bool snapshot_known = false, list_known = false, head_matches = false;
  bool origins_equal = false, leases_known = false, leases_unchanged = false;
  bool snapshot_unchanged = false, list_unchanged = false;
  bool normal_return = false, invalidated = false;
  bool operator==(const Consumer&) const = default;
};
struct Counters {
  std::uint64_t events = 0, started = 0, committed = 0, aborted = 0;
  std::uint64_t snapshot_publications = 0, snapshot_adoptions = 0;
  std::uint64_t list_publications = 0, list_adoptions = 0;
  std::uint64_t superseded_snapshots = 0, superseded_lists = 0;
  std::uint64_t duplicate_adoptions = 0, discards = 0;
  std::uint64_t consumer_entries = 0, consumer_returns = 0, consumer_invalid = 0;
  std::uint64_t allocator_reuses = 0, allocator_invalidations = 0;
  std::uint64_t unknown = 0, capacity_loss = 0;
};
struct CensusSnapshot {
  Counters counters{};
  Generation staging{}, active_snapshot{}, pending_list{}, active_list{};
  std::array<Allocator, kAllocatorCount> allocators{};
  bool pending_ready = false, poisoned = false, consumer_active = false;
};
struct Limits {
  std::uint64_t events = kMaxEvents;
  // Smaller limits permit bounded wrap-path tests; production uses the default.
  std::uint64_t generations = kSerialLimit;
};
inline bool Serial(std::uint64_t value) noexcept { return value && value <= kSerialLimit; }
inline bool Range(std::uint32_t address, std::uint32_t size, std::uint32_t alignment) noexcept {
  return size && alignment && address && address % alignment == 0 && address <= UINT32_MAX-(size-1);
}
inline bool Valid(MainOrigin value) noexcept {
  return Serial(value.thread) && Serial(value.iteration) && Serial(value.ticket) &&
         Range(value.main, 128, 4);
}
inline bool Valid(WorkerOrigin value) noexcept {
  return Serial(value.thread) && Serial(value.invocation);
}

class Census {
 public:
  explicit Census(Limits limits = {}) noexcept : limits_(limits) {
    if (!limits.events || limits.events > kMaxEvents || !limits.generations ||
        limits.generations > kSerialLimit) Poison();
  }
  CensusSnapshot Snapshot() const noexcept { return state_; }
  void Poison() noexcept {
    state_.poisoned = true;
    state_.staging.valid = state_.active_snapshot.valid = false;
    state_.pending_list.valid = state_.active_list.valid = false;
    state_.pending_ready = false;
    snapshot_pending_ = adoption_pending_ = list_pending_ = take_pending_ = {};
    consumer_invalidated_ = true;
  }
  // Missing/unknown transfer inputs retire only the affected association.
  // They are not permission to keep using the old generation.
  void InvalidateSnapshot() noexcept { state_.staging.valid = false; state_.pending_ready = false; snapshot_pending_ = {}; }
  void InvalidateActiveSnapshot() noexcept { state_.active_snapshot.valid = false; adoption_pending_ = {}; }
  void InvalidateLists() noexcept { state_.pending_list.valid = state_.active_list.valid = false; list_pending_ = take_pending_ = {}; consumer_invalidated_ = true; }

  Token SnapshotBegin(MainOrigin origin) noexcept {
    const bool busy = bool(snapshot_pending_);
    const bool superseded = state_.pending_ready && state_.staging.valid;
    InvalidateSnapshot();
    if (!Step()) return {};
    if (busy) { ++state_.counters.unknown; return {}; }
    if (!Main(origin)) return {};
    auto token = Mint(Transfer::Snapshot, snapshot_generation_);
    if (!token) return {};
    if (superseded) ++state_.counters.superseded_snapshots;
    state_.staging = {token, origin}; snapshot_pending_ = token;
    return token;
  }
  bool SnapshotCommit(Token token) noexcept {
    if (!Commit(token, snapshot_pending_, Transfer::Snapshot)) { InvalidateSnapshot(); return false; }
    state_.staging.valid = true; state_.pending_ready = true;
    ++state_.counters.snapshot_publications;
    return true;
  }
  void SnapshotAbort(Token token) noexcept {
    if (!Abort(token, Transfer::Snapshot)) return;
    if (state_.staging.token == token) InvalidateSnapshot();
    if (state_.active_snapshot.source_generation == token.generation) InvalidateActiveSnapshot();
    if (state_.consumer_active && consumer_.snapshot_publication == token.generation) consumer_invalidated_ = true;
  }
  Token AdoptionBegin(WorkerOrigin worker) noexcept {
    const bool busy = bool(adoption_pending_);
    const auto source = state_.staging;
    const bool duplicate = source.valid && !state_.pending_ready;
    InvalidateActiveSnapshot();
    if (!Step()) return {};
    if (busy) { ++state_.counters.unknown; return {}; }
    if (!Worker(worker, 0, worker.caller == 0x8234E038 || worker.caller == 0x8234E17C)) return {};
    auto token = Mint(Transfer::Adoption, adoption_generation_);
    if (!token) return {};
    state_.active_snapshot = source; state_.active_snapshot.token = token;
    state_.active_snapshot.source_generation = source.token.generation;
    state_.active_snapshot.valid = false;
    adoption_source_ = source.token; adoption_source_known_ = source.valid;
    adoption_duplicate_ = duplicate; adoption_pending_ = token;
    return token;
  }
  bool AdoptionCommit(Token token) noexcept {
    if (!Commit(token, adoption_pending_, Transfer::Adoption)) { InvalidateActiveSnapshot(); return false; }
    state_.active_snapshot.valid = adoption_source_known_ && state_.staging.valid &&
                                  state_.staging.token == adoption_source_;
    state_.pending_ready = false;  // Staging remains historical and may be recopied.
    if (adoption_duplicate_) ++state_.counters.duplicate_adoptions;
    ++state_.counters.snapshot_adoptions;
    if (!state_.active_snapshot.valid) ++state_.counters.unknown;
    return true;
  }
  void AdoptionAbort(Token token) noexcept {
    if (!Abort(token, Transfer::Adoption)) return;
    if (state_.active_snapshot.token == token) InvalidateActiveSnapshot();
    if (state_.consumer_active && consumer_.snapshot_adoption == token.generation) consumer_invalidated_ = true;
  }
  Token ListPublishBegin(MainOrigin origin, std::uint32_t head, LeaseSet leases) noexcept {
    const bool busy = bool(list_pending_);
    const bool superseded = state_.pending_list.valid && state_.pending_list.head;
    state_.pending_list.valid = false; list_pending_ = {};
    if (!Step()) return {};
    if (busy) { ++state_.counters.unknown; return {}; }
    if (!Main(origin) || (head && !Range(head, 4, 4))) return {};
    auto token = Mint(Transfer::ListPublish, list_generation_);
    if (!token) return {};
    if (superseded) ++state_.counters.superseded_lists;
    state_.pending_list = {token, origin, 0, head, leases, false};
    const auto current = CaptureLeases();
    // Preparation describes the selected slots at capture, not merely retained
    // old-slot epochs. Any intervening slot selection loses that association.
    state_.pending_list.leases_current = leases == current && LeasesUnchanged(leases, current);
    list_pending_ = token;
    return token;
  }
  bool ListPublishCommit(Token token) noexcept {
    if (!Commit(token, list_pending_, Transfer::ListPublish)) { state_.pending_list.valid = false; list_pending_ = {}; return false; }
    const auto current = CaptureLeases();
    state_.pending_list.leases_current = state_.pending_list.leases_current &&
        state_.pending_list.leases == current && LeasesUnchanged(state_.pending_list.leases, current);
    state_.pending_list.valid = true; ++state_.counters.list_publications;
    return true;
  }
  void ListPublishAbort(Token token) noexcept {
    if (!Abort(token, Transfer::ListPublish)) return;
    if (state_.pending_list.token == token) { state_.pending_list.valid = false; list_pending_ = {}; }
    if (state_.active_list.source_generation == token.generation) { state_.active_list.valid = false; take_pending_ = {}; }
    if (state_.consumer_active && consumer_.list_publication == token.generation) consumer_invalidated_ = true;
  }
  Token TakeBegin(WorkerOrigin worker, std::uint32_t head) noexcept {
    const bool busy = bool(take_pending_);
    const auto source = state_.pending_list;
    state_.active_list.valid = false; take_pending_ = {};
    if (!Step()) return {};
    if (busy) { ++state_.counters.unknown; return {}; }
    if (!Worker(worker, 1, worker.caller == 0x8234E150) || (head && !Range(head, 4, 4))) return {};
    auto token = Mint(Transfer::Take, take_generation_);
    if (!token) return {};
    state_.active_list = source; state_.active_list.token = token;
    state_.active_list.source_generation = source.token.generation;
    state_.active_list.head = head; state_.active_list.valid = false;
    take_source_ = source.token; take_source_known_ = source.valid && source.head == head;
    take_pending_ = token;
    return token;
  }
  bool TakeCommit(Token token) noexcept {
    if (!Commit(token, take_pending_, Transfer::Take)) { state_.active_list.valid = false; take_pending_ = {}; return false; }
    state_.active_list.valid = take_source_known_ && state_.pending_list.valid &&
                              state_.pending_list.token == take_source_;
    state_.pending_list.valid = false;
    ++state_.counters.list_adoptions;
    if (!state_.active_list.valid) ++state_.counters.unknown;
    return true;
  }
  void TakeAbort(Token token) noexcept {
    if (!Abort(token, Transfer::Take)) return;
    if (state_.active_list.token == token) { state_.active_list.valid = false; take_pending_ = {}; }
    if (state_.consumer_active && consumer_.list_adoption == token.generation) consumer_invalidated_ = true;
  }
  bool Discard(WorkerOrigin worker) noexcept {
    InvalidateLists();
    if (!Step() || !Worker(worker, 2, worker.caller == 0x8234E44C)) return false;
    ++state_.counters.discards; return true;
  }

  bool ObserveAllocator(std::uint32_t index, std::uint32_t address,
                        std::uint32_t count, std::uint32_t slot) noexcept {
    if (!Step()) return false;
    if (index >= kAllocatorCount) { ++state_.counters.unknown; return false; }
    auto &a = state_.allocators[index];
    if (!Range(address, 360, 4) || !count || count > kMaxSlots || slot >= count) {
      a.bound = false; ++state_.counters.unknown; return false;
    }
    for (unsigned other = 0; other < kAllocatorCount; ++other) {
      if (other != index && state_.allocators[other].bound && state_.allocators[other].address == address) {
        state_.allocators[other].bound = a.bound = false;
        ++state_.counters.unknown; return false;
      }
    }
    if (a.bound && a.address == address && a.slot_count == count && a.current_slot == slot) return true;
    // A new checked capture may bind a changed/recreated arena. Incarnation is
    // always new, even same address; old leases cannot regain equality.
    if (!Next(binding_serial_)) return false;
    if (a.bound) ++state_.counters.allocator_invalidations;
    a = {}; a.address = address; a.slot_count = count; a.current_slot = slot;
    a.binding = binding_serial_; a.bound = true;
    return true;
  }
  void InvalidateAllocator(std::uint32_t address) noexcept {
    if (!Step()) return;
    for (auto &a : state_.allocators) {
      if (a.address == address && address) {
        a.bound = false; ++state_.counters.allocator_invalidations;
      }
    }
  }
  bool ReuseAllocator(std::uint32_t address, std::uint32_t count,
                      std::uint32_t new_slot) noexcept {
    if (!Step()) return false;
    Allocator *found = nullptr;
    for (auto &a : state_.allocators) if (a.bound && a.address == address) {
      if (found) { found->bound = a.bound = false; ++state_.counters.unknown; return false; }
      found = &a;
    }
    if (!found || count != found->slot_count || !count || count > kMaxSlots || new_slot >= count) {
      if (found) found->bound = false;
      ++state_.counters.unknown; return false;
    }
    // An unexpected selected slot is still a real raw event, but indicates a
    // missing rotation/binding relation. Do not guess intermediate generations.
    if (new_slot != (found->current_slot+1)%count) {
      found->bound = false; ++state_.counters.unknown; return false;
    }
    if (found->generations[new_slot] >= limits_.generations) {
      found->bound = false; ++state_.counters.unknown; return false;
    }
    ++found->generations[new_slot]; found->current_slot = new_slot;
    ++state_.counters.allocator_reuses;
    return true;
  }
  LeaseSet CaptureLeases() const noexcept {
    LeaseSet result{};
    for (unsigned i = 0; i < kAllocatorCount; ++i) {
      const auto &a = state_.allocators[i];
      if (!state_.poisoned && a.bound)
        result[i] = {a.address, a.current_slot, a.slot_count, a.binding,
                     a.generations[a.current_slot], true};
    }
    return result;
  }
  bool LeasesUnchanged(const LeaseSet &leases, const LeaseSet &fresh) const noexcept {
    if (state_.poisoned) return false;
    for (unsigned i = 0; i < kAllocatorCount; ++i) {
      const auto &a = state_.allocators[i]; const auto &l = leases[i]; const auto &f = fresh[i];
      if (!a.bound || !l.known || !f.known || l.allocator != a.address ||
          l.binding != a.binding || l.slot_count != a.slot_count || l.slot >= a.slot_count ||
          a.generations[l.slot] != l.generation || f.allocator != a.address ||
          f.binding != a.binding || f.slot_count != a.slot_count || f.slot != a.current_slot ||
          f.generation != a.generations[a.current_slot]) return false;
    }
    return true;
  }
  Consumer CaptureConsumer(WorkerOrigin worker, std::uint32_t head,
                           LeaseSet fresh) noexcept {
    if (!Step()) return {};
    if (state_.consumer_active) { Poison(); ++state_.counters.unknown; return {}; }
    if (!Worker(worker, 3, worker.caller == 0x8234EA1C) || (head && !Range(head, 4, 4))) return {};
    if (!Next(serial_)) return {};
    Consumer value;
    value.serial = serial_; value.worker = worker; value.head = head;
    const auto &s = state_.active_snapshot; const auto &l = state_.active_list;
    value.snapshot_adoption = s.token.generation; value.snapshot_publication = s.source_generation;
    value.list_adoption = l.token.generation; value.list_publication = l.source_generation;
    value.snapshot_origin = s.origin; value.list_origin = l.origin; value.leases = l.leases;
    value.snapshot_known = s.valid; value.list_known = l.valid;
    value.head_matches = l.valid && l.head == head;
    value.origins_equal = s.valid && l.valid && s.origin == l.origin;
    value.leases_known = l.leases_current && AllKnown(l.leases) && AllKnown(fresh);
    value.leases_unchanged = LeasesUnchanged(l.leases, fresh);
    value.invalidated = !s.valid || !l.valid || !value.head_matches || !value.leases_known || !value.leases_unchanged;
    const auto held = ObserveHeld(value.leases, fresh);
    value.held_entry = held.rows;
    value.held_entry_observed_mask = held.observed;
    value.held_entry_fresh_mask = held.fresh;
    value.held_entry_valid_mask = held.valid;
    value.entry_invalidated = value.invalidated;
    value.entry_leases_unchanged = value.leases_unchanged;
    consumer_ = value; consumer_invalidated_ = false; state_.consumer_active = true;
    ++state_.counters.consumer_entries;
    return value;
  }
  Consumer FinishConsumer(Consumer value, bool normal, LeaseSet fresh) noexcept {
    if (!state_.consumer_active || value != consumer_) {
      value.normal_return = false; value.invalidated = true;
      // A mismatched DTO has no observed finish phase; do not return forged or
      // previously completed finish diagnostics as a new model observation.
      value.held_finish = {};
      value.held_finish_observed_mask = value.held_finish_fresh_mask = value.held_finish_valid_mask = 0;
      value.held_binding_changed_mask = value.held_generation_changed_mask = 0;
      value.finish_leases_unchanged = false;
      // A failed return observation is not a harmless authorization retry.
      // Retire the in-flight association; a later DTO cannot revive it.
      state_.consumer_active = false; consumer_invalidated_ = true;
      if (Step()) ++state_.counters.unknown;
      return value;
    }
    const bool observed = Step();
    auto result = consumer_;
    result.normal_return = normal;
    const auto held = ObserveHeld(result.leases, fresh);
    result.held_finish = held.rows;
    result.held_finish_observed_mask = held.observed;
    result.held_finish_fresh_mask = held.fresh;
    result.held_finish_valid_mask = held.valid;
    for (unsigned i = 0; i < kAllocatorCount; ++i) {
      const auto& before = result.held_entry[i]; const auto& after = result.held_finish[i];
      if (!before.known || !after.known) continue;
      if (before.allocator != after.allocator || before.binding != after.binding ||
          before.slot_count != after.slot_count)
        result.held_binding_changed_mask |= 1u << i;
      else if (before.slot == after.slot && before.generation != after.generation)
        result.held_generation_changed_mask |= 1u << i;
    }
    result.snapshot_unchanged = state_.active_snapshot.valid &&
        state_.active_snapshot.token.generation == result.snapshot_adoption &&
        state_.active_snapshot.source_generation == result.snapshot_publication;
    result.list_unchanged = state_.active_list.valid &&
        state_.active_list.token.generation == result.list_adoption &&
        state_.active_list.source_generation == result.list_publication &&
        state_.active_list.head == result.head;
    result.finish_leases_unchanged = LeasesUnchanged(result.leases, fresh);
    result.leases_unchanged = result.leases_unchanged && result.finish_leases_unchanged;
    result.invalidated = result.invalidated || !observed || !normal || consumer_invalidated_ ||
                         !result.snapshot_unchanged || !result.list_unchanged || !result.leases_unchanged;
    state_.consumer_active = false;
    if (observed) {
      if (normal) ++state_.counters.consumer_returns;
      if (result.invalidated) ++state_.counters.consumer_invalid;
    }
    return result;
  }

 private:
  struct HeldObservation {
    LeaseSet rows{};
    std::uint32_t observed = 0, fresh = 0, valid = 0;
  };
  HeldObservation ObserveHeld(const LeaseSet& leases, const LeaseSet& fresh) const noexcept {
    HeldObservation result;
    for (unsigned i = 0; i < kAllocatorCount; ++i) {
      const auto& a = state_.allocators[i]; const auto& l = leases[i]; const auto& f = fresh[i];
      const auto bit = 1u << i;
      auto& row = result.rows[i];
      row = {a.address, l.slot, a.slot_count, a.binding,
             l.known && l.slot < kMaxSlots ? a.generations[l.slot] : 0, false};
      row.known = !state_.poisoned && a.bound && l.known && l.slot < a.slot_count;
      if (row.known) result.observed |= bit;
      const bool current = !state_.poisoned && a.bound && f.known &&
          f.allocator == a.address && f.binding == a.binding && f.slot_count == a.slot_count &&
          f.slot == a.current_slot && f.generation == a.generations[a.current_slot];
      if (current) result.fresh |= bit;
      if (current && row.known && row == l) result.valid |= bit;
    }
    return result;
  }
  static bool AllKnown(const LeaseSet &leases) noexcept {
    for (const auto &lease : leases) if (!lease.known) return false;
    return true;
  }
  bool Step() noexcept {
    if (state_.poisoned) return false;
    if (state_.counters.events >= limits_.events) {
      ++state_.counters.capacity_loss; Poison(); return false;
    }
    ++state_.counters.events; return true;
  }
  bool Next(std::uint64_t &value) noexcept {
    if (value >= limits_.generations) { Poison(); return false; }
    ++value; return true;
  }
  bool Main(MainOrigin origin) noexcept {
    if (!Valid(origin)) { ++state_.counters.unknown; return false; }
    if (main_.thread && (origin.thread != main_.thread || origin.main != main_.main ||
        origin.iteration < main_.iteration || origin.ticket < main_.ticket)) {
      ++state_.counters.unknown; Poison(); return false;
    }
    if (worker_thread_ && worker_thread_ == origin.thread) { ++state_.counters.unknown; Poison(); return false; }
    main_ = origin; return true;
  }
  bool Worker(WorkerOrigin origin, unsigned operation, bool caller_known) noexcept {
    if (!Valid(origin) || !caller_known) { ++state_.counters.unknown; return false; }
    if ((worker_thread_ && worker_thread_ != origin.thread) ||
        (main_.thread && main_.thread == origin.thread)) {
      ++state_.counters.unknown; Poison(); return false;
    }
    if (origin.invocation <= worker_invocations_[operation]) { ++state_.counters.unknown; return false; }
    worker_invocations_[operation] = origin.invocation;
    worker_thread_ = origin.thread; return true;
  }
  Token Mint(Transfer kind, std::uint64_t &generation) noexcept {
    if (!Next(serial_) || !Next(generation)) return {};
    ++state_.counters.started; return {serial_, generation, kind};
  }
  bool Commit(Token token, Token &pending, Transfer kind) noexcept {
    if (!Step()) return false;
    if (!token || token.kind != kind || token != pending) { ++state_.counters.unknown; return false; }
    pending = {}; ++state_.counters.committed; return true;
  }
  bool Abort(Token token, Transfer kind) noexcept {
    if (!Step()) return false;
    if (!token || token.kind != kind || token.serial > serial_ || token.generation > limits_.generations) {
      ++state_.counters.unknown; return false;
    }
    ++state_.counters.aborted; return true;
  }
  Limits limits_;
  CensusSnapshot state_{};
  MainOrigin main_{};
  std::uint64_t worker_thread_ = 0, serial_ = 0, binding_serial_ = 0;
  std::array<std::uint64_t, 4> worker_invocations_{};
  std::uint64_t snapshot_generation_ = 0, adoption_generation_ = 0;
  std::uint64_t list_generation_ = 0, take_generation_ = 0;
  Token snapshot_pending_{}, adoption_pending_{}, list_pending_{}, take_pending_{};
  Token adoption_source_{}, take_source_{};
  bool adoption_source_known_ = false, adoption_duplicate_ = false, take_source_known_ = false;
  Consumer consumer_{};
  bool consumer_invalidated_ = false;
};
static_assert(std::is_trivially_copyable_v<MainOrigin>);
static_assert(std::is_trivially_copyable_v<WorkerOrigin>);
static_assert(std::is_trivially_copyable_v<LeaseSet>);
static_assert(std::is_trivially_copyable_v<Consumer>);
static_assert(std::is_trivially_copyable_v<CensusSnapshot>);
} // namespace thps8::render_handoff
