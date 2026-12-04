#include "camera_collector_capture.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace thps8::camera_collector;
namespace v67 = thps8::viewport_registry_generation_tuple_v67;

template <typename T>
concept ExposesPrivateNode = requires(T value) { value.private_node; };

static_assert(ExposesPrivateNode<PrivateRemovalEnvelope>);
static_assert(!ExposesPrivateNode<RemovalObservation>);

namespace {

static_assert(std::is_trivially_copyable_v<RemovalObservation>);
static_assert(std::is_trivially_copyable_v<SweepObservation>);
// A pointer member would raise these natural alignments on the host test ABI;
// correlation tokens therefore cannot silently migrate into serialized data.
static_assert(alignof(RemovalObservation) == alignof(std::uint8_t));
static_assert(alignof(SweepObservation) == alignof(std::uint32_t));

void CheckAt(bool value, int line) {
  if (!value) {
    std::cerr << "camera_collector_capture_test failed at line " << line
              << '\n';
    std::abort();
  }
}

#define Check(value) CheckAt((value), __LINE__)

struct Guest {
  std::array<std::uint32_t, 8> registers{1, 2, 3, 4, 5, 6, 7, 8};
};

enum class Mode {
  None,
  RemoveFirst,
  RemoveTwo,
  RemoveAll,
  RetainAfterAllocator,
  MissingClear,
  MissingTeardown,
  MissingTeardownClear,
  WrongTeardownClearOwner,
  WrongTeardownClearLr,
  DuplicateTeardownClear,
  ReentrantTeardownClear,
  WrongDestructorOwner,
  WrongDestructorLr,
  AbsentDestructorBracket,
  MissingDerivedDestructor,
  WrongDerivedDestructorOwner,
  WrongDerivedDestructorLr,
  DerivedDestructorBeforeTeardownReturn,
  DestructorAfterDerivedReturn,
  ReentrantDerivedDestructor,
  ReentrantDestructor,
  MissingAllocator,
  WrongClearOwner,
  WrongClearLr,
  DuplicateClear,
  AllocatorBeforeTeardown,
  WrongTeardownOwner,
  WrongTeardownLr,
  WrongNode,
  WrongPool,
  WrongAllocatorLrThenExact,
  AddNode,
  UnexpectedRemove,
  ReuseNode,
  Reorder,
  ClearOnly,
  BadThenHealthy,
  PostReadFault,
  PostTopologyFault,
  PostCountFault,
  Nest,
  NestRemoval,
  NestRoleC,
  RelationChanged,
  RelationTeardownReadFault,
  RelationFreedAfterBracket,
  TupleChanged10,
  TupleChanged14,
  TupleTeardownReadFault
};

enum class ObjectFreeMode {
  Missing,
  Exact,
  WrongCaller,
  WrongPool,
  WrongOwner,
  BeforeDestructor,
  Duplicate,
  Nested,
};

struct Fixture {
  static constexpr std::uint32_t head = 0x1000;
  static constexpr std::uint32_t pool = 0x7000;
  std::unordered_map<std::uint32_t, std::uint8_t> memory;
  std::vector<std::uint32_t> nodes;
  std::vector<SweepObservation> sweeps;
  std::vector<RemovalObservation> removals;
  std::vector<std::uint32_t> private_removal_owners;
  std::vector<std::uint32_t> private_removal_nodes;
  std::vector<std::uint32_t> relation_tokens;
  std::vector<RelationStatus> relation_statuses;
  std::vector<v67::OpaqueDescriptorTuple> descriptor_tuples;
  std::vector<v67::CollectorTupleStatus> tuple_statuses;
  std::vector<ObjectFreeStatus> object_free_statuses;
  std::vector<bool> object_free_completions;
  std::vector<std::uint32_t> failed_reads;
  std::vector<std::uint32_t> read_addresses;
  std::vector<std::size_t> read_sizes;
  std::uintptr_t producer_seen = 0;
  int batch_calls = 0;
  Guest guest{};
  Mode mode = Mode::None;
  int outer_calls = 0;
  int teardown_calls = 0;
  std::size_t teardown_read_begin = 0;
  std::size_t teardown_reads_at_retail = 0;
  bool teardown_read_wired = true;
  int derived_destructor_calls = 0;
  int destructor_calls = 0;
  int object_free_calls = 0;
  int clear_original_calls = 0;
  int standalone_lifecycle_clears = 0;
  std::uint32_t teardown_owner = 0;
  int allocator_calls = 0;
  int nested_depth = 0;
  int batch_calls_at_outer_entry = 0;
  int batch_calls_before_outer_return = 0;
  std::uint32_t deleting_flags = 0;
  ObjectFreeMode object_free_mode = ObjectFreeMode::Missing;

  void U32(std::uint32_t address, std::uint32_t value) {
    memory[address] = static_cast<std::uint8_t>(value >> 24);
    memory[address + 1] = static_cast<std::uint8_t>(value >> 16);
    memory[address + 2] = static_cast<std::uint8_t>(value >> 8);
    memory[address + 3] = static_cast<std::uint8_t>(value);
  }
  void U64(std::uint32_t address, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
      memory[address + i] = static_cast<std::uint8_t>(value >> ((7u - i) * 8u));
  }
  std::uint32_t Object(std::uint32_t node) const { return node + 0x3000; }

  void Rebuild() {
    U32(kRegistryGlobal, head);
    U32(kRegistryCountGlobal, static_cast<std::uint32_t>(nodes.size()));
    U32(kAllocatorPoolGlobal, pool);
    U32(head + 0x20, nodes.empty() ? head : nodes.front());
    U32(head + 0x24, nodes.empty() ? head : nodes.back());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      const auto node = nodes[i];
      const auto object = Object(node);
      U32(node, object);
      U32(node + 0x0C, 0xA5000000u | node);
      U32(node + 0x10, 0xB5000000u | node);
      U32(node + 0x14, 0xC5000000u | node);
      U32(node + 0x20, i + 1 == nodes.size() ? head : nodes[i + 1]);
      U32(node + 0x24, i == 0 ? head : nodes[i - 1]);
      U32(object + 0x18, 0x20);
      U64(node + 0x18, 0);
    }
  }
  void Populate(std::size_t count) {
    nodes.clear();
    for (std::size_t i = 0; i < count; ++i)
      nodes.push_back(0x2000u + static_cast<std::uint32_t>(i) * 0x100u);
    Rebuild();
  }
  void Remove(std::size_t index) {
    nodes.erase(nodes.begin() + static_cast<std::ptrdiff_t>(index));
    Rebuild();
  }
};

bool Read(void *opaque, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &f = *static_cast<Fixture *>(opaque);
  f.read_addresses.push_back(address);
  f.read_sizes.push_back(size);
  for (auto failed : f.failed_reads)
    if (address <= failed && failed < address + size)
      return false;
  auto *out = static_cast<std::uint8_t *>(destination);
  for (std::size_t i = 0; i < size; ++i) {
    auto it = f.memory.find(address + static_cast<std::uint32_t>(i));
    if (it == f.memory.end())
      return false;
    out[i] = it->second;
  }
  return true;
}

