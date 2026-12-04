#include "camera_lifecycle_capture.h"

#include <array>
#include <cstdlib>
#include <vector>

using namespace thps8;

namespace {
struct Guest {
  std::uint32_t r3 = 0;
  std::uint32_t r4 = 0x44556677;
};
struct Record {
  camera_lifecycle::Observation observation{};
  std::uint32_t owner = 0;
  camera_continuity::CheckedSlot pre{}, post{};
  std::uint32_t requested = 0;
};
struct Fixture {
  Guest guest{};
  std::uint32_t owner = 0x1000;
  std::uint32_t slot = 0;
  std::uint32_t requested = 0;
  int outer_calls = 0;
  int clear_calls = 0;
  std::vector<Record> records;
};

void Check(bool value) {
  if (!value)
    std::abort();
}

bool Read(void *opaque, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  if (address != fixture.owner + camera_lifecycle::kCameraSlotOffset ||
      size != 4)
    return false;
  auto *out = static_cast<std::uint8_t *>(destination);
  out[0] = static_cast<std::uint8_t>(fixture.slot >> 24);
  out[1] = static_cast<std::uint8_t>(fixture.slot >> 16);
  out[2] = static_cast<std::uint8_t>(fixture.slot >> 8);
  out[3] = static_cast<std::uint8_t>(fixture.slot);
  return true;
}

std::uint32_t Result(void *guest) { return static_cast<Guest *>(guest)->r3; }

void Sink(void *opaque, camera_lifecycle::Observation observation,
          std::uint32_t owner, camera_continuity::CheckedSlot pre,
          camera_continuity::CheckedSlot post, std::uint32_t requested,
          camera_continuity::BoundaryOwner) {
  static_cast<Fixture *>(opaque)->records.push_back(
      {observation, owner, pre, post, requested});
}

camera_lifecycle::CaptureOps Ops(Fixture &fixture,
                                 camera_lifecycle::OriginalCall original) {
  return {.original_context = &fixture,
          .original = original,
          .read_context = &fixture,
          .read = &Read,
          .result_register = &Result,
          .sink_context = &fixture,
          .sink = &Sink};
}

void ClearOriginal(void *opaque, void *guest, std::uint8_t *) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.clear_calls;
  fixture.slot = 0;
  static_cast<Guest *>(guest)->r3 = 0xC1EA0001;
}

void AssignmentOriginal(void *opaque, void *guest, std::uint8_t *base) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.outer_calls;
  camera_lifecycle::CaptureClearHelper(Ops(fixture, &ClearOriginal), guest,
                                       base, fixture.owner, 0x82291C18u, 7);
  fixture.slot = fixture.requested;
  static_cast<Guest *>(guest)->r3 = 0xA5510002;
}

void RetireOriginal(void *opaque, void *guest, std::uint8_t *base) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.outer_calls;
  camera_lifecycle::CaptureClearHelper(Ops(fixture, &ClearOriginal), guest,
                                       base, fixture.owner, 0x823223F0u, 7);
  static_cast<Guest *>(guest)->r3 = 0xBEEF0003;
}

void CreateOriginal(void *opaque, void *guest, std::uint8_t *) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.outer_calls;
  static_cast<Guest *>(guest)->r3 = fixture.owner;
  fixture.slot = 0;
}

void TestNestedAssignmentIsOneComposite() {
  // This proves adapter composition and register preservation when the helper
  // wrapper is entered. Generated strong-link binding remains a runtime gate.
  camera_lifecycle::ResetScopesForTest();
  Fixture fixture;
  fixture.slot = 0x2000;
  fixture.requested = 0x3000;
  camera_lifecycle::CaptureAssignment(
      Ops(fixture, &AssignmentOriginal), &fixture.guest, nullptr, fixture.owner,
      fixture.requested, camera_lifecycle::CallerRole::RoleC, 7);
  Check(fixture.outer_calls == 1 && fixture.clear_calls == 1);
  Check(fixture.guest.r3 == 0xA5510002 &&
        fixture.guest.r4 == 0x44556677);
  Check(fixture.records.size() == 1);
  const auto &record = fixture.records[0];
  Check(record.observation.kind == camera_lifecycle::OuterKind::Assignment);
  Check(record.observation.status ==
        camera_lifecycle::CompositionStatus::Complete);
  Check(record.observation.nested_clear_seen && record.pre.valid &&
        record.pre.value == 0x2000 && record.post.valid &&
        record.post.value == 0x3000 && record.requested == 0x3000);
}

void TestNestedRetirePublishesAfterOuter() {
  camera_lifecycle::ResetScopesForTest();
  Fixture fixture;
  fixture.slot = 0x4000;
  camera_lifecycle::CaptureLogicalRetire(
      Ops(fixture, &RetireOriginal), &fixture.guest, nullptr,
      camera_lifecycle::CallerRole::RoleA, 7);
  Check(fixture.outer_calls == 1 && fixture.clear_calls == 1);
  Check(fixture.guest.r3 == 0xBEEF0003 &&
        fixture.guest.r4 == 0x44556677);
  Check(fixture.records.size() == 1);
  const auto &record = fixture.records[0];
  Check(record.owner == fixture.owner && record.pre.valid &&
        record.pre.value == 0x4000 && record.post.valid &&
        record.post.value == 0);
  Check(record.observation.kind == camera_lifecycle::OuterKind::LogicalRetire &&
        record.observation.status ==
            camera_lifecycle::CompositionStatus::Complete);
}

void TestCreateAndOrphanClearRemainExplicit() {
  camera_lifecycle::ResetScopesForTest();
  Fixture fixture;
  camera_lifecycle::CaptureCreate(Ops(fixture, &CreateOriginal), &fixture.guest,
                                  nullptr, camera_lifecycle::CallerRole::RoleB,
                                  7);
  Check(fixture.records.size() == 1 &&
        fixture.records[0].owner == fixture.owner);
  Check(fixture.records[0].observation.postcondition_match);
  Check(fixture.guest.r3 == fixture.owner &&
        fixture.guest.r4 == 0x44556677);
  fixture.records.clear();
  fixture.owner = 0;
  camera_lifecycle::CaptureCreate(Ops(fixture, &CreateOriginal), &fixture.guest,
                                  nullptr,
                                  camera_lifecycle::CallerRole::RoleA, 7);
  Check(fixture.records.size() == 1 && fixture.records[0].owner == 0);
  Check(!fixture.records[0].observation.owner_present &&
        !fixture.records[0].observation.post_read_valid &&
        !fixture.records[0].observation.postcondition_match);
  fixture.records.clear();
  fixture.owner = 0x1000;
  fixture.slot = 0x5000;
  camera_lifecycle::CaptureClearHelper(Ops(fixture, &ClearOriginal),
                                       &fixture.guest, nullptr, fixture.owner,
                                       0x82396CBCu, 7);
  Check(fixture.records.size() == 1);
  Check(fixture.records[0].observation.status ==
        camera_lifecycle::CompositionStatus::OrphanClear);
  Check(fixture.records[0].observation.kind ==
        camera_lifecycle::OuterKind::StandaloneClear);
  Check(fixture.records[0].observation.clear_role ==
        camera_lifecycle::ClearRole::RoleI);
  Check(fixture.guest.r3 == 0xC1EA0001 &&
        fixture.guest.r4 == 0x44556677);
}
} // namespace

int main() {
  TestNestedAssignmentIsOneComposite();
  TestNestedRetirePublishesAfterOuter();
  TestCreateAndOrphanClearRemainExplicit();
}
