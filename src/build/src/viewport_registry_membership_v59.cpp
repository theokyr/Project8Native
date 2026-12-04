#include "viewport_registry_membership_v59.h"

#include <array>
#include <cassert>
#include <limits>

namespace thps8::viewport_registry_membership_v59 {
namespace {
struct Pair {
  std::uint32_t node = 0;
  std::uint32_t owner = 0;
  std::uint32_t relation_token = 0;
  bool relation_read_valid = false;
  bool relation_stable = false;
};
struct Snapshot {
  std::array<Pair, kCapacity> pairs{};
  std::size_t size = 0;
  std::uint32_t head = 0;
  std::uint32_t count = 0;
  ScanFault fault = ScanFault::None;
  bool valid = false;
};

bool Add(std::uint32_t base, std::uint32_t offset,
         std::uint32_t &out) noexcept {
  if (base > std::numeric_limits<std::uint32_t>::max() - offset)
    return false;
  out = base + offset;
  return true;
}
bool ReadU32(const CaptureOps &ops, std::uint32_t address,
             std::uint32_t &out) noexcept {
  std::uint8_t bytes[4]{};
  if (ops.read == nullptr ||
      !ops.read(ops.read_context, address, bytes, sizeof(bytes)))
    return false;
  out = (static_cast<std::uint32_t>(bytes[0]) << 24) |
        (static_cast<std::uint32_t>(bytes[1]) << 16) |
        (static_cast<std::uint32_t>(bytes[2]) << 8) | bytes[3];
  return true;
}
bool ReadTuple(const CaptureOps &ops, std::uint32_t base,
               viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
                   &out) noexcept {
  std::uint32_t address = 0;
  if (!Add(base, 0x0cu, address))
    return false;
  std::uint8_t bytes[12]{};
  if (ops.read == nullptr ||
      !ops.read(ops.read_context, address, bytes, sizeof(bytes)))
    return false;
  const auto word = [&bytes](std::size_t offset) noexcept {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) |
           bytes[offset + 3];
  };
  out = {.word_0c = word(0), .word_10 = word(4), .word_14 = word(8)};
  return true;
}
bool ContainsNode(const Snapshot &s, std::uint32_t value) noexcept {
  for (std::size_t i = 0; i < s.size; ++i)
    if (s.pairs[i].node == value)
      return true;
  return false;
}
bool ContainsOwner(const Snapshot &s, std::uint32_t value) noexcept {
  for (std::size_t i = 0; i < s.size; ++i)
    if (s.pairs[i].owner == value)
      return true;
  return false;
}
Snapshot Scan(const CaptureOps &ops) noexcept {
  Snapshot s;
  if (!ReadU32(ops, kRegistryGlobal, s.head) ||
      !ReadU32(ops, kRegistryCountGlobal, s.count)) {
    s.fault = ScanFault::Read;
    return s;
  }
  if (s.count > kCapacity) {
    s.fault = ScanFault::Capacity;
    return s;
  }
  if (s.head == 0) {
    s.fault = s.count == 0 ? ScanFault::None : ScanFault::Count;
    s.valid = s.fault == ScanFault::None;
    return s;
  }
  std::uint32_t next_address = 0, previous_address = 0;
  std::uint32_t current = 0, tail = 0;
  if (!Add(s.head, 0x20u, next_address) ||
      !Add(s.head, 0x24u, previous_address) ||
      !ReadU32(ops, next_address, current) ||
      !ReadU32(ops, previous_address, tail)) {
    s.fault = ScanFault::Read;
    return s;
  }
  if (current == 0 || tail == 0) {
    s.fault = ScanFault::Topology;
    return s;
  }
  std::uint32_t expected_previous = s.head;
  while (current != s.head) {
    if (current == 0) {
      s.fault = ScanFault::Topology;
      break;
    }
    if (s.size == kCapacity) {
      s.fault = ScanFault::Capacity;
      break;
    }
    if (ContainsNode(s, current)) {
      s.fault = ScanFault::Cycle;
      break;
    }
    std::uint32_t owner = 0, next = 0, previous = 0;
    if (!Add(current, 0x20u, next_address) ||
        !Add(current, 0x24u, previous_address) ||
        !ReadU32(ops, current, owner) || !ReadU32(ops, next_address, next) ||
        !ReadU32(ops, previous_address, previous)) {
      s.fault = ScanFault::Read;
      break;
    }
    if (owner == 0 || next == 0 || previous != expected_previous) {
      s.fault = ScanFault::Topology;
      break;
    }
    if (ContainsOwner(s, owner)) {
      s.fault = ScanFault::DuplicateOwner;
      break;
    }
    std::uint32_t relation_address = 0;
    Pair pair{.node = current, .owner = owner};
    if (Add(current, 0x0cu, relation_address))
      pair.relation_read_valid =
          ReadU32(ops, relation_address, pair.relation_token);
    s.pairs[s.size++] = pair;
    expected_previous = current;
    current = next;
  }
  if (s.fault == ScanFault::None && expected_previous != tail)
    s.fault = ScanFault::Topology;
  if (s.fault == ScanFault::None && s.size != s.count)
    s.fault = ScanFault::Count;
  s.valid = s.fault == ScanFault::None;
  return s;
}

bool Equal(const Snapshot &left, const Snapshot &right) noexcept {
  if (!left.valid || !right.valid || left.head != right.head ||
      left.count != right.count || left.size != right.size)
    return false;
  for (std::size_t i = 0; i < left.size; ++i)
    if (left.pairs[i].node != right.pairs[i].node ||
        left.pairs[i].owner != right.pairs[i].owner)
      return false;
  return true;
}

Snapshot StableScan(const CaptureOps &ops) noexcept {
  Snapshot first = Scan(ops);
  Snapshot second = Scan(ops);
  if (!first.valid)
    return first;
  if (!second.valid)
    return second;
  if (!Equal(first, second)) {
    first.valid = false;
    first.fault = ScanFault::Unstable;
    return first;
  }
  for (std::size_t i = 0; i < first.size; ++i) {
    first.pairs[i].relation_stable =
        first.pairs[i].relation_read_valid &&
        second.pairs[i].relation_read_valid &&
        first.pairs[i].relation_token == second.pairs[i].relation_token;
  }
  return first;
}
} // namespace