void BatchOut(void *opaque, SweepObservation sweep,
              std::span<const PrivateRemovalEnvelope> envelopes,
              std::uintptr_t producer) noexcept {
  Check(sweep.original_returned);
  Check(envelopes.size() == sweep.envelope_count);
  Check(sweep.envelope_count + sweep.removal_loss == sweep.removal_candidates);
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.batch_calls;
  fixture.producer_seen = producer;
  fixture.sweeps.push_back(sweep);
  for (std::size_t i = 0; i < envelopes.size(); ++i) {
    Check(!sweep.complete ||
          envelopes[i].observation.status == RemovalStatus::Complete);
    Check(!sweep.all_removal_candidates_complete ||
          envelopes[i].observation.status == RemovalStatus::Complete);
    fixture.removals.push_back(envelopes[i].observation);
    fixture.private_removal_owners.push_back(envelopes[i].private_owner);
    fixture.private_removal_nodes.push_back(envelopes[i].private_node);
    fixture.relation_tokens.push_back(envelopes[i].relation_token);
    fixture.relation_statuses.push_back(envelopes[i].relation_status);
    fixture.descriptor_tuples.push_back(envelopes[i].descriptor_tuple);
    fixture.tuple_statuses.push_back(envelopes[i].tuple_status);
    fixture.object_free_statuses.push_back(envelopes[i].object_free_status);
    fixture.object_free_completions.push_back(envelopes[i].object_free_complete);
  }
}

void SimulateClearOverride(Fixture &f, std::uint32_t owner,
                           std::uint32_t lr) {
  const bool collector_only = IsCollectorDestructorClear(owner, lr);
  ++f.clear_original_calls;
  if (collector_only)
    NoteCollectorDestructorClear(owner, lr);
  else
    ++f.standalone_lifecycle_clears;
}

void SimulateReentrantClearOverride(Fixture &f, std::uint32_t owner) {
  const bool collector_only =
      IsCollectorDestructorClear(owner, kCollectorDestructorClearLr);
  Check(collector_only);
  ++f.clear_original_calls;
  SimulateClearOverride(f, owner, kCollectorDestructorClearLr);
  NoteCollectorDestructorClear(owner, kCollectorDestructorClearLr);
}

CaptureOps Ops(Fixture &, OriginalCall);
void InvokeFixtureDestructor(Fixture &, void *, std::uint8_t *);
void InvokeFixtureDerivedDestructor(Fixture &, void *, std::uint8_t *);
void InvokeFixtureObjectFree(Fixture &, void *, std::uint8_t *);

void TeardownOriginal(void *opaque, void *guest, std::uint8_t *base) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.teardown_calls;
  f.teardown_reads_at_retail = f.read_addresses.size();
  if (f.mode == Mode::DerivedDestructorBeforeTeardownReturn)
    InvokeFixtureDerivedDestructor(f, guest, base);
  if (f.mode == Mode::RelationFreedAfterBracket) {
    const auto node = f.teardown_owner - 0x3000u;
    for (std::uint32_t i = 0; i < 4; ++i)
      f.memory.erase(node + 0x0Cu + i);
  }
  static_cast<Guest *>(guest)->registers[0] = 0xAAAABBBB;
}

void DerivedDestructorOriginal(void *opaque, void *guest, std::uint8_t *base) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.derived_destructor_calls;
  if (f.mode == Mode::ReentrantDerivedDestructor &&
      f.derived_destructor_calls == 1) {
    CaptureDerivedDestructor(Ops(f, &DerivedDestructorOriginal), guest, base,
                             f.teardown_owner, kCollectorDerivedDestructorLr);
  } else if (f.object_free_mode == ObjectFreeMode::BeforeDestructor) {
    InvokeFixtureObjectFree(f, guest, base);
    InvokeFixtureDestructor(f, guest, base);
  } else if (f.mode != Mode::DestructorAfterDerivedReturn &&
             f.mode != Mode::AbsentDestructorBracket) {
    InvokeFixtureDestructor(f, guest, base);
  } else if (f.mode == Mode::AbsentDestructorBracket) {
    SimulateClearOverride(f, f.teardown_owner, kCollectorDestructorClearLr);
  }
  if (f.object_free_mode != ObjectFreeMode::Missing &&
      f.object_free_mode != ObjectFreeMode::BeforeDestructor)
    InvokeFixtureObjectFree(f, guest, base);
  static_cast<Guest *>(guest)->registers[0] = 0xDDDDEEEE;
}

void ObjectFreeOriginal(void *opaque, void *guest, std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.object_free_calls;
  if (f.object_free_mode == ObjectFreeMode::Nested &&
      f.object_free_calls == 1) {
    CaptureObjectFree(Ops(f, &ObjectFreeOriginal), guest, nullptr,
                      Fixture::pool, f.teardown_owner,
                      kCollectorObjectFreeLr);
  }
  static_cast<Guest *>(guest)->registers[6] = 0xF00DFACE;
}

void InvokeFixtureObjectFree(Fixture &f, void *guest, std::uint8_t *base) {
  auto invoke = [&](std::uint32_t pool, std::uint32_t owner,
                    std::uint32_t lr) {
    CaptureObjectFree(Ops(f, &ObjectFreeOriginal), guest, base, pool, owner,
                      lr);
  };
  const auto owner = f.teardown_owner;
  switch (f.object_free_mode) {
  case ObjectFreeMode::Missing:
    return;
  case ObjectFreeMode::Exact:
  case ObjectFreeMode::BeforeDestructor:
  case ObjectFreeMode::Nested:
    invoke(Fixture::pool, owner, kCollectorObjectFreeLr);
    return;
  case ObjectFreeMode::WrongCaller:
    invoke(Fixture::pool, owner, kCollectorObjectFreeLr + 4);
    return;
  case ObjectFreeMode::WrongPool:
    invoke(Fixture::pool + 4, owner, kCollectorObjectFreeLr);
    return;
  case ObjectFreeMode::WrongOwner:
    invoke(Fixture::pool, owner + 4, kCollectorObjectFreeLr);
    return;
  case ObjectFreeMode::Duplicate:
    invoke(Fixture::pool, owner, kCollectorObjectFreeLr);
    invoke(Fixture::pool, owner, kCollectorObjectFreeLr);
    return;
  }
}

void DestructorOriginal(void *opaque, void *guest, std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.destructor_calls;
  const auto owner = f.teardown_owner;
  if (owner != 0) {
    if (f.mode == Mode::ReentrantDestructor && f.destructor_calls == 1) {
      CaptureDestructor(Ops(f, &DestructorOriginal), guest, nullptr, owner,
                        kCollectorDestructorLr);
    } else if (f.mode == Mode::WrongTeardownClearOwner) {
      SimulateClearOverride(f, owner + 4, kCollectorDestructorClearLr);
    } else if (f.mode == Mode::WrongTeardownClearLr) {
      SimulateClearOverride(f, owner, kCollectorDestructorClearLr + 4);
    } else if (f.mode == Mode::DuplicateTeardownClear) {
      SimulateClearOverride(f, owner, kCollectorDestructorClearLr);
      SimulateClearOverride(f, owner, kCollectorDestructorClearLr);
    } else if (f.mode == Mode::ReentrantTeardownClear) {
      SimulateReentrantClearOverride(f, owner);
    } else if (f.mode != Mode::MissingTeardownClear) {
      SimulateClearOverride(f, owner, kCollectorDestructorClearLr);
    }
  }
  static_cast<Guest *>(guest)->registers[0] = 0xAAAABBBB;
}

