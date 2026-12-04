#include "main_loop_lifetime_capture.h"

#include <atomic>
#include <limits>
#include <sstream>

namespace thps8::main_loop_lifetime {
namespace {

constexpr unsigned kCountBits = 16;
constexpr std::uint64_t kCountMask = (std::uint64_t{1} << kCountBits) - 1;
constexpr unsigned kReturnShift = kCountBits;
constexpr std::uint64_t kActive = std::uint64_t{1} << 32;
constexpr std::uint64_t kSealed = std::uint64_t{1} << 33;
static_assert(kCountMask == kMaximumEventsPerGeneration);
constexpr std::uint64_t kUnsetCut = std::numeric_limits<std::uint64_t>::max();

#if ATOMIC_LLONG_LOCK_FREE == 2
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
#endif

struct Capture {
  std::atomic<std::uint64_t> generation{0};
  std::atomic<std::uint64_t> lifecycle{0};
  std::atomic<std::uint64_t> revision{0};
  std::atomic<std::uint64_t> writers{0};
  std::atomic<std::uint64_t> expected{0}, other{0};
  std::atomic<std::uint64_t> unresolved{0}, boundary{0}, auxiliary{0}, zero{0};
  std::atomic<std::uint64_t> reentries{0}, orphans{0};
  std::atomic<std::uint64_t> duplicates{0}, duplicate_seals{0};
  std::atomic<std::uint64_t> out_of_order{0}, invalid{0};
  std::atomic<std::uint64_t> overflows{0}, post_seal{0};
  std::atomic<std::uint64_t> generation_mismatches{0};
  std::atomic<std::uint64_t> resolution_attempts{0}, resolutions_accepted{0};
  std::atomic<std::uint64_t> resolution_no_active{0}, resolution_stale{0};
  std::atomic<std::uint64_t> resolution_nonmatching{0};
  std::atomic<std::uint64_t> resolution_already_resolved{0};
  std::atomic<std::uint64_t> event_ordinal{0};
  std::array<std::atomic<std::uint64_t>, kMilestoneCount> cuts{};
  std::array<std::atomic<std::uint64_t>, kMilestoneCount> cut_ordinals{};
  Capture() { for (auto &cut : cuts) cut.store(kUnsetCut); }
};
Capture g_capture;
std::atomic_flag g_mutation_serial = ATOMIC_FLAG_INIT;

// Serializes only short recorder mutations. It must never span the retail
// main loop; CaptureAroundOriginal enters and releases it before invocation.
class MutationSerialGuard {
public:
  MutationSerialGuard() {
    while (g_mutation_serial.test_and_set(std::memory_order_acquire)) {}
  }
  ~MutationSerialGuard() {
    g_mutation_serial.clear(std::memory_order_release);
  }
};

struct ThreadScope {
  std::uint64_t generation = 0;
  CallerClass caller = CallerClass::Other;
  OwnerRelation relation = OwnerRelation::ZeroIdentity;
  bool active = false;
};
thread_local ThreadScope g_scope;

class Writer {
public:
  Writer() { g_capture.writers.fetch_add(1, std::memory_order_acq_rel); }
  ~Writer() {
    g_capture.revision.fetch_add(1, std::memory_order_release);
    g_capture.writers.fetch_sub(1, std::memory_order_release);
  }
};

constexpr std::uint64_t Entries(std::uint64_t word) { return word & kCountMask; }
constexpr std::uint64_t Returns(std::uint64_t word) {
  return (word >> kReturnShift) & kCountMask;
}
constexpr bool Active(std::uint64_t word) { return (word & kActive) != 0; }

bool ValidCaller(CallerClass value) {
  return value == CallerClass::ExpectedOwner || value == CallerClass::Other;
}
bool ValidRelation(OwnerRelation value) {
  return value == OwnerRelation::UnresolvedGuest ||
         value == OwnerRelation::BoundaryOwner ||
         value == OwnerRelation::AuxiliaryGuest ||
         value == OwnerRelation::ZeroIdentity;
}
bool ValidMilestone(Milestone value) {
  const auto ordinal = static_cast<unsigned>(value);
  return ordinal >= 1 && ordinal <= kMilestoneCount;
}

const char *MilestoneName(Milestone value) {
  switch (value) {
  case Milestone::TerminalSinkReturned: return "terminal_sink_returned";
  case Milestone::SdkTerminateReturned: return "sdk_terminate_returned";
  case Milestone::BoundaryOwnerGuestExit: return "boundary_owner_guest_exit";
  case Milestone::OnShutdownEntered: return "on_shutdown_entered";
  case Milestone::OnShutdownReturned: return "on_shutdown_returned";
  case Milestone::AppDestructorEntered: return "app_destructor_entered";
  case Milestone::AppDestructorBodyReturning:
    return "app_destructor_body_returning";
  }
  return "invalid";
}
const char *CutName(CutState value) {
  switch (value) {
  case CutState::Unobserved: return "unobserved";
  case CutState::NeverEntered: return "never_entered";
  case CutState::Active: return "active";
  case CutState::Returned: return "returned";
  case CutState::Invalid: return "invalid";
  }
  return "invalid";
}

MilestoneCut DecodeCut(std::size_t index, std::uint64_t word) {
  MilestoneCut cut{};
  cut.milestone = static_cast<Milestone>(index + 1);
  if (word == kUnsetCut) return cut;
  cut.entries = Entries(word);
  cut.normal_returns = Returns(word);
  cut.active = Active(word);
  cut.event_ordinal =
      g_capture.cut_ordinals[index].load(std::memory_order_relaxed);
  if (cut.entries == 0 && cut.normal_returns == 0 && !cut.active)
    cut.state = CutState::NeverEntered;
  else if (cut.entries == cut.normal_returns + 1 && cut.active)
    cut.state = CutState::Active;
  else if (cut.entries == cut.normal_returns && !cut.active)
    cut.state = CutState::Returned;
  else
    cut.state = CutState::Invalid;
  return cut;
}

} // namespace

bool Snapshot::BalanceEquationValid() const noexcept {
  return entries == normal_returns + (active ? 1u : 0u);
}
bool Snapshot::CallerPartitionValid() const noexcept {
  return entries == expected_caller_entries + other_caller_entries;
}
bool Snapshot::OwnerPartitionValid() const noexcept {
  return entries == boundary_owner_entries + auxiliary_guest_entries +
                        zero_identity_entries + unresolved_guest_entries;
}
bool Snapshot::ResolutionEquationValid() const noexcept {
  return resolution_attempts ==
         resolutions_accepted + resolution_no_active + resolution_stale +
             resolution_nonmatching + resolution_already_resolved;
}
bool Snapshot::MilestoneCutsValid() const noexcept {
  for (const auto &cut : cuts) {
    // Milestones such as guest exit may truthfully remain unobserved while a
    // later host-lifecycle milestone occurs. Holes therefore mean absence,
    // not error; only the explicit partial-order edges below are contractual.
    if (cut.state == CutState::Invalid) return false;
  }
  const auto before = [this](Milestone first, Milestone second) {
    const auto &a = cuts[static_cast<std::size_t>(first) - 1];
    const auto &b = cuts[static_cast<std::size_t>(second) - 1];
    return a.event_ordinal == 0 || b.event_ordinal == 0 ||
           a.event_ordinal < b.event_ordinal;
  };
  return before(Milestone::TerminalSinkReturned,
                Milestone::SdkTerminateReturned) &&
         before(Milestone::OnShutdownEntered,
                Milestone::OnShutdownReturned) &&
         before(Milestone::OnShutdownReturned,
                Milestone::AppDestructorEntered) &&
         before(Milestone::AppDestructorEntered,
                Milestone::AppDestructorBodyReturning);
}
bool Snapshot::Valid() const noexcept {
  return stable && BalanceEquationValid() && CallerPartitionValid() &&
         OwnerPartitionValid() && ResolutionEquationValid() &&
         MilestoneCutsValid() && reentries == 0 &&
         orphan_returns == 0 && duplicate_milestones == 0 &&
         duplicate_seals == 0 && out_of_order_milestones == 0 &&
         invalid_events == 0 && overflows == 0 && post_seal_events == 0 &&
         generation_mismatches == 0 && resolution_no_active == 0 &&
         resolution_stale == 0 && resolution_nonmatching == 0;
}

std::uint64_t ResetCapture() noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  g_capture.lifecycle.store(0, std::memory_order_relaxed);
  g_capture.expected.store(0, std::memory_order_relaxed);
  g_capture.other.store(0, std::memory_order_relaxed);
  g_capture.boundary.store(0, std::memory_order_relaxed);
  g_capture.unresolved.store(0, std::memory_order_relaxed);
  g_capture.auxiliary.store(0, std::memory_order_relaxed);
  g_capture.zero.store(0, std::memory_order_relaxed);
  g_capture.reentries.store(0, std::memory_order_relaxed);
  g_capture.orphans.store(0, std::memory_order_relaxed);
  g_capture.duplicates.store(0, std::memory_order_relaxed);
  g_capture.duplicate_seals.store(0, std::memory_order_relaxed);
  g_capture.out_of_order.store(0, std::memory_order_relaxed);
  g_capture.invalid.store(0, std::memory_order_relaxed);
  g_capture.overflows.store(0, std::memory_order_relaxed);
  g_capture.post_seal.store(0, std::memory_order_relaxed);
  g_capture.generation_mismatches.store(0, std::memory_order_relaxed);
  g_capture.resolution_attempts.store(0, std::memory_order_relaxed);
  g_capture.resolutions_accepted.store(0, std::memory_order_relaxed);
  g_capture.resolution_no_active.store(0, std::memory_order_relaxed);
  g_capture.resolution_stale.store(0, std::memory_order_relaxed);
  g_capture.resolution_nonmatching.store(0, std::memory_order_relaxed);
  g_capture.resolution_already_resolved.store(0,
                                              std::memory_order_relaxed);
  g_capture.event_ordinal.store(0, std::memory_order_relaxed);
  for (std::size_t i = 0; i < kMilestoneCount; ++i) {
    g_capture.cuts[i].store(kUnsetCut, std::memory_order_relaxed);
    g_capture.cut_ordinals[i].store(0, std::memory_order_relaxed);
  }
  const auto generation =
      g_capture.generation.fetch_add(1, std::memory_order_acq_rel) + 1;
  return generation;
}

