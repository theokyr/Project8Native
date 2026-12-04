#include "camera_collector_capture.h"

#include <array>
#include <limits>

namespace thps8::camera_collector {
namespace {

namespace v67 = viewport_registry_generation_tuple_v67;

struct NodeSnapshot {
  std::uint32_t node = 0;
  std::uint32_t object = 0;
  std::uint32_t relation_token = 0;
  bool relation_read_valid = false;
  v67::OpaqueDescriptorTuple descriptor_tuple{};
  bool tuple_read_valid = false;
};

struct ScanSnapshot {
  std::array<NodeSnapshot, kMaxRegistryNodes> nodes{};
  std::size_t size = 0;
  std::uint32_t declared_count = 0;
  ScanFault fault = ScanFault::None;
  std::uint32_t read_faults = 0;
  std::uint32_t topology_faults = 0;
  std::uint32_t count_faults = 0;
  std::uint32_t cycle_faults = 0;
  std::uint32_t duplicate_faults = 0;
  std::uint32_t capacity_faults = 0;
  bool valid = false;
};

enum class NestedStage : std::uint8_t {
  None,
  ClearReturned,
  TeardownReturned,
  AllocatorReturned
};

struct NestedState {
  NestedStage stage = NestedStage::None;
  bool teardown_in_flight = false;
  bool derived_destructor_in_flight = false;
  bool derived_destructor_bracket_valid = false;
  bool derived_destructor_returned = false;
  bool destructor_in_flight = false;
  bool destructor_bracket_valid = false;
  bool destructor_returned = false;
  bool destructor_clear_in_flight = false;
  bool teardown_clear_returned = false;
  std::uint32_t deleting_flags = 0;
  bool object_free_in_flight = false;
  bool object_free_returned = false;
  ObjectFreeStatus object_free_status = ObjectFreeStatus::NotObserved;
  bool wrong_owner = false;
  bool wrong_node = false;
  bool wrong_pool = false;
  bool wrong_order = false;
  bool duplicate = false;
  RelationStatus relation_status = RelationStatus::NotObserved;
  v67::CollectorTupleStatus tuple_status =
      v67::CollectorTupleStatus::NotObserved;
};

struct SweepScope {
  const CaptureOps *ops = nullptr;
  ScanSnapshot pre{};
  std::array<NestedState, kMaxRegistryNodes> nested{};
  std::uint32_t pool = 0;
  bool pool_valid = false;
  bool accepted = false;
  std::size_t active_teardown = kMaxRegistryNodes;
  std::uint32_t order_faults = 0;
  std::uint32_t underflow_at_begin = 0;
};

thread_local std::array<SweepScope *, kMaxSweepDepth> g_scopes{};
thread_local std::size_t g_depth = 0;
thread_local SweepScope *g_rejected_scope = nullptr;
thread_local CaptureCounters g_counters{};

bool Add(std::uint32_t base, std::uint32_t offset,
         std::uint32_t &address) noexcept {
  if (base > std::numeric_limits<std::uint32_t>::max() - offset)
    return false;
  address = base + offset;
  return true;
}

bool ReadBytes(const CaptureOps &ops, std::uint32_t address, void *out,
               std::size_t size) noexcept {
  return ops.read != nullptr && ops.read(ops.read_context, address, out, size);
}

bool ReadU32(const CaptureOps &ops, std::uint32_t address,
             std::uint32_t &value) noexcept {
  std::uint8_t bytes[4]{};
  if (!ReadBytes(ops, address, bytes, sizeof(bytes)))
    return false;
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}

bool ReadTuple(const CaptureOps &ops, std::uint32_t address,
               v67::OpaqueDescriptorTuple &tuple) noexcept {
  std::uint8_t bytes[12]{};
  if (!ReadBytes(ops, address, bytes, sizeof(bytes)))
    return false;
  const auto word = [&bytes](std::size_t offset) noexcept {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) |
           static_cast<std::uint32_t>(bytes[offset + 3]);
  };
  tuple = {.word_0c = word(0), .word_10 = word(4), .word_14 = word(8)};
  return true;
}

void SetFault(ScanSnapshot &scan, ScanFault fault) noexcept {
  if (scan.fault == ScanFault::None)
    scan.fault = fault;
  switch (fault) {
  case ScanFault::Read:
    ++scan.read_faults;
    break;
  case ScanFault::Topology:
    ++scan.topology_faults;
    break;
  case ScanFault::Count:
    ++scan.count_faults;
    break;
  case ScanFault::Cycle:
    ++scan.cycle_faults;
    break;
  case ScanFault::DuplicateObject:
    ++scan.duplicate_faults;
    break;
  case ScanFault::Capacity:
    ++scan.capacity_faults;
    break;
  case ScanFault::None:
    break;
  }
}

bool ContainsNode(const ScanSnapshot &scan, std::uint32_t node,
                  std::size_t *index = nullptr) noexcept {
  for (std::size_t i = 0; i < scan.size; ++i) {
    if (scan.nodes[i].node == node) {
      if (index != nullptr)
        *index = i;
      return true;
    }
  }
  return false;
}

bool FindObject(const ScanSnapshot &scan, std::uint32_t object,
                std::size_t &index) noexcept {
  for (std::size_t i = 0; i < scan.size; ++i) {
    if (scan.nodes[i].object == object) {
      index = i;
      return true;
    }
  }
  return false;
}

ScanSnapshot Scan(const CaptureOps &ops, bool capture_tuple) noexcept {
  ScanSnapshot scan{};
  std::uint32_t head = 0;
  if (!ReadU32(ops, kRegistryGlobal, head) ||
      !ReadU32(ops, kRegistryCountGlobal, scan.declared_count)) {
    SetFault(scan, ScanFault::Read);
    return scan;
  }

  if (head == 0) {
    if (scan.declared_count != 0)
      SetFault(scan, ScanFault::Count);
    scan.valid = scan.fault == ScanFault::None;
    return scan;
  }

  std::uint32_t head_next_address = 0;
  std::uint32_t head_prev_address = 0;
  std::uint32_t current = 0;
  std::uint32_t tail = 0;
  if (!Add(head, 0x20u, head_next_address) ||
      !Add(head, 0x24u, head_prev_address) ||
      !ReadU32(ops, head_next_address, current) ||
      !ReadU32(ops, head_prev_address, tail)) {
    SetFault(scan, ScanFault::Read);
    return scan;
  }
  if (current == 0 || tail == 0) {
    SetFault(scan, ScanFault::Topology);
    return scan;
  }

  std::uint32_t expected_previous = head;
  while (current != head) {
    if (current == 0) {
      SetFault(scan, ScanFault::Topology);
      break;
    }
    if (scan.size == kMaxRegistryNodes) {
      SetFault(scan, ScanFault::Capacity);
      break;
    }
    if (ContainsNode(scan, current)) {
      SetFault(scan, ScanFault::Cycle);
      break;
    }

    std::uint32_t object = 0;
    std::uint32_t relation_address = 0;
    std::uint32_t relation_token = 0;
    bool relation_read_valid = false;
    v67::OpaqueDescriptorTuple descriptor_tuple{};
    bool tuple_read_valid = false;
    std::uint32_t next_address = 0;
    std::uint32_t previous_address = 0;
    std::uint32_t next = 0;
    std::uint32_t previous = 0;
    if (!Add(current, 0x0Cu, relation_address) ||
        !Add(current, 0x20u, next_address) ||
        !Add(current, 0x24u, previous_address) ||
        !ReadU32(ops, current, object) || !ReadU32(ops, next_address, next) ||
        !ReadU32(ops, previous_address, previous)) {
      SetFault(scan, ScanFault::Read);
      break;
    }
    if (object == 0 || next == 0 || previous != expected_previous) {
      SetFault(scan, ScanFault::Topology);
      break;
    }
    std::size_t ignored = 0;
    if (FindObject(scan, object, ignored)) {
      SetFault(scan, ScanFault::DuplicateObject);
      break;
    }

    // V62 relation evidence is deliberately orthogonal to the registry scan
    // validity used by V59. A failed optional relation read remains private
    // diagnostic state and cannot poison legacy removal completeness.
    relation_read_valid = ReadU32(ops, relation_address, relation_token);
    if (capture_tuple)
      tuple_read_valid = ReadTuple(ops, relation_address, descriptor_tuple);

    scan.nodes[scan.size++] = {.node = current,
                               .object = object,
                               .relation_token = relation_token,
                               .relation_read_valid = relation_read_valid,
                               .descriptor_tuple = descriptor_tuple,
                               .tuple_read_valid = tuple_read_valid};
    expected_previous = current;
    current = next;
  }

  if (scan.fault == ScanFault::None) {
    if (expected_previous != tail)
      SetFault(scan, ScanFault::Topology);
    if (scan.size != scan.declared_count)
      SetFault(scan, ScanFault::Count);
  }
  scan.valid = scan.fault == ScanFault::None;
  return scan;
}

void AddScanCounts(SweepObservation &out, const ScanSnapshot &scan) noexcept {
  out.read_faults += scan.read_faults;
  out.topology_faults += scan.topology_faults;
  out.count_faults += scan.count_faults;
  out.cycle_faults += scan.cycle_faults;
  out.duplicate_faults += scan.duplicate_faults;
  out.capacity_faults += scan.capacity_faults;
}

void AddGlobalCounts(const SweepObservation &out) noexcept {
  ++g_counters.sweeps;
  g_counters.removal_envelopes += out.envelope_count;
  g_counters.removal_loss += out.removal_loss;
  g_counters.sweep_loss += out.sweep_loss;
  g_counters.read_faults += out.read_faults;
  g_counters.topology_faults += out.topology_faults;
  g_counters.count_faults += out.count_faults;
  g_counters.cycle_faults += out.cycle_faults;
  g_counters.duplicate_faults += out.duplicate_faults;
  g_counters.capacity_faults += out.capacity_faults;
  g_counters.order_faults += out.order_faults;
  g_counters.overflow_faults += out.overflow_faults;
}

SweepScope *CurrentScope() noexcept {
  if (g_rejected_scope != nullptr)
    return g_rejected_scope;
  return g_depth == 0 ? nullptr : g_scopes[g_depth - 1];
}

void OrderFault(SweepScope &scope, std::size_t index,
                bool duplicate = false) noexcept {
  ++scope.order_faults;
  if (index < scope.pre.size) {
    scope.nested[index].wrong_order |= !duplicate;
    scope.nested[index].duplicate |= duplicate;
  }
}

RemovalStatus StatusFor(const NestedState &nested) noexcept {
  if (nested.wrong_owner)
    return RemovalStatus::WrongOwner;
  if (nested.wrong_node)
    return RemovalStatus::WrongNode;
  if (nested.wrong_pool)
    return RemovalStatus::WrongPool;
  if (nested.duplicate)
    return RemovalStatus::DuplicateNestedCall;
  if (nested.stage == NestedStage::None)
    return nested.wrong_order ? RemovalStatus::WrongOrder
                              : RemovalStatus::MissingClear;
  if (nested.stage == NestedStage::ClearReturned)
    return nested.wrong_order ? RemovalStatus::WrongOrder
                              : RemovalStatus::MissingTeardown;
  if (!nested.derived_destructor_returned || !nested.destructor_returned ||
      !nested.teardown_clear_returned)
    return RemovalStatus::MissingTeardownClear;
  if (nested.stage == NestedStage::TeardownReturned)
    return nested.wrong_order ? RemovalStatus::WrongOrder
                              : RemovalStatus::MissingAllocator;
  if (nested.wrong_order)
    return RemovalStatus::WrongOrder;
  return RemovalStatus::Complete;
}

} // namespace

