#include "camera_registry_producer_capture.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace thps8::camera_registry_producer;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Guest {
  std::uint32_t r3 = 0x11111111u;
  std::uint32_t r4 = 0x22222222u;
};

struct Fixture {
  std::vector<int> events;
  std::uint32_t expected_address = 0x1000u;
  std::array<std::uint8_t, 4> owner_word{0x11, 0x22, 0x33, 0x44};
  std::array<std::uint8_t, 4> slot_word{0, 0, 0, 0};
  bool owner_readable = true;
  bool slot_readable = true;
  int original_calls = 0;
  int read_calls = 0;
  int observations = 0;
  Observation observation{};
  std::uint32_t private_owner = 0;
  BoundaryOwnerToken producer = 0;
};

void Original(void *context, void *guest_context, std::uint8_t *) {
  auto &fixture = *static_cast<Fixture *>(context);
  ++fixture.original_calls;
  fixture.events.push_back(1);
  auto &guest = *static_cast<Guest *>(guest_context);
  guest.r3 = 0xAABBCCDDu;
  guest.r4 = 0x55667788u;
}

bool Read(void *context, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &fixture = *static_cast<Fixture *>(context);
  ++fixture.read_calls;
  fixture.events.push_back(2);
  Check(size == 4, "checked reads remain one BE U32");
  const bool owner_read = address == fixture.expected_address;
  const std::uint32_t expected_owner =
      (static_cast<std::uint32_t>(fixture.owner_word[0]) << 24) |
      (static_cast<std::uint32_t>(fixture.owner_word[1]) << 16) |
      (static_cast<std::uint32_t>(fixture.owner_word[2]) << 8) |
      static_cast<std::uint32_t>(fixture.owner_word[3]);
  const bool slot_read =
      expected_owner <= std::numeric_limits<std::uint32_t>::max() - 0x24u &&
      address == expected_owner + 0x24u;
  Check(owner_read || slot_read,
        "checked reads target descriptor plus zero or owner plus 0x24");
  if ((owner_read && !fixture.owner_readable) ||
      (slot_read && !fixture.slot_readable))
    return false;
  const auto &word = owner_read ? fixture.owner_word : fixture.slot_word;
  auto *bytes = static_cast<std::uint8_t *>(destination);
  for (std::size_t index = 0; index < word.size(); ++index)
    bytes[index] = word[index];
  return true;
}

void Observe(void *context, Observation observation,
             std::uint32_t private_owner, BoundaryOwnerToken producer) {
  auto &fixture = *static_cast<Fixture *>(context);
  ++fixture.observations;
  fixture.events.push_back(3);
  fixture.observation = observation;
  fixture.private_owner = private_owner;
  fixture.producer = producer;
}

CaptureOps Ops(Fixture &fixture) {
  return {.original_context = &fixture,
          .original = &Original,
          .read_context = &fixture,
          .read = &Read,
          .observation_context = &fixture,
          .observe = &Observe};
}

void TestExactCallerMap() {
  Check(ClassifyCaller(0x82323164u) == Caller::CanonicalCreate,
        "canonical LR maps exactly");
  Check(ClassifyCaller(0x8232374Cu) == Caller::SetupPrimary,
        "primary setup LR maps exactly");
  Check(ClassifyCaller(0x82323804u) == Caller::SetupSecondary,
        "secondary setup LR maps exactly");
  Check(ClassifyCaller(0x82323C50u) == Caller::Config,
        "config LR maps exactly");
  Check(ClassifyCaller(0) == Caller::Unknown &&
            ClassifyCaller(0x82323160u) == Caller::Unknown &&
            ClassifyCaller(0x82323C54u) == Caller::Unknown,
        "all non-exact LRs remain unknown");
}

void TestCaptureOrderOwnerAndRegisters() {
  Fixture fixture;
  Guest guest;
  CaptureRegistryProducer(Ops(fixture), &guest, nullptr,
                          fixture.expected_address, Caller::SetupPrimary,
                          0xABCDEFu);
  Check(fixture.events == std::vector<int>({1, 2, 2, 3}),
        "retail/owner-read/slot-read/sink order is exact");
  Check(fixture.original_calls == 1 && fixture.read_calls == 2 &&
            fixture.observations == 1,
        "retail and sink execute once around both checked reads");
  Check(fixture.private_owner == 0x11223344u &&
            fixture.producer == 0xABCDEFu,
        "BE owner and producer remain private sink data");
  Check(fixture.observation.caller == Caller::SetupPrimary &&
            fixture.observation.descriptor_present &&
            fixture.observation.post_read_valid &&
            fixture.observation.owner_present &&
            fixture.observation.slot_read_valid &&
            fixture.observation.slot_zero,
        "public observation contains only structural evidence");
  Check(guest.r3 == 0xAABBCCDDu && guest.r4 == 0x55667788u,
        "retail register results are preserved");
}