void InvokeFixtureDestructor(Fixture &f, void *guest, std::uint8_t *base) {
  const auto owner = f.teardown_owner;
  std::uint32_t destructor_owner = owner;
  std::uint32_t destructor_lr = kCollectorDestructorLr;
  if (f.mode == Mode::WrongDestructorOwner)
    destructor_owner += 4;
  if (f.mode == Mode::WrongDestructorLr)
    destructor_lr += 4;
  if (destructor_lr == kCollectorDestructorLr) {
    CaptureDestructor(Ops(f, &DestructorOriginal), guest, base,
                      destructor_owner, destructor_lr);
  } else {
    // Mirrors the strong base-destructor adapter: every nonmatching LR bypasses
    // the collector bracket and calls retail exactly once.
    DestructorOriginal(&f, guest, base);
  }
}

void InvokeFixtureDerivedDestructor(Fixture &f, void *guest,
                                    std::uint8_t *base) {
  const auto owner = f.teardown_owner;
  std::uint32_t derived_owner = owner;
  std::uint32_t derived_lr = kCollectorDerivedDestructorLr;
  if (f.mode == Mode::WrongDerivedDestructorOwner)
    derived_owner += 4;
  if (f.mode == Mode::WrongDerivedDestructorLr)
    derived_lr += 4;
  if (derived_lr == kCollectorDerivedDestructorLr) {
    CaptureDerivedDestructor(Ops(f, &DerivedDestructorOriginal), guest, base,
                             derived_owner, f.deleting_flags, derived_lr);
  } else {
    DerivedDestructorOriginal(&f, guest, base);
  }
  if (f.mode == Mode::DestructorAfterDerivedReturn)
    InvokeFixtureDestructor(f, guest, base);
}

void AllocatorOriginal(void *opaque, void *guest, std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.allocator_calls;
  static_cast<Guest *>(guest)->registers[1] = 0xCCCCDDDD;
}

void FixtureTeardown(Fixture &f, void *guest, std::uint8_t *base,
                     std::uint32_t owner, std::uint32_t lr) {
  f.teardown_owner = owner;
  f.teardown_read_begin = f.read_addresses.size();
  auto ops = Ops(f, &TeardownOriginal);
  if (!f.teardown_read_wired)
    ops.read = nullptr;
  CaptureTeardown(ops, guest, base, owner, lr);
  if (f.mode != Mode::MissingDerivedDestructor &&
      f.mode != Mode::DerivedDestructorBeforeTeardownReturn)
    InvokeFixtureDerivedDestructor(f, guest, base);
  f.teardown_owner = 0;
}

void HealthyNested(Fixture &f, std::size_t index, bool clear = true,
                   bool teardown = true, bool allocator = true,
                   std::uint32_t owner_adjust = 0,
                   std::uint32_t node_adjust = 0,
                   std::uint32_t pool_adjust = 0) {
  const auto node = f.nodes[index];
  const auto owner = f.Object(node);
  if (clear)
    NoteCollectorClear(owner + owner_adjust, kCollectorClearLr);
  if (teardown)
    FixtureTeardown(f, &f.guest, nullptr, owner + owner_adjust,
                    kCollectorTeardownLr);
  if (allocator)
    CaptureAllocator(Ops(f, &AllocatorOriginal), &f.guest, nullptr,
                     Fixture::pool + pool_adjust, node + node_adjust,
                     kCollectorAllocatorLr);
}

void OuterOriginal(void *opaque, void *guest, std::uint8_t *base) {
  auto &f = *static_cast<Fixture *>(opaque);
  ++f.outer_calls;
  f.batch_calls_at_outer_entry = f.batch_calls;
  switch (f.mode) {
  case Mode::None:
    break;
  case Mode::RemoveFirst:
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::RelationChanged:
    f.U32(f.nodes[0] + 0x0Cu, 0xC001D00Du);
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::TupleChanged10:
    f.U32(f.nodes[0] + 0x10u, 0x10101010u);
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::TupleChanged14:
    f.U32(f.nodes[0] + 0x14u, 0x14141414u);
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::TupleTeardownReadFault:
    f.failed_reads.push_back(f.nodes[0] + 0x10u);
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::RelationTeardownReadFault:
    f.failed_reads.push_back(f.nodes[0] + 0x0Cu);
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::RelationFreedAfterBracket:
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::RemoveTwo:
    HealthyNested(f, 0);
    HealthyNested(f, 1);
    f.Remove(1);
    f.Remove(0);
    break;
  case Mode::RemoveAll: {
    const auto count = f.nodes.size();
    for (std::size_t i = 0; i < count; ++i)
      HealthyNested(f, i);
    while (!f.nodes.empty())
      f.Remove(f.nodes.size() - 1);
    break;
  }
  case Mode::RetainAfterAllocator:
    HealthyNested(f, 0);
    break;
  case Mode::MissingClear:
    f.Remove(0);
    break;
  case Mode::MissingTeardown:
    HealthyNested(f, 0, true, false, false);
    f.Remove(0);
    break;
  case Mode::MissingTeardownClear:
  case Mode::WrongTeardownClearOwner:
  case Mode::WrongTeardownClearLr:
  case Mode::DuplicateTeardownClear:
  case Mode::ReentrantTeardownClear:
  case Mode::WrongDestructorOwner:
  case Mode::WrongDestructorLr:
  case Mode::AbsentDestructorBracket:
  case Mode::MissingDerivedDestructor:
  case Mode::WrongDerivedDestructorOwner:
  case Mode::WrongDerivedDestructorLr:
  case Mode::DerivedDestructorBeforeTeardownReturn:
  case Mode::DestructorAfterDerivedReturn:
  case Mode::ReentrantDerivedDestructor:
  case Mode::ReentrantDestructor:
    HealthyNested(f, 0);
    f.Remove(0);
    break;
  case Mode::MissingAllocator:
    HealthyNested(f, 0, true, true, false);
    f.Remove(0);
    break;
  case Mode::WrongClearOwner:
    NoteCollectorClear(0xDEADu, kCollectorClearLr);
    f.Remove(0);
    break;
  case Mode::WrongClearLr:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr + 4);
    f.Remove(0);
    break;
  case Mode::DuplicateClear:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    FixtureTeardown(f, guest, base, f.Object(f.nodes[0]),
                    kCollectorTeardownLr);
    CaptureAllocator(Ops(f, &AllocatorOriginal), guest, base, Fixture::pool,
                     f.nodes[0], kCollectorAllocatorLr);
    f.Remove(0);
    break;
  case Mode::AllocatorBeforeTeardown:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    CaptureAllocator(Ops(f, &AllocatorOriginal), guest, base, Fixture::pool,
                     f.nodes[0], kCollectorAllocatorLr);
    f.Remove(0);
    break;
  case Mode::WrongTeardownOwner:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    FixtureTeardown(f, guest, base, f.Object(f.nodes[0]) + 4,
                    kCollectorTeardownLr);
    CaptureAllocator(Ops(f, &AllocatorOriginal), guest, base, Fixture::pool,
                     f.nodes[0], kCollectorAllocatorLr);
    f.Remove(0);
    break;
  case Mode::WrongTeardownLr:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    FixtureTeardown(f, guest, base, f.Object(f.nodes[0]),
                    kCollectorTeardownLr + 4);
    f.Remove(0);
    break;
  case Mode::WrongNode:
    HealthyNested(f, 0, true, true, true, 0, 4);
    f.Remove(0);
    break;
  case Mode::WrongPool:
    HealthyNested(f, 0, true, true, true, 0, 0, 4);
    f.Remove(0);
    break;
  case Mode::WrongAllocatorLrThenExact:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    FixtureTeardown(f, guest, base, f.Object(f.nodes[0]),
                    kCollectorTeardownLr);
    CaptureAllocator(Ops(f, &AllocatorOriginal), guest, base, Fixture::pool,
                     f.nodes[0], kCollectorAllocatorLr + 4);
    CaptureAllocator(Ops(f, &AllocatorOriginal), guest, base, Fixture::pool,
                     f.nodes[0], kCollectorAllocatorLr);
    f.Remove(0);
    break;
  case Mode::AddNode:
    f.nodes.push_back(0x6000);
    f.Rebuild();
    break;
  case Mode::UnexpectedRemove:
    f.Remove(0);
    break;
  case Mode::ReuseNode: {
    const auto node = f.nodes[0];
    f.U32(node, 0x9000);
    f.U32(0x9000 + 0x18, 0);
    break;
  }
  case Mode::Reorder:
    std::swap(f.nodes[0], f.nodes[1]);
    f.Rebuild();
    break;
  case Mode::ClearOnly:
    NoteCollectorClear(f.Object(f.nodes[0]), kCollectorClearLr);
    break;
  case Mode::BadThenHealthy:
    HealthyNested(f, 0, true, true, true, 0, 4);
    HealthyNested(f, 1);
    f.Remove(1);
    f.Remove(0);
    break;
  case Mode::PostReadFault:
    HealthyNested(f, 0);
    f.failed_reads.push_back(kRegistryGlobal);
    break;
  case Mode::PostTopologyFault:
    HealthyNested(f, 0);
    f.U32(f.nodes[0] + 0x24, 0xBAD0);
    break;
  case Mode::PostCountFault:
    HealthyNested(f, 0);
    f.U32(kRegistryCountGlobal, static_cast<std::uint32_t>(f.nodes.size() + 1));
    break;
  case Mode::Nest:
    if (++f.nested_depth <= 5)
      CaptureSweep(Ops(f, &OuterOriginal), guest, base, CallerRole::Periodic,
                   0x1234u);
    --f.nested_depth;
    break;
  case Mode::NestRemoval:
    if (++f.nested_depth < 5) {
      CaptureSweep(Ops(f, &OuterOriginal), guest, base, CallerRole::Periodic,
                   0x1234u);
    } else {
      HealthyNested(f, 0);
      f.Remove(0);
    }
    --f.nested_depth;
    break;
  case Mode::NestRoleC:
    if (++f.nested_depth <= 5) {
      CaptureSweep(Ops(f, &OuterOriginal), guest, base, CallerRole::Periodic,
                   0x1234u);
    } else {
      SimulateClearOverride(f, f.Object(f.nodes[0]),
                            kCollectorDestructorClearLr);
    }
    --f.nested_depth;
    break;
  }
  f.batch_calls_before_outer_return = f.batch_calls;
  static_cast<Guest *>(guest)->registers[7] = 0x12345678;
}