void NoteCollectorClear(std::uint32_t owner, std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
    return;
  }
  std::size_t index = 0;
  if (!FindObject(scope->pre, owner, index)) {
    ++scope->order_faults;
    return;
  }
  if (lr != kCollectorClearLr) {
    OrderFault(*scope, index);
    return;
  }
  auto &nested = scope->nested[index];
  if (nested.stage != NestedStage::None) {
    OrderFault(*scope, index, true);
    return;
  }
  nested.stage = NestedStage::ClearReturned;
}

bool IsCollectorDestructorClear(std::uint32_t owner,
                                std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  if (scope == nullptr)
    return false;
  if (!scope->accepted || scope->active_teardown >= scope->pre.size)
    return false;
  const auto index = scope->active_teardown;
  auto &nested = scope->nested[index];
  if (!nested.derived_destructor_in_flight ||
      !nested.derived_destructor_bracket_valid ||
      !nested.destructor_in_flight || !nested.destructor_bracket_valid) {
    // An exact-looking inner RoleC without the outer destructor bracket is not
    // collector-only. Keep it lifecycle-visible and dirty the live candidate.
    if ((nested.stage == NestedStage::ClearReturned ||
         nested.stage == NestedStage::TeardownReturned) &&
        lr == kCollectorDestructorClearLr)
      OrderFault(*scope, index, nested.destructor_returned);
    return false;
  }
  if (scope->pre.nodes[index].object != owner) {
    nested.destructor_bracket_valid = false;
    nested.wrong_owner = true;
    ++scope->order_faults;
    return false;
  }
  if (lr != kCollectorDestructorClearLr) {
    nested.destructor_bracket_valid = false;
    OrderFault(*scope, index);
    return false;
  }
  if (nested.destructor_clear_in_flight || nested.teardown_clear_returned) {
    // A repeated exact RoleC must remain visible to lifecycle capture while
    // also making this collector candidate explicitly non-authoritative.
    OrderFault(*scope, index, true);
    nested.destructor_bracket_valid = false;
    return false;
  }
  nested.destructor_clear_in_flight = true;
  return true;
}