EventStatus MainLoopEnter(CallerClass caller, OwnerRelation relation) noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  if (!ValidCaller(caller) || !ValidRelation(relation)) {
    g_capture.invalid.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Invalid;
  }
  auto word = g_capture.lifecycle.load(std::memory_order_acquire);
  for (;;) {
    if (word & kSealed) {
      g_capture.post_seal.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::PostSeal;
    }
    if (Active(word)) {
      g_capture.reentries.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::Reentered;
    }
    if (Entries(word) == kCountMask) {
      g_capture.overflows.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::Overflow;
    }
    const auto next = (word + 1) | kActive;
    if (g_capture.lifecycle.compare_exchange_weak(
            word, next, std::memory_order_acq_rel, std::memory_order_acquire))
      break;
  }
  (caller == CallerClass::ExpectedOwner ? g_capture.expected : g_capture.other)
      .fetch_add(1, std::memory_order_relaxed);
  auto *relation_counter = relation == OwnerRelation::UnresolvedGuest
                               ? &g_capture.unresolved
                           : relation == OwnerRelation::BoundaryOwner
                               ? &g_capture.boundary
                               : relation == OwnerRelation::AuxiliaryGuest
                                     ? &g_capture.auxiliary
                                     : &g_capture.zero;
  relation_counter->fetch_add(1, std::memory_order_relaxed);
  g_scope = {.generation = g_capture.generation.load(std::memory_order_relaxed),
             .caller = caller,
             .relation = relation,
             .active = true};
  return EventStatus::Accepted;
}