CaptureOps Ops(Fixture &f, OriginalCall original) {
  return {.original_context = &f,
          .original = original,
          .read_context = &f,
          .read = &Read,
          .sink_context = &f,
          .batch_sink = &BatchOut};
}

void Run(Fixture &f, CallerRole caller = CallerRole::Periodic,
         std::uintptr_t producer = 0x1234u) {
  CaptureSweep(Ops(f, &OuterOriginal), &f.guest, nullptr, caller, producer);
}

void TestHealthyZeroOneAndMultiple() {
  ResetForTest();
  Fixture zero;
  zero.Populate(0);
  Run(zero);
  Check(zero.outer_calls == 1 && zero.sweeps.size() == 1 &&
        zero.batch_calls == 1 && zero.producer_seen == 0x1234u &&
        zero.sweeps[0].complete && zero.sweeps[0].completed_removals == 0 &&
        zero.removals.empty());

  Fixture one;
  one.Populate(1);
  one.mode = Mode::RemoveFirst;
  Run(one);
  Check(one.outer_calls == 1 && one.teardown_calls == 1 &&
        one.batch_calls == 1 && one.batch_calls_at_outer_entry == 0 &&
        one.batch_calls_before_outer_return == 0 &&
        one.producer_seen == 0x1234u && one.allocator_calls == 1 &&
        one.derived_destructor_calls == 1 && one.destructor_calls == 1 &&
        one.sweeps[0].complete && one.sweeps[0].completed_removals == 1 &&
        one.removals.size() == 1 && one.private_removal_owners.size() == 1 &&
        one.private_removal_nodes.size() == 1 &&
        one.private_removal_owners[0] == one.Object(0x2000) &&
        one.private_removal_nodes[0] == 0x2000 &&
        one.removals[0].status == RemovalStatus::Complete &&
        one.removals[0].clear_returned &&
        one.removals[0].teardown_clear_returned &&
        one.removals[0].teardown_returned &&
        one.removals[0].allocator_returned && one.clear_original_calls == 1 &&
        one.standalone_lifecycle_clears == 0 &&
        one.guest.registers[0] == 0xDDDDEEEE &&
        one.guest.registers[1] == 0xCCCCDDDD && one.guest.registers[2] == 3 &&
        one.guest.registers[3] == 4 && one.guest.registers[4] == 5 &&
        one.guest.registers[5] == 6 && one.guest.registers[6] == 7 &&
        one.guest.registers[7] == 0x12345678);

  // The same RoleC LR outside the exact active derived/base destructor brackets
  // remains an ordinary lifecycle clear; only the nested TLS-owned occurrence
  // is kept collector-only.
  SimulateClearOverride(one, one.Object(0x2000),
                        kCollectorDestructorClearLr);
  Check(one.clear_original_calls == 2 &&
        one.standalone_lifecycle_clears == 1);

  Fixture multiple;
  multiple.Populate(3);
  multiple.mode = Mode::RemoveTwo;
  Run(multiple);
  Check(multiple.sweeps[0].complete && multiple.batch_calls == 1 &&
        multiple.producer_seen == 0x1234u &&
        multiple.sweeps[0].completed_removals == 2 &&
        multiple.removals.size() == 2 &&
        multiple.private_removal_owners.size() == 2 &&
        multiple.private_removal_nodes.size() == 2 &&
        multiple.private_removal_owners[0] == multiple.Object(0x2000) &&
        multiple.private_removal_owners[1] == multiple.Object(0x2100) &&
        multiple.private_removal_nodes[0] == 0x2000 &&
        multiple.private_removal_nodes[1] == 0x2100 &&
        multiple.teardown_calls == 2 &&
        multiple.derived_destructor_calls == 2 &&
        multiple.destructor_calls == 2 && multiple.allocator_calls == 2);
}