void NoteCollectorDestructorClear(std::uint32_t owner,
                                  std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
    return;
  }
  if (!scope->accepted || lr != kCollectorDestructorClearLr ||
      scope->active_teardown >= scope->pre.size ||
      scope->pre.nodes[scope->active_teardown].object != owner) {
    ++scope->order_faults;
    return;
  }
  auto &nested = scope->nested[scope->active_teardown];
  if (!nested.derived_destructor_in_flight ||
      !nested.derived_destructor_bracket_valid ||
      !nested.destructor_in_flight || !nested.destructor_bracket_valid ||
      !nested.destructor_clear_in_flight || nested.teardown_clear_returned ||
      nested.teardown_in_flight ||
      nested.stage != NestedStage::TeardownReturned) {
    OrderFault(*scope, scope->active_teardown, true);
    return;
  }
  nested.destructor_clear_in_flight = false;
  nested.teardown_clear_returned = true;
}

void CaptureTeardown(const CaptureOps &ops, void *guest_context,
                     std::uint8_t *base, std::uint32_t owner,
                     std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  std::size_t index = kMaxRegistryNodes;
  bool accepted = false;
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
  } else if (lr != kCollectorTeardownLr &&
             FindObject(scope->pre, owner, index)) {
    OrderFault(*scope, index);
  } else if (!FindObject(scope->pre, owner, index)) {
    ++scope->order_faults;
    std::size_t pending = kMaxRegistryNodes;
    for (std::size_t i = 0; i < scope->pre.size; ++i) {
      if (scope->nested[i].stage == NestedStage::ClearReturned) {
        if (pending != kMaxRegistryNodes) {
          pending = kMaxRegistryNodes;
          break;
        }
        pending = i;
      }
    }
    if (pending != kMaxRegistryNodes)
      scope->nested[pending].wrong_owner = true;
  } else {
    auto &nested = scope->nested[index];
    if (scope->accepted && nested.stage == NestedStage::ClearReturned &&
        scope->active_teardown == kMaxRegistryNodes) {
      accepted = true;
      scope->active_teardown = index;
      nested.teardown_in_flight = true;

      // This is the final safe bracket while the exact pre-scan node/owner is
      // still live. Never inspect the node after the retail teardown returns.
      std::uint32_t relation_address = 0;
      std::uint32_t relation_token = 0;
      v67::OpaqueDescriptorTuple descriptor_tuple{};
      const auto &pre_node = scope->pre.nodes[index];
      const bool relation_address_valid =
          Add(pre_node.node, 0x0Cu, relation_address);
      const bool teardown_read_valid =
          relation_address_valid &&
          ReadU32(ops, relation_address, relation_token);
      const bool teardown_tuple_read_valid =
          relation_address_valid &&
          ReadTuple(ops, relation_address, descriptor_tuple);
      if (!pre_node.relation_read_valid) {
        nested.relation_status = RelationStatus::PreReadFailed;
      } else if (!teardown_read_valid) {
        nested.relation_status = RelationStatus::TeardownReadFailed;
      } else if (pre_node.relation_token == 0 || relation_token == 0) {
        nested.relation_status = RelationStatus::Zero;
      } else if (pre_node.relation_token != relation_token) {
        nested.relation_status = RelationStatus::Changed;
      } else {
        nested.relation_status = RelationStatus::Complete;
      }
      if (!pre_node.tuple_read_valid) {
        nested.tuple_status = v67::CollectorTupleStatus::PreReadFailed;
      } else if (!teardown_tuple_read_valid) {
        nested.tuple_status = v67::CollectorTupleStatus::TeardownReadFailed;
      } else if (!(pre_node.descriptor_tuple == descriptor_tuple)) {
        nested.tuple_status = v67::CollectorTupleStatus::Changed;
      } else {
        nested.tuple_status = v67::CollectorTupleStatus::Complete;
      }
    } else {
      OrderFault(*scope, index, nested.stage >= NestedStage::TeardownReturned);
    }
  }
  ops.original(ops.original_context, guest_context, base);
  if (accepted && scope != nullptr) {
    auto &nested = scope->nested[index];
    nested.teardown_in_flight = false;
    nested.stage = NestedStage::TeardownReturned;
  }
}

