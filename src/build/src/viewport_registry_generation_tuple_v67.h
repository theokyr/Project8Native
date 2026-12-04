#pragma once

#include <cstdint>
#include <type_traits>

namespace thps8::viewport_registry_generation_tuple_v67 {

// Private diagnostic data. Values never enter the pointer-free trace; only
// equality and zero masks derived by the owner-bound ingress may be published.
struct OpaqueDescriptorTuple {
  std::uint32_t word_0c = 0;
  std::uint32_t word_10 = 0;
  std::uint32_t word_14 = 0;

  friend constexpr bool operator==(const OpaqueDescriptorTuple &,
                                   const OpaqueDescriptorTuple &) = default;
};

enum class ProducerTupleStatus : std::uint8_t {
  NotObserved = 0,
  Complete = 1,
  DescriptorReadFailed = 2,
  NodeReadFailed = 3,
  Unstable = 4,
  DescriptorMismatch = 5,
  Count = 6,
};

enum class CollectorTupleStatus : std::uint8_t {
  NotObserved = 0,
  Complete = 1,
  PreReadFailed = 2,
  TeardownReadFailed = 3,
  Changed = 4,
  Count = 5,
};

[[nodiscard]] constexpr std::uint8_t
EqualityMask(const OpaqueDescriptorTuple &left,
             const OpaqueDescriptorTuple &right) noexcept {
  return static_cast<std::uint8_t>((left.word_0c == right.word_0c ? 1u : 0u) |
                                   (left.word_10 == right.word_10 ? 2u : 0u) |
                                   (left.word_14 == right.word_14 ? 4u : 0u));
}

[[nodiscard]] constexpr std::uint8_t
ZeroMask(const OpaqueDescriptorTuple &value) noexcept {
  return static_cast<std::uint8_t>((value.word_0c == 0 ? 1u : 0u) |
                                   (value.word_10 == 0 ? 2u : 0u) |
                                   (value.word_14 == 0 ? 4u : 0u));
}

static_assert(std::is_trivially_copyable_v<OpaqueDescriptorTuple>);
static_assert(std::is_standard_layout_v<OpaqueDescriptorTuple>);

} // namespace thps8::viewport_registry_generation_tuple_v67
