#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#include "viewport_registry_generation_tuple_v67.h"

namespace thps8::camera_collector {

inline constexpr std::uint32_t kRegistryGlobal = 0x82779A70u;
inline constexpr std::uint32_t kRegistryCountGlobal = 0x82779A74u;
inline constexpr std::uint32_t kAllocatorPoolGlobal = 0x829713A8u;
inline constexpr std::uint32_t kCollectorClearLr = 0x823231E8u;
inline constexpr std::uint32_t kCollectorTeardownLr = 0x8232321Cu;
// After sub_82323E38 returns, sub_82323190 invokes the derived deleting
// destructor sub_8234ADE8 through vtable slot 0. That destructor directly
// invokes the base destructor sub_823240A0, which then calls sub_82324028.
inline constexpr std::uint32_t kCollectorDerivedDestructorLr = 0x8232323Cu;
inline constexpr std::uint32_t kCollectorDestructorLr = 0x8234AE28u;
inline constexpr std::uint32_t kCollectorDestructorClearLr = 0x823240C4u;
inline constexpr std::uint32_t kCollectorObjectFreeLr = 0x8234AE44u;
inline constexpr std::uint32_t kCollectorAllocatorLr = 0x82323288u;
inline constexpr std::size_t kMaxRegistryNodes = 64;
inline constexpr std::size_t kMaxRemovals = 32;
inline constexpr std::size_t kMaxSweepDepth = 4;

enum class CallerRole : std::uint8_t { Periodic, Maintenance, Unknown };
enum class ScanFault : std::uint8_t {
  None,
  Read,
  Topology,
  Count,
  Cycle,
  DuplicateObject,
  Capacity
};
enum class RemovalStatus : std::uint8_t {
  Complete,
  MissingClear,
  MissingTeardown,
  MissingAllocator,
  WrongOwner,
  WrongNode,
  WrongPool,
  WrongOrder,
  DuplicateNestedCall,
  MissingTeardownClear,
  PostconditionFailed
};

// Deliberately pointer-free public evidence. This seam does not sample the
// guest clock or make a pre-age eligibility claim.
struct RemovalObservation {
  RemovalStatus status = RemovalStatus::PostconditionFailed;
  bool clear_returned = false;
  bool teardown_clear_returned = false;
  bool teardown_returned = false;
  bool allocator_returned = false;
  bool postcondition_known = false;
  bool node_absent_post = false;
};

struct SweepObservation {
  CallerRole caller = CallerRole::Unknown;
  ScanFault pre_fault = ScanFault::None;
  ScanFault post_fault = ScanFault::None;
  bool complete = false;
  bool original_returned = false;
  bool caller_known = false;
  bool pre_scan_valid = false;
  bool post_scan_valid = false;
  bool pool_read_valid = false;
  bool count_delta_matches = false;
  bool no_additions = false;
  bool no_unexpected_removals = false;
  bool no_reuse = false;
  bool survivor_order_preserved = false;
  bool all_removal_candidates_complete = false;
  std::uint32_t pre_count = 0;
  std::uint32_t post_count = 0;
  std::uint32_t observed_pre_nodes = 0;
  std::uint32_t observed_post_nodes = 0;
  std::uint32_t completed_removals = 0;
  std::uint32_t removal_candidates = 0;
  std::uint32_t envelope_count = 0;
  std::uint32_t removal_loss = 0;
  std::uint32_t sweep_loss = 0;
  std::uint32_t read_faults = 0;
  std::uint32_t topology_faults = 0;
  std::uint32_t count_faults = 0;
  std::uint32_t cycle_faults = 0;
  std::uint32_t duplicate_faults = 0;
  std::uint32_t capacity_faults = 0;
  std::uint32_t order_faults = 0;
  std::uint32_t overflow_faults = 0;
  std::uint32_t underflow_faults = 0;
};

struct CaptureCounters {
  std::uint64_t sweeps = 0;
  std::uint64_t removal_envelopes = 0;
  std::uint64_t removal_loss = 0;
  std::uint64_t sweep_loss = 0;
  std::uint64_t read_faults = 0;
  std::uint64_t topology_faults = 0;
  std::uint64_t count_faults = 0;
  std::uint64_t cycle_faults = 0;
  std::uint64_t duplicate_faults = 0;
  std::uint64_t capacity_faults = 0;
  std::uint64_t order_faults = 0;
  std::uint64_t overflow_faults = 0;
  std::uint64_t underflow_faults = 0;
};

using OriginalCall = void (*)(void *, void *, std::uint8_t *);
using CheckedRead = bool (*)(void *, std::uint32_t, void *, std::size_t);
// Private V62 diagnostic only. Relation coherence deliberately does not alter
// the established V59 sweep/removal completeness contract.
enum class RelationStatus : std::uint8_t {
  NotObserved,
  Complete,
  PreReadFailed,
  TeardownReadFailed,
  Zero,
  Changed
};
// Private V63 diagnostic only. This status describes the exact object
// deallocation call nested in the deleting destructor. It must not alter the
// established V59 removal or V62 relation contracts.
enum class ObjectFreeStatus : std::uint8_t {
  NotObserved,
  DeleteNotRequested,
  Complete,
  Missing,
  WrongCaller,
  WrongOwner,
  WrongPool,
  WrongOrder,
  NestedCall,
  DuplicateCall,
};
struct PrivateRemovalEnvelope {
  RemovalObservation observation{};
  std::uint32_t private_owner = 0;
  std::uint32_t private_node = 0;
  std::uint32_t relation_token = 0;
  RelationStatus relation_status = RelationStatus::NotObserved;
  viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
      descriptor_tuple{};
  viewport_registry_generation_tuple_v67::CollectorTupleStatus tuple_status =
      viewport_registry_generation_tuple_v67::CollectorTupleStatus::NotObserved;
  ObjectFreeStatus object_free_status = ObjectFreeStatus::NotObserved;
  bool object_free_complete = false;
};
// The span is borrowed only for the dynamic callback invocation. A sink must
// synchronously consume or copy every envelope and must never retain the span
// or references into it after returning.
using BatchSink = void (*)(void *, SweepObservation,
                           std::span<const PrivateRemovalEnvelope>,
                           std::uintptr_t producer) noexcept;

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *sink_context = nullptr;
  BatchSink batch_sink = nullptr;
};