void CaptureDerivedDestructor(const CaptureOps &ops, void *guest_context,
                              std::uint8_t *base, std::uint32_t owner,
                              std::uint32_t saved_deleting_flags,
                              std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  std::size_t index = kMaxRegistryNodes;
  bool accepted = false;
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
  } else if (scope->active_teardown >= scope->pre.size) {
    ++scope->order_faults;
  } else {
    index = scope->active_teardown;
    auto &nested = scope->nested[index];
    if (!scope->accepted || lr != kCollectorDerivedDestructorLr ||
        scope->pre.nodes[index].object != owner || nested.teardown_in_flight ||
        nested.stage != NestedStage::TeardownReturned) {
      if (scope->pre.nodes[index].object != owner)
        nested.wrong_owner = true;
      OrderFault(*scope, index,
                 nested.derived_destructor_in_flight ||
                     nested.derived_destructor_returned);
    } else if (nested.derived_destructor_in_flight ||
               nested.derived_destructor_returned) {
      OrderFault(*scope, index, true);
      nested.derived_destructor_bracket_valid = false;
    } else {
      nested.derived_destructor_in_flight = true;
      nested.derived_destructor_bracket_valid = true;
      nested.deleting_flags = saved_deleting_flags;
      accepted = true;
    }
  }

  ops.original(ops.original_context, guest_context, base);

  if (accepted && scope != nullptr) {
    auto &nested = scope->nested[index];
    nested.derived_destructor_in_flight = false;
    nested.derived_destructor_returned = true;
    if (nested.object_free_in_flight) {
      nested.object_free_in_flight = false;
      if (nested.object_free_status == ObjectFreeStatus::NotObserved)
        nested.object_free_status = ObjectFreeStatus::WrongOrder;
    }
    if ((nested.deleting_flags & 1u) == 0) {
      if (nested.object_free_status == ObjectFreeStatus::NotObserved)
        nested.object_free_status = ObjectFreeStatus::DeleteNotRequested;
    } else if (nested.object_free_status == ObjectFreeStatus::NotObserved) {
      nested.object_free_status = ObjectFreeStatus::Missing;
    }
    if (nested.destructor_in_flight) {
      nested.destructor_in_flight = false;
      nested.destructor_bracket_valid = false;
      OrderFault(*scope, index, true);
    }
    nested.derived_destructor_bracket_valid = false;
  }
}

