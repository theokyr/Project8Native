#include "camera_lifecycle_composition.h"

#include <array>

namespace thps8::camera_lifecycle {
namespace {
struct Scope {
  std::uint64_t id = 0;
  OuterKind kind{};
  CallerRole caller{};
  std::uint32_t owner{};
  CompositionStatus status = CompositionStatus::Complete;
  bool clear = false;
};
thread_local std::array<Scope, 8> scopes{};
thread_local std::size_t depth = 0;
thread_local bool overflow = false;
thread_local std::uint64_t next_id = 1;
thread_local std::array<std::uint64_t, 8> rejected_ids{};
thread_local std::size_t rejected_depth = 0;

bool RequiresClear(OuterKind kind) {
  return kind == OuterKind::Assignment || kind == OuterKind::LogicalRetire;
}
std::uint32_t ExpectedLr(OuterKind kind) {
  if (kind == OuterKind::Assignment)
    return 0x82291C18u;
  return kind == OuterKind::LogicalRetire ? 0x823223F0u : 0;
}
} // namespace

ScopeHandle BeginScope(OuterKind kind, CallerRole caller,
                       std::uint32_t private_owner) noexcept {
  if (depth == scopes.size()) {
    overflow = true;
    const auto id = next_id++;
    if (rejected_depth < rejected_ids.size())
      rejected_ids[rejected_depth++] = id;
    return {
        .id = id, .depth = static_cast<std::uint8_t>(depth), .accepted = false};
  }
  const ScopeHandle handle{next_id++, static_cast<std::uint8_t>(depth), true};
  scopes[depth++] = {
      .id = handle.id, .kind = kind, .caller = caller, .owner = private_owner};
  return handle;
}

NestedClearResult NoteNestedClear(std::uint32_t private_owner, std::uint32_t lr,
                                  const Composer *orphan_publisher) noexcept {
  if (rejected_depth != 0) {
    const Observation suppressed{.kind = OuterKind::StandaloneClear,
                                 .clear_role = ClassifyClearCaller(lr),
                                 .status = CompositionStatus::ScopeOverflow,
                                 .owner_present = private_owner != 0};
    if (orphan_publisher != nullptr && orphan_publisher->publish != nullptr)
      orphan_publisher->publish(orphan_publisher->publish_context, suppressed,
                                private_owner);
    return {.orphan = true, .observation = suppressed};
  }
  if (depth == 0) {
    const Observation orphan{.kind = OuterKind::StandaloneClear,
                             .clear_role = ClassifyClearCaller(lr),
                             .status = CompositionStatus::OrphanClear,
                             .owner_present = private_owner != 0};
    if (orphan_publisher != nullptr && orphan_publisher->publish != nullptr)
      orphan_publisher->publish(orphan_publisher->publish_context, orphan,
                                private_owner);
    return {.orphan = true, .observation = orphan};
  }
  auto &scope = scopes[depth - 1];
  if (scope.clear) {
    scope.status = CompositionStatus::DuplicateNestedClear;
    return {};
  }
  if (scope.kind != OuterKind::LogicalRetire && scope.owner != private_owner) {
    scope.status = CompositionStatus::WrongNestedOwner;
    return {};
  }
  if (!RequiresClear(scope.kind) || lr != ExpectedLr(scope.kind) ||
      ClassifyClearCaller(lr) == ClearRole::Unknown) {
    scope.status = CompositionStatus::WrongNestedLr;
    return {};
  }
  if (scope.kind == OuterKind::LogicalRetire && scope.owner == 0)
    scope.owner = private_owner;
  if (scope.owner != private_owner) {
    scope.status = CompositionStatus::WrongNestedOwner;
    return {};
  }
  scope.clear = true;
  return {};
}

void FinishScope(ScopeHandle handle, const Composer &composer,
                 bool pre_read_valid, bool post_read_valid, bool post_zero,
                 bool postcondition_match) noexcept {
  if (!handle.accepted) {
    const bool matches =
        rejected_depth != 0 && rejected_ids[rejected_depth - 1] == handle.id;
    if (matches)
      --rejected_depth;
    if (composer.publish != nullptr)
      composer.publish(composer.publish_context,
                       {.status = matches ? CompositionStatus::ScopeOverflow
                                          : CompositionStatus::ScopeUnderflow},
                       0);
    overflow = false;
    return;
  }
  if (depth == 0 || scopes[depth - 1].id != handle.id ||
      handle.depth != depth - 1) {
    if (composer.publish != nullptr)
      composer.publish(composer.publish_context,
                       {.status = CompositionStatus::ScopeUnderflow}, 0);
    return;
  }
  auto scope = scopes[--depth];
  if (composer.publish == nullptr)
    return;
  if (scope.status == CompositionStatus::Complete &&
      RequiresClear(scope.kind) && !scope.clear)
    scope.status = CompositionStatus::MissingNestedClear;
  composer.publish(
      composer.publish_context,
      {.kind = scope.kind,
       .caller = scope.caller,
       .clear_role = scope.clear ? ClassifyClearCaller(ExpectedLr(scope.kind))
                                 : ClearRole::Unknown,
       .status = scope.status,
       .owner_present = scope.owner != 0,
       .nested_clear_seen = scope.clear,
       .pre_read_valid = pre_read_valid,
       .post_read_valid = post_read_valid,
       .post_zero = post_zero,
       .postcondition_match = postcondition_match},
      scope.owner);
}

void ResetScopesForTest() noexcept {
  depth = 0;
  overflow = false;
  next_id = 1;
  rejected_depth = 0;
}
} // namespace thps8::camera_lifecycle