constexpr CallerRole ClassifyCaller(std::uint32_t lr) noexcept {
  return lr == 0x821C83C4u   ? CallerRole::Periodic
         : lr == 0x822FA824u ? CallerRole::Maintenance
                             : CallerRole::Unknown;
}

// Production callbacks are a nonthrowing contract; originals are required and
// non-null. Every capture calls its
// original exactly once and never writes guest_context, including after return.
void CaptureSweep(const CaptureOps &, void *guest_context, std::uint8_t *base,
                  CallerRole caller, std::uintptr_t producer) noexcept;
void CaptureTeardown(const CaptureOps &, void *guest_context,
                     std::uint8_t *base, std::uint32_t private_owner,
                     std::uint32_t lr) noexcept;
void CaptureDerivedDestructor(const CaptureOps &, void *guest_context,
                              std::uint8_t *base, std::uint32_t private_owner,
                              std::uint32_t saved_deleting_flags,
                              std::uint32_t lr) noexcept;
inline void CaptureDerivedDestructor(const CaptureOps &ops,
                                     void *guest_context, std::uint8_t *base,
                                     std::uint32_t private_owner,
                                     std::uint32_t lr) noexcept {
  CaptureDerivedDestructor(ops, guest_context, base, private_owner, 0, lr);
}
void CaptureDestructor(const CaptureOps &, void *guest_context,
                       std::uint8_t *base, std::uint32_t private_owner,
                       std::uint32_t lr) noexcept;
void CaptureObjectFree(const CaptureOps &, void *guest_context,
                       std::uint8_t *base, std::uint32_t private_pool,
                       std::uint32_t private_owner, std::uint32_t lr) noexcept;
void CaptureAllocator(const CaptureOps &, void *guest_context,
                      std::uint8_t *base, std::uint32_t private_pool,
                      std::uint32_t private_node, std::uint32_t lr) noexcept;

// Called only after the existing broad clear adapter's original has returned.
// Raw identities remain TLS-private and never enter either public observation.
void NoteCollectorClear(std::uint32_t private_owner, std::uint32_t lr) noexcept;

// The broad clear override uses this exact TLS-private router to keep the
// RoleC clear performed inside the exact accepted collector destructor bracket
// is kept out of standalone lifecycle ingress. Stage plus inner LR alone is
// insufficient: rejected/absent brackets, mismatches, and repeats return false
// and remain lifecycle-visible. The original still runs exactly once; only
// after it returns may the override record the nested collector fact below.
bool IsCollectorDestructorClear(std::uint32_t private_owner,
                                std::uint32_t lr) noexcept;
void NoteCollectorDestructorClear(std::uint32_t private_owner,
                                  std::uint32_t lr) noexcept;

CaptureCounters GetCountersForTest() noexcept;
void ResetForTest() noexcept;

static_assert(std::is_trivially_copyable_v<RemovalObservation>);
static_assert(std::is_trivially_copyable_v<SweepObservation>);
static_assert(std::is_standard_layout_v<RemovalObservation>);
static_assert(std::is_standard_layout_v<SweepObservation>);

} // namespace thps8::camera_collector