void CaptureObjectFree(const CaptureOps &ops, void *guest_context,
                       std::uint8_t *base, std::uint32_t pool,
                       std::uint32_t owner, std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  NestedState *nested = nullptr;
  bool accepted = false;
  if (scope != nullptr && scope->accepted &&
      scope->active_teardown < scope->pre.size) {
    const auto index = scope->active_teardown;
    nested = &scope->nested[index];
    auto reject = [&](ObjectFreeStatus status) noexcept {
      if (nested->object_free_status == ObjectFreeStatus::NotObserved ||
          nested->object_free_status == ObjectFreeStatus::Complete)
        nested->object_free_status = status;
    };
    if (nested->object_free_in_flight) {
      reject(ObjectFreeStatus::NestedCall);
    } else if (nested->object_free_returned) {
      reject(ObjectFreeStatus::DuplicateCall);
    } else if (lr != kCollectorObjectFreeLr) {
      reject(ObjectFreeStatus::WrongCaller);
    } else if (!nested->derived_destructor_in_flight ||
               !nested->derived_destructor_bracket_valid ||
               !nested->destructor_returned || nested->destructor_in_flight ||
               nested->stage != NestedStage::TeardownReturned) {
      reject(ObjectFreeStatus::WrongOrder);
    } else if ((nested->deleting_flags & 1u) == 0) {
      reject(ObjectFreeStatus::DeleteNotRequested);
    } else if (scope->pre.nodes[index].object != owner) {
      reject(ObjectFreeStatus::WrongOwner);
    } else if (!scope->pool_valid || scope->pool == 0 || pool != scope->pool) {
      reject(ObjectFreeStatus::WrongPool);
    } else {
      nested->object_free_in_flight = true;
      accepted = true;
    }
  }

  ops.original(ops.original_context, guest_context, base);

  if (accepted && nested != nullptr) {
    nested->object_free_in_flight = false;
    nested->object_free_returned = true;
    if (nested->object_free_status == ObjectFreeStatus::NotObserved)
      nested->object_free_status = ObjectFreeStatus::Complete;
  }
}

