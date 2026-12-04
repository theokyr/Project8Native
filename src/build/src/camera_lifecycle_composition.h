#pragma once

#include <cstdint>
#include <type_traits>

namespace thps8::camera_lifecycle {

enum class OuterKind : std::uint8_t {
  Create,
  Assignment,
  LogicalRetire,
  StandaloneClear
};
enum class CallerRole : std::uint8_t { RoleA, RoleB, RoleC, Unknown };
enum class ClearRole : std::uint8_t {
  RoleA,
  RoleB,
  RoleC,
  RoleD,
  RoleE,
  RoleF,
  RoleG,
  RoleH,
  RoleI,
  RoleJ,
  Unknown
};
enum class CompositionStatus : std::uint8_t {
  Complete,
  MissingNestedClear,
  DuplicateNestedClear,
  WrongNestedOwner,
  WrongNestedLr,
  ScopeOverflow,
  ScopeUnderflow,
  OrphanClear
};

constexpr ClearRole ClassifyClearCaller(std::uint32_t lr) noexcept {
  switch (lr) {
  case 0x82323758u:
    return ClearRole::RoleA;
  case 0x82323810u:
    return ClearRole::RoleB;
  case 0x823240C4u:
    return ClearRole::RoleC;
  case 0x82291C18u:
    return ClearRole::RoleD;
  case 0x823223F0u:
    return ClearRole::RoleE;
  case 0x82323D90u:
    return ClearRole::RoleF;
  case 0x8232411Cu:
    return ClearRole::RoleG;
  case 0x8235C704u:
    return ClearRole::RoleH;
  case 0x82396CBCu:
    return ClearRole::RoleI;
  case 0x823231E8u:
    return ClearRole::RoleJ;
  default:
    return ClearRole::Unknown;
  }
}

struct Observation {
  OuterKind kind = OuterKind::Create;
  CallerRole caller = CallerRole::Unknown;
  ClearRole clear_role = ClearRole::Unknown;
  CompositionStatus status = CompositionStatus::ScopeUnderflow;
  bool owner_present = false;
  bool nested_clear_seen = false;
  bool pre_read_valid = false;
  bool post_read_valid = false;
  bool post_zero = false;
  bool postcondition_match = false;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

struct ScopeHandle {
  std::uint64_t id = 0;
  std::uint8_t depth = 0;
  bool accepted = false;
};

using Publish = void (*)(void *, Observation, std::uint32_t private_owner);

struct Composer {
  void *publish_context = nullptr;
  Publish publish = nullptr;
};
struct NestedClearResult {
  bool orphan = false;
  Observation observation{};
};

// TLS scopes compose retail calls; raw owner identity reaches only the private
// sink argument and is absent from the observation. LogicalRetire may begin
// with owner zero: its exact nested clear supplies the private owner, while the
// composite remains withheld until FinishScope after the outer return.
ScopeHandle BeginScope(OuterKind kind, CallerRole caller,
                       std::uint32_t private_owner) noexcept;
[[nodiscard]] NestedClearResult
NoteNestedClear(std::uint32_t private_owner, std::uint32_t lr,
                const Composer *orphan_publisher = nullptr) noexcept;
void FinishScope(ScopeHandle handle, const Composer &composer,
                 bool pre_read_valid, bool post_read_valid, bool post_zero,
                 bool postcondition_match) noexcept;
void ResetScopesForTest() noexcept;

} // namespace thps8::camera_lifecycle