void TestPrivateRelationTokenCoherence() {
  constexpr std::uint32_t expected_token = 0xA5002000u;

  ResetForTest();
  Fixture coherent;
  coherent.Populate(1);
  coherent.mode = Mode::RelationFreedAfterBracket;
  Run(coherent);
  Check(coherent.sweeps[0].complete && coherent.removals[0].status ==
                                             RemovalStatus::Complete &&
        coherent.relation_tokens.size() == 1 &&
        coherent.relation_tokens[0] == expected_token &&
        coherent.relation_statuses[0] == RelationStatus::Complete);
  for (std::uint32_t i = 0; i < 4; ++i)
    Check(!coherent.memory.contains(0x2000u + 0x0Cu + i));

  ResetForTest();
  Fixture changed;
  changed.Populate(1);
  changed.mode = Mode::RelationChanged;
  Run(changed);
  Check(changed.sweeps[0].complete &&
        changed.removals[0].status == RemovalStatus::Complete &&
        changed.relation_tokens[0] == 0 &&
        changed.relation_statuses[0] == RelationStatus::Changed);

  ResetForTest();
  Fixture zero;
  zero.Populate(1);
  zero.U32(0x2000u + 0x0Cu, 0);
  zero.mode = Mode::RemoveFirst;
  Run(zero);
  Check(zero.sweeps[0].complete &&
        zero.removals[0].status == RemovalStatus::Complete &&
        zero.relation_tokens[0] == 0 &&
        zero.relation_statuses[0] == RelationStatus::Zero);

  ResetForTest();
  Fixture pre_read_failed;
  pre_read_failed.Populate(1);
  pre_read_failed.failed_reads.push_back(0x2000u + 0x0Cu);
  pre_read_failed.mode = Mode::RemoveFirst;
  Run(pre_read_failed);
  Check(pre_read_failed.sweeps[0].complete &&
        pre_read_failed.removals[0].status == RemovalStatus::Complete &&
        pre_read_failed.relation_tokens[0] == 0 &&
        pre_read_failed.relation_statuses[0] ==
            RelationStatus::PreReadFailed);

  ResetForTest();
  Fixture teardown_read_failed;
  teardown_read_failed.Populate(1);
  teardown_read_failed.mode = Mode::RelationTeardownReadFault;
  Run(teardown_read_failed);
  Check(teardown_read_failed.sweeps[0].complete &&
        teardown_read_failed.removals[0].status == RemovalStatus::Complete &&
        teardown_read_failed.relation_tokens[0] == 0 &&
        teardown_read_failed.relation_statuses[0] ==
            RelationStatus::TeardownReadFailed);
}

void TestPrivateDescriptorTupleCoherence() {
  const v67::OpaqueDescriptorTuple expected{
      .word_0c = 0xA5002000u,
      .word_10 = 0xB5002000u,
      .word_14 = 0xC5002000u,
  };

  const auto run = [](Mode mode) {
    ResetForTest();
    Fixture f;
    f.Populate(1);
    f.mode = mode;
    Run(f);
    Check(f.sweeps.size() == 1 && f.sweeps[0].complete &&
          f.removals.size() == 1 &&
          f.removals[0].status == RemovalStatus::Complete &&
          f.descriptor_tuples.size() == 1 && f.tuple_statuses.size() == 1);
    return f;
  };

  auto exact = run(Mode::RemoveFirst);
  Check(exact.tuple_statuses[0] == v67::CollectorTupleStatus::Complete &&
        exact.descriptor_tuples[0] == expected &&
        exact.relation_statuses[0] == RelationStatus::Complete &&
        exact.relation_tokens[0] == expected.word_0c);

  ResetForTest();
  Fixture zeros;
  zeros.Populate(1);
  zeros.U32(0x2000u + 0x0Cu, 0);
  zeros.U32(0x2000u + 0x10u, 0);
  zeros.U32(0x2000u + 0x14u, 0);
  zeros.mode = Mode::RemoveFirst;
  Run(zeros);
  Check(zeros.sweeps[0].complete &&
        zeros.removals[0].status == RemovalStatus::Complete &&
        zeros.tuple_statuses[0] == v67::CollectorTupleStatus::Complete &&
        zeros.descriptor_tuples[0] == v67::OpaqueDescriptorTuple{} &&
        zeros.relation_statuses[0] == RelationStatus::Zero);

  ResetForTest();
  Fixture pre_failed;
  pre_failed.Populate(1);
  pre_failed.failed_reads.push_back(0x2000u + 0x10u);
  pre_failed.mode = Mode::RemoveFirst;
  Run(pre_failed);
  Check(pre_failed.sweeps[0].complete &&
        pre_failed.removals[0].status == RemovalStatus::Complete &&
        pre_failed.tuple_statuses[0] ==
            v67::CollectorTupleStatus::PreReadFailed &&
        pre_failed.descriptor_tuples[0] == v67::OpaqueDescriptorTuple{} &&
        pre_failed.relation_statuses[0] == RelationStatus::Complete);

  auto teardown_failed = run(Mode::TupleTeardownReadFault);
  Check(teardown_failed.tuple_statuses[0] ==
            v67::CollectorTupleStatus::TeardownReadFailed &&
        teardown_failed.descriptor_tuples[0] ==
            v67::OpaqueDescriptorTuple{} &&
        teardown_failed.relation_statuses[0] == RelationStatus::Complete);

  for (Mode mode :
       {Mode::RelationChanged, Mode::TupleChanged10, Mode::TupleChanged14}) {
    auto changed = run(mode);
    Check(changed.tuple_statuses[0] == v67::CollectorTupleStatus::Changed &&
          changed.descriptor_tuples[0] == v67::OpaqueDescriptorTuple{});
    if (mode != Mode::RelationChanged)
      Check(changed.relation_statuses[0] == RelationStatus::Complete &&
            changed.relation_tokens[0] == expected.word_0c);
  }

  ResetForTest();
  Fixture unobserved;
  unobserved.Populate(1);
  unobserved.mode = Mode::UnexpectedRemove;
  Run(unobserved);
  Check(unobserved.tuple_statuses.size() == 1 &&
        unobserved.tuple_statuses[0] ==
            v67::CollectorTupleStatus::NotObserved &&
        unobserved.descriptor_tuples[0] == v67::OpaqueDescriptorTuple{});
}

void TestTeardownReadCallbackWiring() {
  ResetForTest();
  Fixture unwired;
  unwired.Populate(1);
  unwired.mode = Mode::RemoveFirst;
  unwired.teardown_read_wired = false;
  Run(unwired);
  Check(unwired.teardown_calls == 1 && unwired.tuple_statuses.size() == 1 &&
        unwired.tuple_statuses[0] ==
            v67::CollectorTupleStatus::TeardownReadFailed &&
        unwired.teardown_reads_at_retail == unwired.teardown_read_begin);

  ResetForTest();
  Fixture wired;
  wired.Populate(1);
  wired.mode = Mode::RemoveFirst;
  Run(wired);
  Check(wired.teardown_calls == 1 && wired.tuple_statuses.size() == 1 &&
        wired.tuple_statuses[0] == v67::CollectorTupleStatus::Complete &&
        wired.teardown_reads_at_retail == wired.teardown_read_begin + 2 &&
        wired.read_addresses[wired.teardown_read_begin] == 0x2000u + 0x0Cu &&
        wired.read_sizes[wired.teardown_read_begin] == sizeof(std::uint32_t) &&
        wired.read_addresses[wired.teardown_read_begin + 1] ==
            0x2000u + 0x0Cu &&
        wired.read_sizes[wired.teardown_read_begin + 1] ==
            sizeof(v67::OpaqueDescriptorTuple));
}