void CaptureDestructor(const CaptureOps &ops, void *guest_context,
                       std::uint8_t *base, std::uint32_t owner,
                       std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  std::size_t index = kMaxRegistryNodes;
  bool accepted = false;
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
  } else if (scope->active_teardown >= scope->pre.size) {
    ++scope->order_faults;
  } else {
    index = scope->active_teardown;
    auto &nested = scope->nested[index];
    if (!scope->accepted || lr != kCollectorDestructorLr ||
        scope->pre.nodes[index].object != owner ||
        !nested.derived_destructor_in_flight ||
        !nested.derived_destructor_bracket_valid ||
        nested.stage != NestedStage::TeardownReturned) {
      if (scope->pre.nodes[index].object != owner)
        nested.wrong_owner = true;
      OrderFault(*scope, index,
                 nested.destructor_in_flight || nested.destructor_returned);
    } else if (nested.destructor_in_flight || nested.destructor_returned) {
      OrderFault(*scope, index, true);
      nested.destructor_bracket_valid = false;
    } else {
      nested.destructor_in_flight = true;
      nested.destructor_bracket_valid = true;
      accepted = true;
    }
  }

  ops.original(ops.original_context, guest_context, base);

  if (accepted && scope != nullptr) {
    auto &nested = scope->nested[index];
    nested.destructor_in_flight = false;
    nested.destructor_returned = true;
    if (nested.destructor_clear_in_flight) {
      nested.destructor_clear_in_flight = false;
      OrderFault(*scope, index, true);
    }
    nested.destructor_bracket_valid = false;
  }
}