EventStatus ResolveCurrentScopeAsBoundaryOwner() noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  g_capture.resolution_attempts.fetch_add(1, std::memory_order_relaxed);
  if (!g_scope.active) {
    g_capture.resolution_no_active.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Orphan;
  }
  if (g_scope.generation !=
      g_capture.generation.load(std::memory_order_acquire)) {
    g_scope.active = false;
    g_capture.resolution_stale.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Invalid;
  }
  if (g_scope.relation == OwnerRelation::BoundaryOwner) {
    g_capture.resolution_already_resolved.fetch_add(
        1, std::memory_order_relaxed);
    return EventStatus::Duplicate;
  }
  if (g_scope.relation != OwnerRelation::UnresolvedGuest) {
    g_capture.resolution_nonmatching.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Invalid;
  }
  g_capture.unresolved.fetch_sub(1, std::memory_order_relaxed);
  g_capture.boundary.fetch_add(1, std::memory_order_relaxed);
  g_scope.relation = OwnerRelation::BoundaryOwner;
  g_capture.resolutions_accepted.fetch_add(1, std::memory_order_relaxed);
  return EventStatus::Accepted;
}

EventStatus MainLoopNormalReturn() noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  if (!g_scope.active) {
    g_capture.orphans.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Orphan;
  }
  g_scope.active = false;
  if (g_scope.generation !=
      g_capture.generation.load(std::memory_order_acquire)) {
    g_capture.generation_mismatches.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Invalid;
  }
  auto word = g_capture.lifecycle.load(std::memory_order_acquire);
  for (;;) {
    if (word & kSealed) {
      g_capture.post_seal.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::PostSeal;
    }
    if (!Active(word)) {
      g_capture.orphans.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::Orphan;
    }
    if (Returns(word) == kCountMask) {
      g_capture.overflows.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::Overflow;
    }
    const auto next = (word + (std::uint64_t{1} << kReturnShift)) & ~kActive;
    if (g_capture.lifecycle.compare_exchange_weak(
            word, next, std::memory_order_acq_rel, std::memory_order_acquire))
      return EventStatus::Accepted;
  }
}