void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t descriptor,
                           std::uint64_t lr, std::uint64_t input_r4,
                           ProducerToken producer) noexcept {
  assert(ops.original != nullptr);
  Observation out{.caller = ClassifyCaller(lr),
                  .request = ClassifyRequest(input_r4)};
  Snapshot pre;
  if (out.request == RequestClass::Insert) {
    pre = StableScan(ops);
    out.pre_fault = pre.fault;
    out.pre_valid = pre.valid;
    out.pre_count = pre.count;
  }

  ops.original(ops.original_context, guest_context, base);
  out.original_returned = true;

  PrivateInsertion inserted{};
  if (out.request == RequestClass::Insert) {
    const Snapshot post = StableScan(ops);
    out.post_fault = post.fault;
    out.post_valid = post.valid;
    out.post_count = post.count;
    out.count_plus_one = pre.valid && post.valid && pre.count < UINT32_MAX &&
                         post.count == pre.count + 1;

    std::size_t new_count = 0;
    bool survivors = pre.valid && post.valid;
    bool relation_survivors = pre.valid && post.valid;
    std::size_t pre_index = 0;
    for (std::size_t i = 0; i < post.size && survivors; ++i) {
      const Pair pair = post.pairs[i];
      if (pre_index < pre.size &&
          pair.node == pre.pairs[pre_index].node &&
          pair.owner == pre.pairs[pre_index].owner) {
        const Pair &pre_pair = pre.pairs[pre_index];
        relation_survivors &= pre_pair.relation_read_valid &&
                              pre_pair.relation_stable &&
                              pre_pair.relation_token != 0 &&
                              pair.relation_read_valid &&
                              pair.relation_stable &&
                              pair.relation_token != 0 &&
                              pre_pair.relation_token == pair.relation_token;
        ++pre_index;
      } else {
        ++new_count;
        inserted = {.node = pair.node,
                    .owner = pair.owner,
                    .relation_token = pair.relation_token};
        out.relation_read_valid = pair.relation_read_valid;
        out.relation_nonzero = pair.relation_read_valid &&
                               pair.relation_token != 0;
        out.relation_stable = pair.relation_stable;
      }
    }
    survivors &= pre_index == pre.size;
    out.survivors_unchanged_ordered = survivors && new_count == 1;
    out.relation_survivors_unchanged_ordered =
        out.survivors_unchanged_ordered && relation_survivors;
    out.exactly_one_new_pair = out.survivors_unchanged_ordered &&
                               post.size == pre.size + 1;
    out.no_reuse = out.exactly_one_new_pair &&
                   !ContainsNode(pre, inserted.node) &&
                   !ContainsOwner(pre, inserted.owner);

    std::uint32_t descriptor_owner = 0;
    out.descriptor_read_valid = descriptor != 0 &&
                                ReadU32(ops, descriptor, descriptor_owner);
    out.descriptor_owner_matches = out.descriptor_read_valid &&
                                   descriptor_owner != 0 &&
                                   descriptor_owner == inserted.owner;
    out.usable = out.caller == CallerClass::Canonical && out.pre_valid &&
                 out.post_valid && out.count_plus_one &&
                 out.exactly_one_new_pair && out.no_reuse &&
                 out.descriptor_owner_matches;
    out.relation_usable = out.usable && out.relation_read_valid &&
                          out.relation_nonzero && out.relation_stable &&
                          out.relation_survivors_unchanged_ordered;

    if (out.usable) {
      using namespace viewport_registry_generation_tuple_v67;
      OpaqueDescriptorTuple descriptor_first{}, node_first{};
      OpaqueDescriptorTuple descriptor_second{}, node_second{};
      const bool descriptor_first_read =
          ReadTuple(ops, descriptor, descriptor_first);
      const bool node_first_read = ReadTuple(ops, inserted.node, node_first);
      const bool descriptor_second_read =
          ReadTuple(ops, descriptor, descriptor_second);
      const bool node_second_read = ReadTuple(ops, inserted.node, node_second);
      if (!descriptor_first_read || !descriptor_second_read) {
        inserted.tuple_status = ProducerTupleStatus::DescriptorReadFailed;
      } else if (!node_first_read || !node_second_read) {
        inserted.tuple_status = ProducerTupleStatus::NodeReadFailed;
      } else if (descriptor_first != descriptor_second ||
                 node_first != node_second) {
        inserted.tuple_status = ProducerTupleStatus::Unstable;
      } else if (descriptor_first != node_first) {
        inserted.tuple_status = ProducerTupleStatus::DescriptorMismatch;
      } else {
        inserted.descriptor_tuple = descriptor_first;
        inserted.tuple_status = ProducerTupleStatus::Complete;
      }
    }
  }
  if (ops.sink != nullptr)
    ops.sink(ops.sink_context, out, out.usable ? inserted : PrivateInsertion{},
             producer);
}

} // namespace thps8::viewport_registry_membership_v59