void CaptureAllocator(const CaptureOps &ops, void *guest_context,
                      std::uint8_t *base, std::uint32_t pool,
                      std::uint32_t node, std::uint32_t lr) noexcept {
  SweepScope *scope = CurrentScope();
  std::size_t index = kMaxRegistryNodes;
  bool accepted = false;
  bool consume = false;
  if (scope == nullptr) {
    ++g_counters.underflow_faults;
  } else if (scope->active_teardown == kMaxRegistryNodes) {
    ++scope->order_faults;
    std::size_t pending = kMaxRegistryNodes;
    for (std::size_t i = 0; i < scope->pre.size; ++i) {
      if (scope->nested[i].stage == NestedStage::ClearReturned) {
        if (pending != kMaxRegistryNodes) {
          pending = kMaxRegistryNodes;
          break;
        }
        pending = i;
      }
    }
    if (pending != kMaxRegistryNodes)
      scope->nested[pending].wrong_order = true;
  } else {
    index = scope->active_teardown;
    auto &nested = scope->nested[index];
    consume = lr == kCollectorAllocatorLr &&
              nested.stage == NestedStage::TeardownReturned;
    if (lr != kCollectorAllocatorLr ||
        nested.stage != NestedStage::TeardownReturned) {
      OrderFault(*scope, index, nested.stage == NestedStage::AllocatorReturned);
    } else if (node != scope->pre.nodes[index].node) {
      nested.wrong_node = true;
      ++scope->order_faults;
    } else if (!scope->pool_valid || pool != scope->pool) {
      nested.wrong_pool = true;
      ++scope->order_faults;
    } else {
      accepted = true;
    }
  }
  ops.original(ops.original_context, guest_context, base);
  if (consume && scope != nullptr) {
    if (accepted)
      scope->nested[index].stage = NestedStage::AllocatorReturned;
    scope->active_teardown = kMaxRegistryNodes;
  }
}