EventStatus ObserveMilestone(Milestone milestone) noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  if (!ValidMilestone(milestone)) {
    g_capture.invalid.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Invalid;
  }
  if (g_capture.lifecycle.load(std::memory_order_acquire) & kSealed) {
    g_capture.post_seal.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::PostSeal;
  }
  const auto ordinal = static_cast<std::uint8_t>(milestone);
  const auto index = static_cast<std::size_t>(ordinal - 1);
  if (g_capture.cuts[index].load(std::memory_order_acquire) != kUnsetCut) {
    g_capture.duplicates.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Duplicate;
  }
  const auto observed = [=](Milestone value) {
    return g_capture.cuts[static_cast<std::size_t>(value) - 1].load(
               std::memory_order_acquire) != kUnsetCut;
  };
  const bool order_invalid =
      (milestone == Milestone::SdkTerminateReturned &&
       !observed(Milestone::TerminalSinkReturned)) ||
      (milestone == Milestone::OnShutdownReturned &&
       !observed(Milestone::OnShutdownEntered)) ||
      (milestone == Milestone::AppDestructorEntered &&
       !observed(Milestone::OnShutdownReturned)) ||
      (milestone == Milestone::AppDestructorBodyReturning &&
       !observed(Milestone::AppDestructorEntered));
  if (order_invalid) {
    g_capture.out_of_order.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::OutOfOrder;
  }
  const auto cut = g_capture.lifecycle.load(std::memory_order_acquire);
  auto unset = kUnsetCut;
  if (!g_capture.cuts[index].compare_exchange_strong(
          unset, cut, std::memory_order_release, std::memory_order_relaxed)) {
    g_capture.duplicates.fetch_add(1, std::memory_order_relaxed);
    return EventStatus::Duplicate;
  }
  g_capture.cut_ordinals[index].store(
      g_capture.event_ordinal.fetch_add(1, std::memory_order_relaxed) + 1,
      std::memory_order_release);
  return EventStatus::Accepted;
}

EventStatus SealCapture() noexcept {
  MutationSerialGuard mutation_guard;
  Writer writer;
  auto word = g_capture.lifecycle.load(std::memory_order_acquire);
  for (;;) {
    if (word & kSealed) {
      g_capture.duplicate_seals.fetch_add(1, std::memory_order_relaxed);
      return EventStatus::Duplicate;
    }
    if (g_capture.lifecycle.compare_exchange_weak(
            word, word | kSealed, std::memory_order_acq_rel,
            std::memory_order_acquire))
      return EventStatus::Accepted;
  }
}

Snapshot SnapshotCapture() noexcept {
  Snapshot out{};
  for (unsigned attempt = 0; attempt < 16; ++attempt) {
    if (g_capture.writers.load(std::memory_order_acquire) != 0) continue;
    const auto revision = g_capture.revision.load(std::memory_order_acquire);
    const auto lifecycle = g_capture.lifecycle.load(std::memory_order_acquire);
    out.generation = g_capture.generation.load(std::memory_order_relaxed);
    out.entries = Entries(lifecycle);
    out.normal_returns = Returns(lifecycle);
    out.active = Active(lifecycle);
    out.sealed = (lifecycle & kSealed) != 0;
    out.expected_caller_entries = g_capture.expected.load(std::memory_order_relaxed);
    out.other_caller_entries = g_capture.other.load(std::memory_order_relaxed);
    out.boundary_owner_entries = g_capture.boundary.load(std::memory_order_relaxed);
    out.unresolved_guest_entries =
        g_capture.unresolved.load(std::memory_order_relaxed);
    out.auxiliary_guest_entries = g_capture.auxiliary.load(std::memory_order_relaxed);
    out.zero_identity_entries = g_capture.zero.load(std::memory_order_relaxed);
    out.reentries = g_capture.reentries.load(std::memory_order_relaxed);
    out.orphan_returns = g_capture.orphans.load(std::memory_order_relaxed);
    out.duplicate_milestones = g_capture.duplicates.load(std::memory_order_relaxed);
    out.duplicate_seals = g_capture.duplicate_seals.load(std::memory_order_relaxed);
    out.out_of_order_milestones = g_capture.out_of_order.load(std::memory_order_relaxed);
    out.invalid_events = g_capture.invalid.load(std::memory_order_relaxed);
    out.overflows = g_capture.overflows.load(std::memory_order_relaxed);
    out.post_seal_events = g_capture.post_seal.load(std::memory_order_relaxed);
    out.generation_mismatches =
        g_capture.generation_mismatches.load(std::memory_order_relaxed);
    out.resolution_attempts =
        g_capture.resolution_attempts.load(std::memory_order_relaxed);
    out.resolutions_accepted =
        g_capture.resolutions_accepted.load(std::memory_order_relaxed);
    out.resolution_no_active =
        g_capture.resolution_no_active.load(std::memory_order_relaxed);
    out.resolution_stale =
        g_capture.resolution_stale.load(std::memory_order_relaxed);
    out.resolution_nonmatching =
        g_capture.resolution_nonmatching.load(std::memory_order_relaxed);
    out.resolution_already_resolved =
        g_capture.resolution_already_resolved.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < out.cuts.size(); ++i)
      out.cuts[i] = DecodeCut(i, g_capture.cuts[i].load(std::memory_order_relaxed));
    if (g_capture.writers.load(std::memory_order_acquire) == 0 &&
        revision == g_capture.revision.load(std::memory_order_acquire)) {
      out.stable = true;
      return out;
    }
  }
  out.stable = false;
  return out;
}

