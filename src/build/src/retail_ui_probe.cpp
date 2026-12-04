#include "retail_ui_probe.h"

#include <bit>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace thps8::retail_ui {
namespace {

constexpr uint32_t kRegistry = 0x82750290;
constexpr uint32_t kScalar = 0x82000bf4;
constexpr uint32_t kFocusManager = 0x829708e4;

struct Reader {
  CheckedRead callback;
  void* context;
  Status status = Status::Complete;

  bool Bytes(uint32_t base, uint64_t offset, void* out, size_t size) noexcept {
    const uint64_t address = uint64_t(base) + offset;
    if (address > UINT32_MAX || size > uint64_t(UINT32_MAX) + 1 - address) {
      status = Status::Overflow;
      return false;
    }
    if (!callback) {
      status = Status::Unavailable;
      return false;
    }
    try {
      if (callback(context, static_cast<uint32_t>(address), out, size)) return true;
      status = Status::Unreadable;
    } catch (...) {
      status = Status::CallbackException;
    }
    return false;
  }
  bool U32(uint32_t base, uint64_t offset, uint32_t& value) noexcept {
    std::array<uint8_t, 4> bytes{};
    if (!Bytes(base, offset, bytes.data(), bytes.size())) return false;
    value = (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
            (uint32_t(bytes[2]) << 8) | bytes[3];
    return true;
  }
  bool F32(uint32_t base, uint64_t offset, float& value) noexcept {
    uint32_t bits = 0;
    if (!U32(base, offset, bits)) return false;
    value = std::bit_cast<float>(bits);
    if (!std::isfinite(value)) {
      status = Status::NonFinite;
      return false;
    }
    return true;
  }
  bool Position(uint32_t base, uint32_t offset, float scalar, float& value) noexcept {
    std::array<uint8_t, 2> bytes{};
    if (!Bytes(base, offset, bytes.data(), bytes.size())) return false;
    const uint16_t bits = uint16_t((uint16_t(bytes[0]) << 8) | bytes[1]);
    value = static_cast<float>(std::bit_cast<int16_t>(bits)) * scalar;
    if (!std::isfinite(value)) {
      status = Status::NonFinite;
      return false;
    }
    return true;
  }
};

template <size_t N>
bool Seen(const std::array<uint32_t, N>& seen, size_t count, uint32_t address) noexcept {
  for (size_t i = 0; i < count; ++i) if (seen[i] == address) return true;
  return false;
}

Status LookupTable(Reader& read, uint32_t table, uint32_t target, uint32_t& result) noexcept {
  result = 0;
  if (!table) return Status::Missing;
  uint32_t buckets = 0, exponent = 0;
  if (!read.U32(table, 4, buckets)) return read.status;
  if (!buckets) return Status::Missing;
  if (!read.U32(table, 0, exponent)) return read.status;
  // Reject malformed shift counts instead of reproducing guest wraparound.
  if (exponent >= 32) return Status::Malformed;
  const uint64_t bucket = uint64_t(target & ((uint32_t(1) << exponent) - 1)) * 12;
  if (uint64_t(buckets) + bucket > UINT32_MAX) return Status::Overflow;
  uint32_t node = static_cast<uint32_t>(uint64_t(buckets) + bucket);
  std::array<uint32_t, 128> seen{};
  size_t count = 0;
  while (node) {
    if (Seen(seen, count, node)) return Status::Cycle;
    if (count == seen.size()) return Status::Truncated;
    seen[count++] = node;
    uint32_t id = 0, value = 0, next = 0;
    if (!read.U32(node, 0, id)) return read.status;
    if (id == target) {
      uint8_t accepts_zero = 0;
      if (!read.Bytes(table, 21, &accepts_zero, 1) || !read.U32(node, 4, value)) {
        return read.status;
      }
      if (accepts_zero || value) {
        result = value;
        return value ? Status::Complete : Status::Missing;
      }
    }
    if (!read.U32(node, 8, next)) return read.status;
    node = next;
  }
  return Status::Missing;
}

Status Lookup(Reader& read, uint32_t target, uint32_t& registry, uint32_t& element) noexcept {
  if (!read.U32(kRegistry, 0, registry)) return read.status;
  if (!registry) return Status::Unavailable;
  for (uint32_t offset : {8u, 12u}) {
    uint32_t table = 0;
    if (!read.U32(registry, offset, table)) return read.status;
    const auto status = LookupTable(read, table, target, element);
    if (status != Status::Missing) return status;
  }
  return Status::Missing;
}

void ObserveSpriteClip(Reader& read, Element& element) noexcept {
  if (element.type != 0xb12b510a) return;
  uint32_t wrapper = 0, inner = 0, clip = 0;
  if (!read.U32(element.address, 456, wrapper)) {
    element.sprite_clip_status = read.status;
    return;
  }
  if (!wrapper) return;
  if (!read.U32(wrapper, 28, inner)) {
    element.sprite_clip_status = read.status;
    return;
  }
  if (!inner) return;
  if (!read.U32(inner, 28, clip)) {
    element.sprite_clip_status = read.status;
    return;
  }
  if (!clip) {
    element.sprite_clip_status = Status::Missing;
    return;
  }
  uint32_t left = 0, top = 0, width = 0, height = 0;
  if (!read.U32(clip, 4, left) || !read.U32(clip, 8, top) ||
      !read.U32(clip, 12, width) || !read.U32(clip, 16, height)) {
    element.sprite_clip_status = read.status;
    return;
  }
  element.clip_left = std::bit_cast<int32_t>(left);
  element.clip_top = std::bit_cast<int32_t>(top);
  element.clip_width = std::bit_cast<int32_t>(width);
  element.clip_height = std::bit_cast<int32_t>(height);
  element.sprite_clip_status = element.clip_width < 0 || element.clip_height < 0
                                   ? Status::NegativeDimension : Status::Complete;
}

bool ClipComplete(const Element& element) noexcept {
  return element.type != 0xb12b510a || element.sprite_clip_status == Status::Complete ||
         element.sprite_clip_status == Status::Missing;
}

Element ObserveElement(Reader& read, uint32_t address, float scalar) noexcept {
  Element element;
  element.address = address;
  if (!address) return element;
  if (!read.U32(address, 40, element.id) || !read.U32(address, 96, element.parent) ||
      !read.U32(address, 28, element.type) || !read.U32(address, 8, element.flags) ||
      !read.U32(address, 108, element.first_child) || !read.U32(address, 120, element.next_sibling)) {
    element.hierarchy_status = element.status = read.status;
    return element;
  }
  element.hierarchy_status = Status::Complete;
  if (!read.Position(address, 268, scalar, element.local_x) ||
      !read.Position(address, 270, scalar, element.local_y) ||
      !read.Position(address, 364, scalar, element.global_x) ||
      !read.Position(address, 366, scalar, element.global_y) ||
      !read.F32(address, 352, element.cached_global_x) ||
      !read.F32(address, 356, element.cached_global_y) ||
      !read.F32(address, 196, element.local_scale_x) ||
      !read.F32(address, 200, element.local_scale_y) ||
      !read.F32(address, 380, element.getter_scale_x) ||
      !read.F32(address, 384, element.getter_scale_y) ||
      !read.F32(address, 372, element.render_scale_x) ||
      !read.F32(address, 376, element.render_scale_y) ||
      !read.F32(address, 388, element.rotation) ||
      !read.F32(address, 400, element.justify_x) || !read.F32(address, 404, element.justify_y) ||
      !read.F32(address, 408, element.width) || !read.F32(address, 412, element.height)) {
    element.status = read.status;
    return element;
  }
  element.local_width = element.width * element.local_scale_x;
  element.local_height = element.height * element.local_scale_y;
  element.getter_width = element.width * element.getter_scale_x;
  element.getter_height = element.height * element.getter_scale_y;
  element.render_width = element.width * element.render_scale_x;
  element.render_height = element.height * element.render_scale_y;
  for (float dimension : {element.width, element.height, element.local_width, element.local_height,
                          element.getter_width, element.getter_height,
                          element.render_width, element.render_height}) {
    if (!std::isfinite(dimension)) {
      element.status = Status::NonFinite;
      return element;
    }
  }
  if (element.width < 0 || element.height < 0) {
    element.status = Status::NegativeDimension;
    return element;
  }
  element.status = Status::Complete;
  ObserveSpriteClip(read, element);
  return element;
}

template <size_t N>
Status Elements(Reader& read, uint32_t next, uint32_t root, float scalar,
                std::array<Element, N>& out, size_t& count, bool ancestry) noexcept {
  std::array<uint32_t, N + 1> seen{};
  seen[0] = root;
  while (next) {
    if (Seen(seen, count + 1, next)) return Status::Cycle;
    if (count == out.size()) return Status::Truncated;
    seen[count + 1] = next;
    out[count] = ObserveElement(read, next, scalar);
    auto& element = out[count++];
    if (element.status != Status::Complete) return element.status;
    if (!ancestry && element.parent != root) {
      element.status = Status::Malformed;
      return element.status;
    }
    next = ancestry ? element.parent : element.next_sibling;
  }
  return Status::Complete;
}

void ObserveFocus(Reader& read, Snapshot& out) noexcept {
  if (!read.U32(kFocusManager, 0, out.focus_manager)) {
    out.focus_status.fill(read.status);
    return;
  }
  if (!out.focus_manager) {
    out.focus_status.fill(Status::Unavailable);
    return;
  }
  for (uint8_t slot = 0; slot < 4; ++slot) {
    uint32_t node = 0;
    if (!read.U32(out.focus_manager, 1244 + 4 * slot, node)) {
      out.focus_status[slot] = read.status;
      continue;
    }
    out.focus_status[slot] = Status::Complete;
    std::array<uint32_t, 64> seen{};
    size_t seen_count = 0;
    while (node) {
      if (Seen(seen, seen_count, node)) {
        out.focus_status[slot] = Status::Cycle;
        break;
      }
      if (out.focus_count == out.focus.size()) {
        out.focus_status[slot] = Status::Truncated;
        break;
      }
      seen[seen_count++] = node;
      Focus focus;
      focus.address = node;
      focus.slot = slot;
      uint32_t next = 0;
      if (!read.U32(node, 12, focus.id) || !read.U32(node, 16, next) ||
          !read.Bytes(node, 21, &focus.exclusion, 1)) {
        out.focus_status[slot] = read.status;
        break;
      }
      out.focus[out.focus_count++] = focus;
      node = next;
    }
  }
}

void ObserveMapping(Reader& read, Snapshot& out) noexcept {
  // Independent renderer globals, not inferred viewport/output dimensions.
  // Sample every field once even if an earlier mapping field is unavailable.
  out.mapping_status = Status::Complete;
  const auto record = [&](bool available) {
    if (!available && out.mapping_status == Status::Complete) out.mapping_status = read.status;
  };
  record(read.F32(0x82803a04, 0, out.ui_origin_x));
  record(read.F32(0x82803a08, 0, out.ui_origin_y));
  record(read.F32(0x826e63a4, 0, out.ui_multiplier));
  record(read.U32(0x827f1e38, 0, out.draw_width));
  record(read.U32(0x827f1e3c, 0, out.draw_height));
  record(read.U32(0x827f9448, 0, out.scissor_width));
  record(read.U32(0x827f944c, 0, out.scissor_height));
  if (out.mapping_status == Status::Complete &&
      (!(out.ui_multiplier > 0) || !out.draw_width || !out.draw_height ||
       !out.scissor_width || !out.scissor_height || out.draw_width > INT32_MAX ||
       out.draw_height > INT32_MAX || out.scissor_width > INT32_MAX ||
       out.scissor_height > INT32_MAX)) {
    out.mapping_status = Status::Malformed;
  }
}

// Resolve only against the captured chain; never chase guest pointers again.
// A witnessed suppression flag is conclusive even if a later ancestor is
// unreadable. Absence of the flag is conclusive only at a proven null root.
void ResolveSuppression(Element& element, const Snapshot& snapshot,
                        size_t first_ancestor, bool include_target) noexcept {
  const auto inspect = [&](const Element& node) {
    if (node.hierarchy_status != Status::Complete) {
      element.suppression_status = node.hierarchy_status;
      return false;
    }
    if ((node.flags & 0x00400000u) != 0) {
      element.inherited_suppressed = true;
      element.suppression_status = Status::Complete;
      return false;
    }
    return true;
  };
  if (!inspect(element)) return;
  if (!element.parent) {
    element.suppression_status = Status::Complete;
    return;
  }
  if (include_target && !inspect(snapshot.element)) return;
  for (size_t i = first_ancestor; i < snapshot.ancestor_count; ++i) {
    if (!inspect(snapshot.ancestry[i])) return;
  }
  element.suppression_status = snapshot.ancestry_status;
}

}  // namespace

Snapshot Capture(CheckedRead callback, void* context, uint32_t target) noexcept {
  Snapshot out;
  out.requested_target = target;
  Reader read{callback, context};
  ObserveMapping(read, out);
  out.scalar_status = read.F32(kScalar, 0, out.position_scalar) ? Status::Complete : read.status;
  uint32_t address = 0;
  out.lookup_status = Lookup(read, target, out.registry_address, address);
  out.disposition = out.lookup_status;
  if (out.lookup_status == Status::Complete) {
    out.element.address = address;
    if (out.scalar_status != Status::Complete) {
      out.element.status = out.scalar_status;
    } else {
      out.element = ObserveElement(read, address, out.position_scalar);
      if (out.element.status == Status::Complete && out.element.id != target) {
        out.element.status = Status::Malformed;
      }
    }
    out.disposition = out.element.status;
    if (out.element.status == Status::Complete) {
      out.children_status = Elements(read, out.element.first_child, address, out.position_scalar,
                                      out.children, out.child_count, false);
      out.ancestry_status = Elements(read, out.element.parent, address, out.position_scalar,
                                      out.ancestry, out.ancestor_count, true);
      if (out.children_status != Status::Complete || out.ancestry_status != Status::Complete) {
        out.disposition = Status::Partial;
      }
    }
  }
  ObserveFocus(read, out);
  if (out.element.status == Status::Complete) {
    ResolveSuppression(out.element, out, 0, false);
    for (size_t i = 0; i < out.child_count; ++i) {
      auto& child = out.children[i];
      // A malformed child-to-target link cannot borrow target ancestry.
      if (child.parent != out.element.address) {
        child.suppression_status = Status::Malformed;
      } else {
        ResolveSuppression(child, out, 0, true);
      }
    }
    for (size_t i = 0; i < out.ancestor_count; ++i) {
      ResolveSuppression(out.ancestry[i], out, i + 1, false);
    }
  }
  if (out.disposition == Status::Complete) {
    if (out.mapping_status != Status::Complete) out.disposition = Status::Partial;
    if (!ClipComplete(out.element)) out.disposition = Status::Partial;
    for (size_t i = 0; i < out.child_count; ++i) {
      if (!ClipComplete(out.children[i])) out.disposition = Status::Partial;
    }
    for (size_t i = 0; i < out.ancestor_count; ++i) {
      if (!ClipComplete(out.ancestry[i])) out.disposition = Status::Partial;
    }
    for (Status status : out.focus_status) {
      if (status != Status::Complete) out.disposition = Status::Partial;
    }
  }
  return out;
}

MembershipScan CaptureMembership(CheckedRead callback, void* context, uint32_t root_id) noexcept {
  MembershipScan out;
  out.root_id = root_id;
  if (!root_id || root_id == 0xdeadbeef) return out;
  Reader read{callback, context};
  uint32_t registry = 0, root = 0;
  out.status = Lookup(read, root_id, registry, root);
  if (out.status != Status::Complete) return out;
  struct Node { uint32_t address = 0, parent = 0; };
  std::array<Node, 256> queue{};
  std::array<uint32_t, 256> ids{};
  queue[0] = {root, 0};
  size_t queued = 1;
  auto enqueue = [&](uint32_t address, uint32_t parent) {
    if (!address) return true;
    for (size_t i = 0; i < queued; ++i) {
      if (queue[i].address == address) { out.status = Status::Cycle; return false; }
    }
    if (queued == queue.size()) { out.status = Status::Truncated; return false; }
    queue[queued++] = {address, parent};
    return true;
  };
  auto vtable = [&](uint32_t address, uint32_t expected) {
    uint32_t actual = 0;
    if (!address) { out.status = Status::Malformed; return false; }
    if (!read.U32(address, 0, actual)) { out.status = read.status; return false; }
    if (actual != expected) { out.status = Status::Malformed; return false; }
    return true;
  };
  auto append = [&](uint32_t primitive, uint32_t element, uint32_t id,
                    uint32_t parent, PrimitiveRole role, uint32_t index) {
    if (out.count == out.members.size()) { out.status = Status::Truncated; return false; }
    out.members[out.count++] = {primitive, element, id, parent, role, index};
    return true;
  };
  for (size_t cursor = 0; cursor < queued; ++cursor) {
    const auto node = queue[cursor];
    out.last_address = node.address;
    uint32_t id = 0, type = 0, table = 0, parent = 0, child = 0, sibling = 0;
    if (!read.U32(node.address, 0, table) || !read.U32(node.address, 28, type) ||
        !read.U32(node.address, 40, id) || !read.U32(node.address, 96, parent) ||
        !read.U32(node.address, 108, child) || !read.U32(node.address, 120, sibling)) {
      out.status = read.status; return out;
    }
    out.last_id = id; out.last_type = type; out.last_vtable = table;
    if (!id || id == 0xdeadbeef || parent != node.parent || (cursor == 0 && id != root_id) ||
        Seen(ids, cursor, id)) { out.status = Status::Malformed; return out; }
    ids[cursor] = id;
    uint32_t current_registry = 0, resolved = 0;
    out.status = Lookup(read, id, current_registry, resolved);
    if (out.status != Status::Complete) return out;
    if (current_registry != registry || resolved != node.address) {
      out.status = Status::Malformed; return out;
    }
    ++out.elements;
    if (type == 0xb12b510a && table == 0x8201d03c) {
      uint32_t wrapper = 0, primitive = 0;
      if (!read.U32(node.address, 456, wrapper)) { out.status = read.status; return out; }
      if (!vtable(wrapper, 0x82016f30)) return out;
      if (!read.U32(wrapper, 28, primitive)) { out.status = read.status; return out; }
      if (!vtable(primitive, 0x8201b038) ||
          !append(primitive, node.address, id, parent, PrimitiveRole::Sprite, 0)) return out;
    } else if (type == 0x5200dfb6 && table == 0x8201d0b0) {
      uint32_t count = 0;
      if (!read.U32(node.address, 468, count)) { out.status = read.status; return out; }
      if (count > 32) { out.status = Status::Malformed; return out; }
      // Release leaves primary-array storage stale. Zero count is conclusive
      // before touching either array or the shadow-enable field.
      if (count != 0) {
        uint8_t shadow = 0;
        if (!read.Bytes(node.address, 476, &shadow, 1)) { out.status = read.status; return out; }
        for (uint32_t role = 0; role < (shadow ? 2u : 1u); ++role) {
          uint32_t array = 0;
          if (!read.U32(node.address, 460 + role * 4, array)) { out.status = read.status; return out; }
          if (!array) { out.status = Status::Malformed; return out; }
          for (uint32_t index = 0; index < count; ++index) {
            uint32_t backend = 0, primitive = 0;
            if (!read.U32(array, uint64_t(index) * 4, backend)) { out.status = read.status; return out; }
            if (!vtable(backend, 0x82016384)) return out;
            if (!read.U32(backend, 76, primitive)) { out.status = read.status; return out; }
            if (!vtable(primitive, 0x820172b0) ||
                !append(primitive, node.address, id, parent,
                        role ? PrimitiveRole::TextShadow : PrimitiveRole::TextPrimary, index)) return out;
          }
        }
      }
    } else if (!((type == 0xa13adbb7 && table == 0x8201d134) ||
                 (type == 0x5b9da842 && table == 0x8201cf04) ||
                 (type == 0x130ef802 && table == 0x8201ce24) ||
                 (type == 0xccded1e1 && table == 0x8201ce24) ||
                 // Text-block composite creates ordinary TextElement children;
                 // its +460/+464/+468 fields are NOT backend array/count data.
                 (type == 0x40d92263 && table == 0x8201d084))) {
      // No inference that an unknown subtype is merely an empty container.
      out.status = Status::Partial; return out;
    }
    if (!enqueue(child, node.address)) return out;
    // A selected scope root must itself be a tree root, never a sibling slice.
    if (cursor == 0 && sibling) { out.status = Status::Malformed; return out; }
    if (cursor != 0 && !enqueue(sibling, parent)) return out;
  }
  out.status = Status::Complete;
  return out;
}

PrimitiveMatch MatchPrimitive(const MembershipScan& scan, uint32_t primitive) noexcept {
  PrimitiveMatch out;
  out.status = scan.status;
  if (scan.status != Status::Complete) return out;
  if (scan.count > scan.members.size()) { out.status = Status::Malformed; return out; }
  out.status = Status::Missing;
  if (!primitive) return out;
  for (size_t i = 0; i < scan.count; ++i) {
    if (scan.members[i].primitive != primitive) continue;
    if (out.status == Status::Complete) {
      out.member = {}; out.status = Status::Malformed; return out;
    }
    out.member = scan.members[i]; out.status = Status::Complete;
  }
  return out;
}

const char* StatusName(Status status) noexcept {
  switch (status) {
    case Status::Complete: return "complete";
    case Status::Missing: return "missing";
    case Status::Unavailable: return "unavailable";
    case Status::Unreadable: return "unreadable";
    case Status::Malformed: return "malformed";
    case Status::Overflow: return "overflow";
    case Status::Cycle: return "cycle";
    case Status::Truncated: return "truncated";
    case Status::NonFinite: return "nonfinite";
    case Status::NegativeDimension: return "negative_dimension";
    case Status::CallbackException: return "callback_exception";
    case Status::Partial: return "partial";
  }
  return "unknown";
}

}  // namespace thps8::retail_ui
