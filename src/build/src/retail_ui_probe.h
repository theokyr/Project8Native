#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace thps8::retail_ui {

enum class Status {
  Complete, Missing, Unavailable, Unreadable, Malformed, Overflow, Cycle,
  Truncated, NonFinite, NegativeDimension, CallbackException, Partial
};
using CheckedRead = bool (*)(void*, uint32_t, void*, size_t);

// Numeric guest observations only. Coordinates are retail units, not output
// pixels. Independent reads do not constitute a synchronized guest snapshot.
struct Element {
  Status status = Status::Unavailable;
  // This is the inherited 0x00400000 suppression predicate only, NOT a claim
  // of visibility. Subtypes have additional gates; clear requires a complete
  // chain. Geometry failures do not erase already-read hierarchy fields.
  Status hierarchy_status = Status::Unavailable;
  Status suppression_status = Status::Unavailable;
  bool inherited_suppressed = false;
  Status sprite_clip_status = Status::Unavailable;
  int32_t clip_left = 0, clip_top = 0, clip_width = 0, clip_height = 0;
  uint32_t address = 0, id = 0, parent = 0, type = 0, flags = 0;
  uint32_t first_child = 0, next_sibling = 0;
  float local_x = 0, local_y = 0, global_x = 0, global_y = 0;
  float cached_global_x = 0, cached_global_y = 0;
  float width = 0, height = 0;
  float local_scale_x = 0, local_scale_y = 0;
  float getter_scale_x = 0, getter_scale_y = 0;
  float render_scale_x = 0, render_scale_y = 0;
  // Signed scale products, not hit rectangles. Sprite drawing takes absolute
  // scale for geometry and separately flips UVs for negative scale.
  float local_width = 0, local_height = 0, getter_width = 0, getter_height = 0;
  float render_width = 0, render_height = 0;
  float rotation = 0, justify_x = 0, justify_y = 0;
};
struct Focus {
  uint32_t address = 0, id = 0;
  uint8_t slot = 0, exclusion = 0;
};
struct Snapshot {
  Status disposition = Status::Unavailable;
  Status lookup_status = Status::Unavailable, scalar_status = Status::Unavailable;
  Status children_status = Status::Unavailable, ancestry_status = Status::Unavailable;
  Status mapping_status = Status::Unavailable;
  uint32_t requested_target = 0, registry_address = 0, focus_manager = 0;
  float position_scalar = 0;
  float ui_origin_x = 0, ui_origin_y = 0, ui_multiplier = 0;
  uint32_t draw_width = 0, draw_height = 0;
  uint32_t scissor_width = 0, scissor_height = 0;
  Element element;
  std::array<Element, 32> children{};
  size_t child_count = 0;
  std::array<Element, 8> ancestry{};
  size_t ancestor_count = 0;
  std::array<Focus, 64> focus{};
  size_t focus_count = 0;
  std::array<Status, 4> focus_status{Status::Unavailable, Status::Unavailable,
                                     Status::Unavailable, Status::Unavailable};
};

// Each registry collision chain is limited to 128 nodes. All other traversal
// limits are the fixed array capacities above. No guest calls, writes or heap.
Snapshot Capture(CheckedRead read, void* context, uint32_t target) noexcept;
const char* StatusName(Status status) noexcept;

enum class PrimitiveRole { Sprite, TextPrimary, TextShadow };
struct PrimitiveMember {
  uint32_t primitive = 0, element = 0, id = 0, parent = 0;
  PrimitiveRole role = PrimitiveRole::Sprite;
  uint32_t index = 0;
};
// Current checked root-scoped observations, NOT a synchronized tree snapshot
// or lifetime pin. No guest addresses from this result may be dereferenced.
struct MembershipScan {
  Status status = Status::Unavailable;
  uint32_t root_id = 0;
  uint32_t last_address = 0, last_id = 0, last_type = 0, last_vtable = 0;
  size_t elements = 0, count = 0;
  std::array<PrimitiveMember, 512> members{};
};
struct PrimitiveMatch {
  Status status = Status::Unavailable;
  PrimitiveMember member;
};
// At most 256 tree nodes, 32 primary and 32 shadow backends per text element.
// Every node ID is checked against a fresh bounded registry lookup. Unknown
// concrete types, broken links or exhausted bounds make the scope incomplete.
MembershipScan CaptureMembership(CheckedRead read, void* context, uint32_t root_id) noexcept;
PrimitiveMatch MatchPrimitive(const MembershipScan& scan, uint32_t primitive) noexcept;

}  // namespace thps8::retail_ui