void TestPrivateObjectFreeCapture() {
  const auto run = [](ObjectFreeMode mode, std::uint32_t deleting_flags,
                      ObjectFreeStatus expected_status, int expected_calls,
                      bool expected_complete) {
    ResetForTest();
    Fixture f;
    f.Populate(1);
    f.mode = Mode::RemoveFirst;
    f.object_free_mode = mode;
    f.deleting_flags = deleting_flags;
    const auto legacy_counters_before = GetCountersForTest();
    Run(f);
    const auto legacy_counters_after = GetCountersForTest();
    Check(f.object_free_calls == expected_calls &&
          f.object_free_statuses.size() == 1 &&
          f.object_free_statuses[0] == expected_status &&
          f.object_free_completions.size() == 1 &&
          f.object_free_completions[0] == expected_complete);
    // V63 is a private diagnostic: every V59/V62 result remains the healthy
    // removal shape even when the V63 bracket rejects its observation.
    Check(f.sweeps.size() == 1 && f.sweeps[0].complete &&
          f.sweeps[0].order_faults == 0 && f.removals.size() == 1 &&
          f.removals[0].status == RemovalStatus::Complete &&
          f.relation_statuses[0] == RelationStatus::Complete &&
          f.relation_tokens[0] == 0xA5002000u &&
          legacy_counters_before.sweeps == 0 &&
          legacy_counters_after.sweeps == 1 &&
          legacy_counters_after.order_faults == 0 &&
          legacy_counters_after.removal_envelopes == 1 &&
          legacy_counters_after.removal_loss == 0);
    if (expected_calls != 0) {
      // The wrapper neither restores nor synthesizes guest state: the exact
      // write made by the one owned retail call remains visible.
      Check(f.guest.registers[6] == 0xF00DFACE);
    }
  };

  run(ObjectFreeMode::Exact, 1, ObjectFreeStatus::Complete, 1, true);
  run(ObjectFreeMode::Exact, 0, ObjectFreeStatus::DeleteNotRequested, 1,
      false);
  run(ObjectFreeMode::Missing, 1, ObjectFreeStatus::Missing, 0, false);
  run(ObjectFreeMode::WrongCaller, 1, ObjectFreeStatus::WrongCaller, 1,
      false);
  run(ObjectFreeMode::WrongPool, 1, ObjectFreeStatus::WrongPool, 1, false);
  run(ObjectFreeMode::WrongOwner, 1, ObjectFreeStatus::WrongOwner, 1, false);
  run(ObjectFreeMode::BeforeDestructor, 1, ObjectFreeStatus::WrongOrder, 1,
      false);
  run(ObjectFreeMode::Duplicate, 1, ObjectFreeStatus::DuplicateCall, 2,
      false);
  run(ObjectFreeMode::Nested, 1, ObjectFreeStatus::NestedCall, 2, false);

  ResetForTest();
  Fixture outside;
  outside.Populate(0);
  const auto guest_before = outside.guest.registers;
  CaptureObjectFree(Ops(outside, &ObjectFreeOriginal), &outside.guest, nullptr,
                    Fixture::pool, 0x5000, kCollectorObjectFreeLr);
  Check(outside.object_free_calls == 1 &&
        outside.guest.registers[6] == 0xF00DFACE);
  for (std::size_t i = 0; i < guest_before.size(); ++i)
    if (i != 6)
      Check(outside.guest.registers[i] == guest_before[i]);
}

void TestNoClockOrAgeOracleAndCallerIsClosed() {
  ResetForTest();
  Fixture f;
  f.Populate(1);
  f.mode = Mode::RemoveFirst;
  Run(f, CallerRole::Unknown);
  Check(!f.sweeps[0].complete && !f.sweeps[0].caller_known);
  for (auto address : f.read_addresses)
    Check(address != f.Object(0x2000) + 0x18 && address != 0x2000 + 0x18);
  Check(ClassifyCaller(0x821C83C4u) == CallerRole::Periodic &&
        ClassifyCaller(0x822FA824u) == CallerRole::Maintenance &&
        ClassifyCaller(0) == CallerRole::Unknown);
}

void TestAllocatorReturnWithoutPostRemovalIsPublished() {
  ResetForTest();
  Fixture f;
  f.Populate(1);
  f.mode = Mode::RetainAfterAllocator;
  Run(f);
  Check(!f.sweeps[0].complete && f.sweeps[0].completed_removals == 0 &&
        f.sweeps[0].removal_candidates == 1 &&
        f.sweeps[0].envelope_count == 1 && f.removals.size() == 1 &&
        f.private_removal_nodes.size() == 1 &&
        f.private_removal_nodes[0] == 0x2000 &&
        f.removals[0].status == RemovalStatus::PostconditionFailed &&
        f.removals[0].allocator_returned && f.removals[0].postcondition_known &&
        !f.removals[0].node_absent_post);
}

void TestPreScanFaults() {
  auto run_fault = [](Fixture &f, ScanFault expected) {
    Run(f);
    Check(!f.sweeps[0].complete && f.sweeps[0].pre_fault == expected);
  };
  Fixture read;
  read.Populate(1);
  read.failed_reads.push_back(kRegistryGlobal);
  run_fault(read, ScanFault::Read);

  Fixture topology;
  topology.Populate(1);
  topology.U32(topology.nodes[0] + 0x24, 0xBAD0);
  run_fault(topology, ScanFault::Topology);

  Fixture count;
  count.Populate(1);
  count.U32(kRegistryCountGlobal, 2);
  run_fault(count, ScanFault::Count);

  Fixture cycle;
  cycle.Populate(2);
  cycle.U32(cycle.nodes[1] + 0x20, cycle.nodes[0]);
  run_fault(cycle, ScanFault::Cycle);

  Fixture duplicate;
  duplicate.Populate(2);
  duplicate.U32(duplicate.nodes[1], duplicate.Object(duplicate.nodes[0]));
  run_fault(duplicate, ScanFault::DuplicateObject);

  Fixture capacity;
  capacity.Populate(kMaxRegistryNodes + 1);
  run_fault(capacity, ScanFault::Capacity);
}