void TestUnavailableInputs() {
  for (const std::uintptr_t descriptor :
       {std::uintptr_t{0},
        static_cast<std::uintptr_t>(std::numeric_limits<std::uint32_t>::max()) +
            1u}) {
    Fixture fixture;
    Guest guest;
    auto ops = Ops(fixture);
    if (descriptor != 0)
      ops.read = nullptr;
    CaptureRegistryProducer(ops, &guest, nullptr, descriptor, Caller::Config,
                            7);
    Check(fixture.original_calls == 1 && fixture.read_calls == 0 &&
              fixture.observations == 1 &&
              fixture.observation.descriptor_present == (descriptor != 0) &&
              !fixture.observation.post_read_valid &&
              !fixture.observation.owner_present &&
              fixture.private_owner == 0,
          "null and unavailable descriptors fail closed");
  }

  Fixture unreadable;
  unreadable.owner_readable = false;
  Guest guest;
  CaptureRegistryProducer(Ops(unreadable), &guest, nullptr,
                          unreadable.expected_address, Caller::CanonicalCreate,
                          8);
  Check(unreadable.original_calls == 1 && unreadable.read_calls == 1 &&
            !unreadable.observation.post_read_valid &&
            !unreadable.observation.owner_present &&
            unreadable.private_owner == 0,
        "failed checked read remains unavailable");

  Fixture null_owner;
  null_owner.owner_word = {0, 0, 0, 0};
  CaptureRegistryProducer(Ops(null_owner), &guest, nullptr,
                          null_owner.expected_address, Caller::SetupSecondary,
                          9);
  Check(null_owner.observation.post_read_valid &&
            !null_owner.observation.owner_present &&
            !null_owner.observation.slot_read_valid &&
            !null_owner.observation.slot_zero && null_owner.read_calls == 1 &&
            null_owner.private_owner == 0,
        "readable null owner is distinguished from unreadable evidence");
}

void TestSlotEvidence() {
  Fixture nonzero;
  nonzero.slot_word = {0xDE, 0xAD, 0xBE, 0xEF};
  Guest guest;
  CaptureRegistryProducer(Ops(nonzero), &guest, nullptr,
                          nonzero.expected_address, Caller::Config, 11);
  Check(nonzero.observation.slot_read_valid &&
            !nonzero.observation.slot_zero && nonzero.read_calls == 2,
        "readable nonzero owner slot is structural nonzero evidence");

  Fixture unreadable;
  unreadable.slot_readable = false;
  CaptureRegistryProducer(Ops(unreadable), &guest, nullptr,
                          unreadable.expected_address, Caller::Config, 12);
  Check(unreadable.observation.post_read_valid &&
            unreadable.observation.owner_present &&
            !unreadable.observation.slot_read_valid &&
            !unreadable.observation.slot_zero && unreadable.read_calls == 2,
        "unreadable owner slot fails closed after a valid owner read");

  Fixture overflow;
  overflow.owner_word = {0xFF, 0xFF, 0xFF, 0xF0};
  CaptureRegistryProducer(Ops(overflow), &guest, nullptr,
                          overflow.expected_address, Caller::Config, 13);
  Check(overflow.observation.post_read_valid &&
            overflow.observation.owner_present &&
            !overflow.observation.slot_read_valid &&
            !overflow.observation.slot_zero && overflow.read_calls == 1,
        "owner slot address overflow fails closed without a wrapped read");
}

void TestMissingSinkStillCallsRetailOnce() {
  Fixture fixture;
  Guest guest;
  auto ops = Ops(fixture);
  ops.observe = nullptr;
  CaptureRegistryProducer(ops, &guest, nullptr, fixture.expected_address,
                          Caller::Unknown, 10);
  Check(fixture.original_calls == 1 && fixture.read_calls == 0 &&
            fixture.observations == 0 && fixture.events == std::vector<int>{1},
        "missing sink preserves retail and skips diagnostics");
  Check(guest.r3 == 0xAABBCCDDu && guest.r4 == 0x55667788u,
        "adapter does not overwrite retail registers without a sink");
}
} // namespace

int main() {
  TestExactCallerMap();
  TestCaptureOrderOwnerAndRegisters();
  TestUnavailableInputs();
  TestSlotEvidence();
  TestMissingSinkStillCallsRetailOnce();
  return 0;
}
