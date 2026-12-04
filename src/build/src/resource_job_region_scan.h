#pragma once
#include <array>
#include <cstdint>

namespace thps::retirement_trace {
struct RegionUse {
  bool valid = true, used = false;
  std::uint32_t nodes = 0;
  bool closed = false;
  // Journal reasons: 1 range, 2 job limit, 3 job cycle, 4 read, 5 getter,
  // 6 node limit/cycle, 7 command type, 8 write, 9 object callback.
  // Addresses are copied facts.
  std::uint32_t failure = 0, address = 0, detail = 0;
};

// The worker calls A8F8 before both mesh visibility and AA00 dispatch. Keep
// this decoder independent of list validity: a new unknown command elsewhere
// must not let a known closed-owner draw dereference reused material storage.
// Read pointer values only; never inspect material/wrapper contents.
template<class Read>
RegionUse ScanCommandRegion(std::uint32_t packet, std::uint32_t begin,
                            std::uint32_t end, Read reader) noexcept {
  RegionUse result;
  auto fail = [&](std::uint32_t reason, std::uint32_t address,
                  std::uint32_t detail = 0) {
    result.valid = false; result.failure = reason;
    result.address = address; result.detail = detail;
    return result;
  };
  auto read = [&](std::uint32_t a, std::uint32_t& value) {
    if (reader(a, value)) return true;
    fail(4, a); return false;
  };
  if (!begin || begin >= end) return fail(1, begin, end);
  auto owned = [&](std::uint32_t p) { return p >= begin && p < end; };
  if (owned(packet)) { result.used = true; return result; }
  std::uint32_t type;
  if (!read(packet, type)) return result;
  type >>= 16;
  if (type == 1 || type == 4 || type == 512) {
    std::uint32_t draw, material;
    if (!read(packet + 12, draw)) return result;
    if (owned(draw)) { result.used = true; return result; }
    if (!read(draw + 20, material)) {
      return result;
    }
    if (material >= begin && material < end) {
      result.used = true;
    }
  } else if (type == 96) {
    // AA00 -> C360 -> object virtual+52. V1001's 39058 callback
    // uses the embedded descriptor at +1936; 36CD0 and virtual+24
    // (38DE8) both obtain its material at object+1964. This is not
    // the mesh packet+12/draw+20 layout. Unknown callbacks stay pinned.
    std::uint32_t object, transform;
    if (!read(packet + 16, object) || !read(packet + 8, transform))
      return result;
    bool used = owned(object) || owned(transform);
    if (!used) {
      std::uint32_t vt, render, visible;
      if (!read(object, vt) || !read(vt + 52, render) ||
          !read(vt + 24, visible)) return result;
      if (render != 0x82339058u || visible != 0x82338DE8u)
        return fail(9, vt + 52, render);
      // Material, vertex buffers and optional shader descriptor.
      for (auto offset : {1964u, 1952u, 1956u, 1972u}) {
        std::uint32_t resource;
        if (!read(object + offset, resource)) return result;
        used |= owned(resource);
      }
    }
    if (used) result.used = true;
  } else if (type != 0 && type != 8 && type != 256) {
    return fail(7, packet, type);
  }
  return result;
}

// Unclassified commands cannot certify independence while the owner is
// closed. The original predicate resumes unchanged after load completion.
template<class Read>
RegionUse ClosedCommandUse(bool closed, std::uint32_t packet,
    std::uint32_t begin, std::uint32_t end, Read read) noexcept {
  return closed ? ScanCommandRegion(packet, begin, end, read) : RegionUse{};
}
inline bool RejectClosedCommand(const RegionUse& use) noexcept {
  return !use.valid || use.used;
}

// Read the completed, Main-owned list at C8B4, before releasing its retail
// publication lock. V989/V990 establish the getter, nine pass groups, list
// node and mesh-command fields. This bounded probe covers material pointers
// of mesh commands (1/4/512) and the V1001 type-96 callback; it is not a
// general resource graph decoder.
template<class Read, class Hit>
RegionUse VisitMaterialRegion(std::uint32_t head, std::uint32_t begin,
                              std::uint32_t end, Read reader, Hit hit) noexcept {
  RegionUse result;
  auto fail = [&](std::uint32_t reason, std::uint32_t address,
                  std::uint32_t detail = 0) {
    result.valid = false; result.failure = reason;
    result.address = address; result.detail = detail;
    return result;
  };
  auto read = [&](std::uint32_t a, std::uint32_t& value) {
    if (reader(a, value)) return true;
    fail(4, a);
    return false;
  };
  if (!begin || begin >= end) return fail(1, begin, end);
  std::array<std::uint32_t, 32> jobs{};
  std::uint32_t count = 0;
  while (head) {
    if (count == jobs.size()) return fail(2, head, count);
    for (std::uint32_t i = 0; i < count; ++i)
      if (jobs[i] == head) return fail(3, head);
    jobs[count++] = head;
    std::uint32_t vt, getter, object, array;
    if (!read(head, vt) || !read(vt + 40, getter)) return result;
    if (getter != 0x8222E630u) return fail(5, vt + 40, getter);
    if (!read(head + 48, object) || !read(object + 12, array)) return result;
    for (std::uint32_t group = 0; group < 9; ++group) {
      const auto pass = array + group * 96;
      std::uint32_t enabled, node;
      if (!read(pass + 92, enabled)) return result;
      if (!(enabled >> 24)) continue;
      if (!read(pass + 36, node)) return result;
      std::uint32_t nodes = 0;
      while (node) {
        if (++nodes > 8192) return fail(6, node, nodes);
        ++result.nodes;
        std::uint32_t packet;
        if (!read(node + 12, packet)) {
          return result;
        }
        const auto use = ScanCommandRegion(packet, begin, end, reader);
        if (!use.valid) return fail(use.failure, use.address, use.detail);
        if (use.used) { result.used = true; hit(packet); }
        if (!read(node + 4, node)) return result;
      }
    }
    if (!read(head + 4, head)) return result;
  }
  return result;
}
template<class Read>
RegionUse ScanMaterialRegion(std::uint32_t head, std::uint32_t begin,
                             std::uint32_t end, Read read) noexcept {
  return VisitMaterialRegion(head, begin, end, read, [](std::uint32_t) {});
}

template<class Read, class Write>
RegionUse ClassifyMaterialRegion(std::uint32_t head, std::uint32_t begin,
    std::uint32_t end, bool closing, Read read, Write write) noexcept {
  auto use = ScanMaterialRegion(head, begin, end, read);
  if (closing && use.valid && use.used) {
    bool writes_valid = true;
    std::uint32_t failed_write = 0;
    auto closed = VisitMaterialRegion(head, begin, end, read,
        [&](std::uint32_t packet) {
          std::uint32_t word;
          // A command stored inside the owner allocation cannot be mutated:
          // reload may already be replacing those bytes. The worker predicate
          // can reject it without touching its contents instead.
          if ((packet >= begin && packet < end) ||
              !read(packet, word) || !write(packet, word & 0xFFFFu)) {
            writes_valid = false;
            failed_write = packet;
          }
        });
    use.valid = closed.valid && writes_valid;
    use.used = !use.valid;
    use.closed = use.valid;
    use.failure = writes_valid ? closed.failure : 8;
    use.address = writes_valid ? closed.address : failed_write;
    use.detail = closed.detail;
  }
  return use;
}
}  // namespace thps::retirement_trace