void TestNestedFaultsAndExactlyOnce() {
  const std::array<std::pair<Mode, RemovalStatus>, 25> cases{{
      {Mode::MissingClear, RemovalStatus::MissingClear},
      {Mode::MissingTeardown, RemovalStatus::MissingTeardown},
      {Mode::MissingTeardownClear, RemovalStatus::MissingTeardownClear},
      {Mode::WrongTeardownClearOwner, RemovalStatus::WrongOwner},
      {Mode::WrongTeardownClearLr, RemovalStatus::MissingTeardownClear},
      {Mode::DuplicateTeardownClear, RemovalStatus::DuplicateNestedCall},
      {Mode::ReentrantTeardownClear, RemovalStatus::DuplicateNestedCall},
      {Mode::WrongDestructorOwner, RemovalStatus::WrongOwner},
      {Mode::WrongDestructorLr, RemovalStatus::MissingTeardownClear},
      {Mode::AbsentDestructorBracket, RemovalStatus::MissingTeardownClear},
      {Mode::MissingDerivedDestructor, RemovalStatus::MissingTeardownClear},
      {Mode::WrongDerivedDestructorOwner, RemovalStatus::WrongOwner},
      {Mode::WrongDerivedDestructorLr, RemovalStatus::MissingTeardownClear},
      {Mode::DerivedDestructorBeforeTeardownReturn,
       RemovalStatus::MissingTeardownClear},
      {Mode::DestructorAfterDerivedReturn, RemovalStatus::MissingTeardownClear},
      {Mode::ReentrantDerivedDestructor, RemovalStatus::DuplicateNestedCall},
      {Mode::ReentrantDestructor, RemovalStatus::DuplicateNestedCall},
      {Mode::MissingAllocator, RemovalStatus::MissingAllocator},
      {Mode::WrongClearOwner, RemovalStatus::MissingClear},
      {Mode::WrongClearLr, RemovalStatus::WrongOrder},
      {Mode::DuplicateClear, RemovalStatus::DuplicateNestedCall},
      {Mode::AllocatorBeforeTeardown, RemovalStatus::WrongOrder},
      {Mode::WrongTeardownLr, RemovalStatus::WrongOrder},
      {Mode::WrongNode, RemovalStatus::WrongNode},
      {Mode::WrongPool, RemovalStatus::WrongPool},
  }};
  for (const auto &[mode, status] : cases) {
    ResetForTest();
    Fixture f;
    f.Populate(1);
    f.mode = mode;
    Run(f);
    if (f.removals.size() != 1 || f.removals[0].status != status)
      std::cerr << "nested case mode=" << static_cast<int>(mode)
                << " expected_status=" << static_cast<int>(status)
                << " actual_status="
                << (f.removals.empty() ? -1
                                       : static_cast<int>(f.removals[0].status))
                << '\n';
    Check(f.outer_calls == 1 && f.removals.size() == 1 &&
          f.private_removal_nodes.size() == 1 &&
          f.private_removal_nodes[0] == 0x2000 &&
          f.removals[0].status == status && !f.sweeps[0].complete);
    if (mode != Mode::MissingClear && mode != Mode::MissingTeardown &&
        mode != Mode::MissingTeardownClear &&
        mode != Mode::WrongTeardownClearOwner &&
        mode != Mode::WrongTeardownClearLr &&
        mode != Mode::MissingDerivedDestructor &&
        mode != Mode::MissingAllocator)
      Check(f.sweeps[0].order_faults != 0);
    if (mode == Mode::WrongNode || mode == Mode::WrongPool)
      Check(f.allocator_calls ==
            1); // rejected evidence still calls retail once
    if (mode == Mode::MissingTeardownClear)
      Check(f.clear_original_calls == 0 &&
            f.standalone_lifecycle_clears == 0 &&
            !f.removals[0].teardown_clear_returned);
    if (mode == Mode::WrongTeardownClearOwner ||
        mode == Mode::WrongTeardownClearLr)
      Check(f.clear_original_calls == 1 &&
            f.standalone_lifecycle_clears == 1 &&
            !f.removals[0].teardown_clear_returned);
    if (mode == Mode::DuplicateTeardownClear ||
        mode == Mode::ReentrantTeardownClear) {
      const auto expected_order_faults =
          mode == Mode::ReentrantTeardownClear ? 3u : 1u;
      const bool expected_returned = mode == Mode::DuplicateTeardownClear;
      if (f.sweeps[0].order_faults != expected_order_faults)
        std::cerr << "nested RoleC mode=" << static_cast<int>(mode)
                  << " expected_order_faults=" << expected_order_faults
                  << " actual_order_faults=" << f.sweeps[0].order_faults
                  << '\n';
      const bool shape_ok =
          f.clear_original_calls == 2 && f.standalone_lifecycle_clears == 1 &&
          f.removals[0].teardown_clear_returned == expected_returned &&
          f.sweeps[0].order_faults == expected_order_faults;
      if (!shape_ok)
        std::cerr << "nested RoleC shape mode=" << static_cast<int>(mode)
                  << " clear_calls=" << f.clear_original_calls
                  << " standalone=" << f.standalone_lifecycle_clears
                  << " returned=" << f.removals[0].teardown_clear_returned
                  << " faults=" << f.sweeps[0].order_faults << '\n';
      Check(shape_ok);
    }
    if (mode == Mode::WrongDestructorLr) {
      Check(f.destructor_calls == 1 && f.clear_original_calls == 1 &&
            f.standalone_lifecycle_clears == 1 &&
            !f.removals[0].teardown_clear_returned);
    }
    if (mode == Mode::AbsentDestructorBracket)
      Check(f.derived_destructor_calls == 1 && f.destructor_calls == 0 &&
            f.clear_original_calls == 1 && f.standalone_lifecycle_clears == 1);
    if (mode == Mode::MissingDerivedDestructor)
      Check(f.derived_destructor_calls == 0 && f.destructor_calls == 0 &&
            f.clear_original_calls == 0);
    if (mode == Mode::WrongDerivedDestructorOwner ||
        mode == Mode::WrongDerivedDestructorLr ||
        mode == Mode::DerivedDestructorBeforeTeardownReturn)
      Check(f.derived_destructor_calls == 1 && f.destructor_calls == 1 &&
            f.clear_original_calls == 1 && f.standalone_lifecycle_clears == 1);
    if (mode == Mode::DestructorAfterDerivedReturn)
      Check(f.destructor_calls == 1 && f.clear_original_calls == 1 &&
            f.standalone_lifecycle_clears == 1 &&
            !f.removals[0].teardown_clear_returned);
    if (mode == Mode::ReentrantDerivedDestructor)
      Check(f.derived_destructor_calls == 2 && f.destructor_calls == 1 &&
            f.clear_original_calls == 1 && f.standalone_lifecycle_clears == 1 &&
            f.sweeps[0].order_faults != 0);
    if (mode == Mode::ReentrantDestructor)
      Check(f.destructor_calls == 2 && f.clear_original_calls == 1 &&
            f.standalone_lifecycle_clears == 1 &&
            f.sweeps[0].order_faults != 0);
  }

  ResetForTest();
  Fixture wrong_owner;
  wrong_owner.Populate(1);
  wrong_owner.mode = Mode::WrongTeardownOwner;
  Run(wrong_owner);
  Check(wrong_owner.teardown_calls == 1 && wrong_owner.allocator_calls == 1 &&
        wrong_owner.removals[0].status == RemovalStatus::WrongOwner &&
        !wrong_owner.sweeps[0].complete);

  ResetForTest();
  Fixture wrong_lr_interloper;
  wrong_lr_interloper.Populate(1);
  wrong_lr_interloper.mode = Mode::WrongAllocatorLrThenExact;
  Run(wrong_lr_interloper);
  Check(wrong_lr_interloper.allocator_calls == 2 &&
        wrong_lr_interloper.removals.size() == 1 &&
        wrong_lr_interloper.removals[0].allocator_returned &&
        wrong_lr_interloper.removals[0].postcondition_known &&
        wrong_lr_interloper.removals[0].node_absent_post &&
        wrong_lr_interloper.removals[0].status == RemovalStatus::WrongOrder &&
        wrong_lr_interloper.sweeps[0].order_faults == 1 &&
        !wrong_lr_interloper.sweeps[0].complete);
}