void CaptureSweep(const CaptureOps &ops, void *guest_context,
                  std::uint8_t *base, CallerRole caller,
                  std::uintptr_t producer) noexcept {
  SweepObservation out{.caller = caller};
  std::array<PrivateRemovalEnvelope, kMaxRemovals> envelopes{};
  std::size_t envelope_count = 0;
  out.caller_known = caller != CallerRole::Unknown;

  SweepScope scope{.ops = &ops};
  scope.underflow_at_begin =
      static_cast<std::uint32_t>(g_counters.underflow_faults);
  scope.pool_valid = ReadU32(ops, kAllocatorPoolGlobal, scope.pool);
  out.pool_read_valid = scope.pool_valid;
  if (!scope.pool_valid)
    ++out.read_faults;
  scope.pre = Scan(ops, true);
  out.pre_fault = scope.pre.fault;
  out.pre_scan_valid = scope.pre.valid;
  out.pre_count = scope.pre.declared_count;
  out.observed_pre_nodes = static_cast<std::uint32_t>(scope.pre.size);
  AddScanCounts(out, scope.pre);

  bool pushed = false;
  SweepScope *prior_rejected_scope = g_rejected_scope;
  if (g_depth < g_scopes.size()) {
    scope.accepted = true;
    g_scopes[g_depth++] = &scope;
    pushed = true;
  } else {
    ++out.overflow_faults;
    g_rejected_scope = &scope;
  }

  ops.original(ops.original_context, guest_context, base);
  out.original_returned = true;

  if (pushed) {
    g_scopes[--g_depth] = nullptr;
  } else {
    g_rejected_scope = prior_rejected_scope;
  }
  const ScanSnapshot post = Scan(ops, false);
  out.post_fault = post.fault;
  out.post_scan_valid = post.valid;
  out.post_count = post.declared_count;
  out.observed_post_nodes = static_cast<std::uint32_t>(post.size);
  AddScanCounts(out, post);
  out.order_faults = scope.order_faults;
  out.underflow_faults = static_cast<std::uint32_t>(
      g_counters.underflow_faults - scope.underflow_at_begin);

  const bool scans_valid = scope.pre.valid && post.valid;
  out.no_additions = scans_valid;
  out.no_reuse = scans_valid;
  out.survivor_order_preserved = scans_valid;
  std::size_t prior_pre_index = 0;
  bool have_prior_pre_index = false;
  for (std::size_t i = 0; scans_valid && i < post.size; ++i) {
    std::size_t object_index = 0;
    std::size_t node_index = 0;
    const bool object_known =
        FindObject(scope.pre, post.nodes[i].object, object_index);
    const bool node_known =
        ContainsNode(scope.pre, post.nodes[i].node, &node_index);
    if (!object_known || !node_known)
      out.no_additions = false;
    if ((object_known &&
         scope.pre.nodes[object_index].node != post.nodes[i].node) ||
        (node_known &&
         scope.pre.nodes[node_index].object != post.nodes[i].object))
      out.no_reuse = false;
    if (object_known && node_known) {
      if (have_prior_pre_index && object_index <= prior_pre_index)
        out.survivor_order_preserved = false;
      prior_pre_index = object_index;
      have_prior_pre_index = true;
    }
  }

  out.no_unexpected_removals = scans_valid;
  out.all_removal_candidates_complete = scans_valid;
  std::uint32_t removed = 0;
  for (std::size_t i = 0; scope.pre.valid && i < scope.pre.size; ++i) {
    const bool postcondition_known = post.valid;
    const bool absent =
        postcondition_known && !ContainsNode(post, scope.pre.nodes[i].node);
    const auto &nested = scope.nested[i];
    const bool removal_candidate =
        absent || nested.stage >= NestedStage::TeardownReturned ||
        nested.wrong_owner || nested.wrong_node || nested.wrong_pool ||
        nested.wrong_order || nested.duplicate;
    if (!removal_candidate)
      continue;
    ++out.removal_candidates;
    if (absent)
      ++removed;
    const auto status = StatusFor(nested);
    const bool nested_complete = status == RemovalStatus::Complete;
    const bool final_complete =
        nested_complete && postcondition_known && absent;
    if (!final_complete)
      out.all_removal_candidates_complete = false;
    if (absent && !final_complete)
      out.no_unexpected_removals = false;
    if (final_complete)
      ++out.completed_removals;

    RemovalObservation removal{
        .status = nested_complete && absent && scope.pre.valid && post.valid
                      ? RemovalStatus::Complete
                      : (nested_complete ? RemovalStatus::PostconditionFailed
                                         : status),
        .clear_returned = nested.stage >= NestedStage::ClearReturned,
        .teardown_clear_returned = nested.teardown_clear_returned,
        .teardown_returned = nested.stage >= NestedStage::TeardownReturned,
        .allocator_returned = nested.stage >= NestedStage::AllocatorReturned,
        .postcondition_known = postcondition_known,
        .node_absent_post = absent};
    if (envelope_count < envelopes.size()) {
      envelopes[envelope_count++] = {
          .observation = removal,
          .private_owner = scope.pre.nodes[i].object,
          .private_node = scope.pre.nodes[i].node,
          .relation_token = nested.relation_status == RelationStatus::Complete
                                ? scope.pre.nodes[i].relation_token
                                : 0,
          .relation_status = nested.relation_status,
          .descriptor_tuple =
              nested.tuple_status == v67::CollectorTupleStatus::Complete
                  ? scope.pre.nodes[i].descriptor_tuple
                  : v67::OpaqueDescriptorTuple{},
          .tuple_status = nested.tuple_status,
          .object_free_status = nested.object_free_status,
          .object_free_complete =
              nested.object_free_status == ObjectFreeStatus::Complete};
      ++out.envelope_count;
    } else {
      ++out.removal_loss;
    }
  }

  out.count_delta_matches = scope.pre.valid && post.valid &&
                            scope.pre.declared_count >= post.declared_count &&
                            scope.pre.declared_count - post.declared_count ==
                                out.completed_removals &&
                            removed == out.completed_removals;
  if (ops.batch_sink == nullptr)
    out.sweep_loss = 1;
  out.complete =
      out.caller_known && out.original_returned && scope.pool_valid &&
      scope.pre.valid && post.valid && out.count_delta_matches &&
      out.no_additions && out.no_unexpected_removals && out.no_reuse &&
      out.survivor_order_preserved && out.all_removal_candidates_complete &&
      out.envelope_count + out.removal_loss == out.removal_candidates &&
      out.removal_loss == 0 && out.order_faults == 0 && out.sweep_loss == 0 &&
      out.overflow_faults == 0 && out.underflow_faults == 0;

  AddGlobalCounts(out);
  if (ops.batch_sink != nullptr)
    ops.batch_sink(ops.sink_context, out,
                   std::span<const PrivateRemovalEnvelope>(envelopes.data(),
                                                           envelope_count),
                   producer);
}

CaptureCounters GetCountersForTest() noexcept { return g_counters; }

void ResetForTest() noexcept {
  g_scopes = {};
  g_depth = 0;
  g_rejected_scope = nullptr;
  g_counters = {};
}

} // namespace thps8::camera_collector