std::string SerializeJson(const Snapshot &s) {
  std::ostringstream out;
  out << "{\"schema\":1,\"generation\":" << s.generation
      << ",\"entries\":" << s.entries
      << ",\"normal_returns\":" << s.normal_returns
      << ",\"active\":" << (s.active ? "true" : "false")
      << ",\"sealed\":" << (s.sealed ? "true" : "false")
      << ",\"stable\":" << (s.stable ? "true" : "false")
      << ",\"caller_entries\":{\"expected_owner\":"
      << s.expected_caller_entries << ",\"other\":" << s.other_caller_entries
      << "},\"owner_entries\":{\"boundary_owner\":"
      << s.boundary_owner_entries << ",\"unresolved_guest\":"
      << s.unresolved_guest_entries << ",\"auxiliary_guest\":"
      << s.auxiliary_guest_entries << ",\"zero_identity\":"
      << s.zero_identity_entries << "},\"anomalies\":{\"reentries\":"
      << s.reentries << ",\"orphan_returns\":" << s.orphan_returns
      << ",\"duplicate_milestones\":" << s.duplicate_milestones
      << ",\"duplicate_seals\":" << s.duplicate_seals
      << ",\"out_of_order_milestones\":" << s.out_of_order_milestones
      << ",\"invalid_events\":" << s.invalid_events
      << ",\"overflows\":" << s.overflows
      << ",\"post_seal_events\":" << s.post_seal_events
      << ",\"generation_mismatches\":" << s.generation_mismatches
      << ",\"resolution_attempts\":" << s.resolution_attempts
      << ",\"resolutions_accepted\":" << s.resolutions_accepted
      << ",\"resolution_no_active\":" << s.resolution_no_active
      << ",\"resolution_stale\":" << s.resolution_stale
      << ",\"resolution_nonmatching\":" << s.resolution_nonmatching
      << ",\"resolution_already_resolved\":"
      << s.resolution_already_resolved
      << "},\"equations\":{\"balance\":"
      << (s.BalanceEquationValid() ? "true" : "false")
      << ",\"caller_partition\":"
      << (s.CallerPartitionValid() ? "true" : "false")
      << ",\"owner_partition\":"
      << (s.OwnerPartitionValid() ? "true" : "false")
      << ",\"resolution_partition\":"
      << (s.ResolutionEquationValid() ? "true" : "false")
      << ",\"milestone_cuts\":"
      << (s.MilestoneCutsValid() ? "true" : "false")
      << "},\"milestone_cuts\":[";
  for (std::size_t i = 0; i < s.cuts.size(); ++i) {
    if (i) out << ',';
    const auto &cut = s.cuts[i];
    out << "{\"milestone\":\"" << MilestoneName(cut.milestone)
        << "\",\"state\":\"" << CutName(cut.state)
        << "\",\"entries\":" << cut.entries
        << ",\"normal_returns\":" << cut.normal_returns
        << ",\"active\":" << (cut.active ? "true" : "false")
        << ",\"event_ordinal\":" << cut.event_ordinal << '}';
  }
  out << "]}";
  return out.str();
}

} // namespace thps8::main_loop_lifetime