void TestUnexpectedMutationAndReuse() {
  for (Mode mode : {Mode::AddNode, Mode::UnexpectedRemove, Mode::ReuseNode}) {
    ResetForTest();
    Fixture f;
    f.Populate(1);
    f.mode = mode;
    Run(f);
    Check(!f.sweeps[0].complete);
    if (mode == Mode::AddNode)
      Check(!f.sweeps[0].no_additions);
    if (mode == Mode::UnexpectedRemove)
      Check(!f.sweeps[0].no_unexpected_removals &&
            f.relation_statuses.size() == 1 &&
            f.relation_tokens.size() == 1 && f.relation_tokens[0] == 0 &&
            f.relation_statuses[0] == RelationStatus::NotObserved);
    if (mode == Mode::ReuseNode)
      Check(!f.sweeps[0].no_reuse);
  }
}

void TestPostScanFaultsAndSurvivorOrder() {
  const std::array<std::pair<Mode, ScanFault>, 3> faults{{
      {Mode::PostReadFault, ScanFault::Read},
      {Mode::PostTopologyFault, ScanFault::Topology},
      {Mode::PostCountFault, ScanFault::Count},
  }};
  for (const auto &[mode, fault] : faults) {
    ResetForTest();
    Fixture f;
    f.Populate(2);
    f.mode = mode;
    Run(f);
    Check(!f.sweeps[0].complete && f.sweeps[0].post_fault == fault &&
          f.batch_calls == 1 && f.batch_calls_before_outer_return == 0 &&
          f.producer_seen == 0x1234u && f.sweeps[0].removal_candidates == 1 &&
          f.sweeps[0].envelope_count == 1 && f.sweeps[0].removal_loss == 0 &&
          f.removals.size() == 1 &&
          f.private_removal_nodes.size() == 1 &&
          f.private_removal_nodes[0] == 0x2000 &&
          f.removals[0].status == RemovalStatus::PostconditionFailed &&
          f.removals[0].allocator_returned &&
          !f.removals[0].postcondition_known &&
          !f.removals[0].node_absent_post);
  }

  ResetForTest();
  Fixture reordered;
  reordered.Populate(3);
  reordered.mode = Mode::Reorder;
  Run(reordered);
  Check(!reordered.sweeps[0].complete &&
        !reordered.sweeps[0].survivor_order_preserved);

  ResetForTest();
  Fixture clear_only;
  clear_only.Populate(1);
  clear_only.mode = Mode::ClearOnly;
  Run(clear_only);
  Check(clear_only.sweeps[0].complete && clear_only.removals.empty() &&
        clear_only.sweeps[0].removal_candidates == 0);
}

void TestMalformedCandidateDoesNotPoisonNext() {
  ResetForTest();
  Fixture f;
  f.Populate(2);
  f.mode = Mode::BadThenHealthy;
  Run(f);
  Check(!f.sweeps[0].complete && f.sweeps[0].removal_candidates == 2 &&
        f.sweeps[0].completed_removals == 1 && f.removals.size() == 2 &&
        f.private_removal_nodes.size() == 2 &&
        f.private_removal_nodes[0] == 0x2000 &&
        f.private_removal_nodes[1] == 0x2100 &&
        f.removals[0].status == RemovalStatus::WrongNode &&
        f.removals[1].status == RemovalStatus::Complete &&
        f.teardown_calls == 2 && f.allocator_calls == 2);
}

void TestNestingOverflowUnderflowAndCounters() {
  ResetForTest();
  Fixture underflow;
  underflow.Populate(0);
  NoteCollectorClear(1, kCollectorClearLr);
  FixtureTeardown(underflow, &underflow.guest, nullptr, 1,
                  kCollectorTeardownLr);
  CaptureAllocator(Ops(underflow, &AllocatorOriginal), &underflow.guest,
                   nullptr, Fixture::pool, 2, kCollectorAllocatorLr);
  auto counters = GetCountersForTest();
  Check(counters.underflow_faults == 5 && underflow.teardown_calls == 1 &&
        underflow.derived_destructor_calls == 1 &&
        underflow.destructor_calls == 1 && underflow.allocator_calls == 1);

  ResetForTest();
  Fixture nesting;
  nesting.Populate(0);
  nesting.mode = Mode::Nest;
  Run(nesting);
  counters = GetCountersForTest();
  Check(nesting.outer_calls == 6 && counters.sweeps == 6 &&
        counters.overflow_faults == 2);

  ResetForTest();
  Fixture overflow_event;
  overflow_event.Populate(1);
  overflow_event.mode = Mode::NestRemoval;
  Run(overflow_event);
  std::uint32_t completed = 0;
  std::uint32_t overflowed = 0;
  for (const auto &sweep : overflow_event.sweeps) {
    completed += sweep.completed_removals;
    overflowed += sweep.overflow_faults;
  }
  Check(overflow_event.outer_calls == 5 && completed == 0 && overflowed == 1 &&
        overflow_event.sweeps.front().overflow_faults == 1 &&
        overflow_event.sweeps.front().completed_removals == 0);

  ResetForTest();
  Fixture rejected_role_c;
  rejected_role_c.Populate(1);
  rejected_role_c.mode = Mode::NestRoleC;
  Run(rejected_role_c);
  counters = GetCountersForTest();
  Check(rejected_role_c.outer_calls == 6 &&
        rejected_role_c.clear_original_calls == 1 &&
        rejected_role_c.standalone_lifecycle_clears == 1 &&
        counters.overflow_faults == 2);
}

void TestRemovalPublicationCapAndExactLoss() {
  ResetForTest();
  Fixture f;
  f.Populate(40);
  f.mode = Mode::RemoveAll;
  Run(f);
  Check(!f.sweeps[0].complete && f.sweeps[0].completed_removals == 40 &&
        f.batch_calls == 1 && f.sweeps[0].envelope_count == kMaxRemovals &&
        f.sweeps[0].removal_loss == 40 - kMaxRemovals &&
        f.removals.size() == kMaxRemovals);
  const auto counters = GetCountersForTest();
  Check(counters.removal_envelopes == kMaxRemovals &&
        counters.removal_loss == 40 - kMaxRemovals);
}

void TestNullSinksAreExactLosses() {
  ResetForTest();
  Fixture f;
  f.Populate(1);
  f.mode = Mode::RemoveFirst;
  auto ops = Ops(f, &OuterOriginal);
  ops.batch_sink = nullptr;
  CaptureSweep(ops, &f.guest, nullptr, CallerRole::Periodic, 0x1234u);
  const auto counters = GetCountersForTest();
  Check(counters.sweeps == 1 && counters.sweep_loss == 1 &&
        counters.removal_loss == 0 && counters.removal_envelopes == 1 &&
        f.batch_calls == 0 && f.sweeps.empty() && f.removals.empty());
}

} // namespace

int main() {
  TestHealthyZeroOneAndMultiple();
  TestPrivateRelationTokenCoherence();
  TestPrivateDescriptorTupleCoherence();
  TestTeardownReadCallbackWiring();
  TestPrivateObjectFreeCapture();
  TestNoClockOrAgeOracleAndCallerIsClosed();
  TestAllocatorReturnWithoutPostRemovalIsPublished();
  TestPreScanFaults();
  TestNestedFaultsAndExactlyOnce();
  TestUnexpectedMutationAndReuse();
  TestPostScanFaultsAndSurvivorOrder();
  TestMalformedCandidateDoesNotPoisonNext();
  TestNestingOverflowUnderflowAndCounters();
  TestRemovalPublicationCapAndExactLoss();
  TestNullSinksAreExactLosses();
}
