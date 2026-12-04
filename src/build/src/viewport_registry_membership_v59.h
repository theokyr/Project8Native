#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "viewport_registry_generation_tuple_v67.h"

namespace thps8::viewport_registry_membership_v59 {

inline constexpr std::uint32_t kRegistryGlobal = 0x82779A70u;
inline constexpr std::uint32_t kRegistryCountGlobal = 0x82779A74u;
inline constexpr std::uint64_t kCanonicalCallerLr = 0x0000000082323164ull;
inline constexpr std::size_t kCapacity = 64;
using ProducerToken = std::uintptr_t;

enum class CallerClass : std::uint8_t { Canonical, Other };
enum class RequestClass : std::uint8_t { Skip, Insert };
enum class ScanFault : std::uint8_t {
  None,
  Read,
  Topology,
  Count,
  Cycle,
  DuplicateNode,
  DuplicateOwner,
  Capacity,
  Unstable,
};

// Pointer-free public evidence. Raw descriptor, owner, node, LR, and producer
// identities are confined to the synchronous private sink arguments.
struct Observation {
  CallerClass caller = CallerClass::Other;
  RequestClass request = RequestClass::Skip;
  ScanFault pre_fault = ScanFault::None;
  ScanFault post_fault = ScanFault::None;
  bool original_returned = false;
  bool pre_valid = false;
  bool post_valid = false;
  bool descriptor_read_valid = false;
  bool descriptor_owner_matches = false;
  bool count_plus_one = false;
  bool exactly_one_new_pair = false;
  bool survivors_unchanged_ordered = false;
  bool no_reuse = false;
  bool usable = false;
  bool relation_read_valid = false;
  bool relation_nonzero = false;
  bool relation_stable = false;
  bool relation_survivors_unchanged_ordered = false;
  bool relation_usable = false;
  std::uint32_t pre_count = 0;
  std::uint32_t post_count = 0;
};

struct PrivateInsertion {
  std::uint32_t node = 0;
  std::uint32_t owner = 0;
  std::uint32_t relation_token = 0;
  viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
      descriptor_tuple{};
  viewport_registry_generation_tuple_v67::ProducerTupleStatus tuple_status =
      viewport_registry_generation_tuple_v67::ProducerTupleStatus::NotObserved;
};

using OriginalCall = void (*)(void *, void *, std::uint8_t *);
using CheckedRead = bool (*)(void *, std::uint32_t, void *, std::size_t);
using ObservationSink = void (*)(void *, Observation, PrivateInsertion,
                                 ProducerToken) noexcept;

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *sink_context = nullptr;
  ObservationSink sink = nullptr;
};

[[nodiscard]] constexpr CallerClass ClassifyCaller(std::uint64_t lr) noexcept {
  return lr == kCanonicalCallerLr ? CallerClass::Canonical
                                  : CallerClass::Other;
}
[[nodiscard]] constexpr RequestClass ClassifyRequest(std::uint64_t r4) noexcept {
  return (r4 & 0xffu) != 0 ? RequestClass::Insert : RequestClass::Skip;
}

// `original` is required and receives the authoritative PPCContext exactly
// once. Capture never restores or synthesizes any part of that context.
void CaptureAroundOriginal(const CaptureOps &, void *guest_context,
                           std::uint8_t *base, std::uint32_t descriptor,
                           std::uint64_t lr, std::uint64_t input_r4,
                           ProducerToken) noexcept;

static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

} // namespace thps8::viewport_registry_membership_v59
