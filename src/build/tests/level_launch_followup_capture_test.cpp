#include "level_launch_followup_capture.h"

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace thps8::level_launch_followup;

void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct ReadStep {
  std::uint32_t address = 0;
  std::uint32_t value = 0;
  std::size_t size = 4;
  bool available = true;
  bool throws = false;
};

struct Fixture {
  void *guest = nullptr;
  std::uint8_t *base = nullptr;
  std::vector<ReadStep> reads;
  std::vector<int> events;
  std::size_t next_read = 0;
  int originals = 0;
  int observations = 0;
  bool throw_original = false;
  bool throw_sink = false;
  bool block_original = false;
  bool original_entered = false;
  bool release_original = false;
  Observation observation{};
  CaptureCounters counters;
  std::mutex mutex;
  std::condition_variable condition;

  Fixture() {
    static int guest_storage;
    static std::uint8_t base_storage;
    guest = &guest_storage;
    base = &base_storage;
  }
  Fixture(std::uint32_t request, std::uint32_t stored, std::uint8_t flag)
      : Fixture() {
    for (int snapshot = 0; snapshot < 2; ++snapshot) {
      for (int pass = 0; pass < 2; ++pass) {
        reads.push_back({kManagerGlobalAddress, 0x20000000u, 4});
        reads.push_back({0x20000098u, request, 4});
        reads.push_back({0x2000009Cu, stored, 4});
        reads.push_back({0x2000003Du, flag, 1});
      }
    }
  }
};

Fixture StableFixture(std::uint32_t request = 0xA1B2C3D4u,
                      std::uint32_t stored = 0xA1B2C3D4u,
                      std::uint8_t flag = 1) {
  return Fixture{request, stored, flag};
}

void Original(void *context, void *guest, std::uint8_t *base) {
  auto &fixture = *static_cast<Fixture *>(context);
  Check(guest == fixture.guest && base == fixture.base,
        "retail arguments are forwarded unchanged");
  fixture.events.push_back(2);
  ++fixture.originals;
  if (fixture.throw_original)
    throw std::runtime_error("retail");
  if (fixture.block_original) {
    std::unique_lock lock(fixture.mutex);
    fixture.original_entered = true;
    fixture.condition.notify_all();
    fixture.condition.wait(lock, [&] { return fixture.release_original; });
  }
}

bool Read(void *context, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &fixture = *static_cast<Fixture *>(context);
  fixture.events.push_back(fixture.originals == 0 ? 1 : 3);
  Check(fixture.next_read < fixture.reads.size(),
        "fixture supplies every checked read");
  const auto &step = fixture.reads[fixture.next_read++];
  Check(address == step.address && size == step.size,
        "capture follows global then manager-field pass order");
  if (step.throws)
    throw std::runtime_error("diagnostic read");
  if (!step.available)
    return false;
  if (size == 1) {
    *static_cast<std::uint8_t *>(destination) =
        static_cast<std::uint8_t>(step.value);
  } else {
    const std::uint8_t bytes[4] = {static_cast<std::uint8_t>(step.value >> 24),
                                   static_cast<std::uint8_t>(step.value >> 16),
                                   static_cast<std::uint8_t>(step.value >> 8),
                                   static_cast<std::uint8_t>(step.value)};
    std::memcpy(destination, bytes, sizeof(bytes));
  }
  return true;
}

void Observe(void *context, Observation observation, BoundaryOwnerToken token) {
  auto &fixture = *static_cast<Fixture *>(context);
  Check(token == 0x1111u, "private producer token is forwarded only to sink");
  fixture.events.push_back(4);
  ++fixture.observations;
  fixture.observation = observation;
  if (fixture.throw_sink)
    throw std::runtime_error("sink");
}

CaptureOps Ops(Fixture &fixture) {
  return {.original_context = &fixture,
          .original = &Original,
          .read_context = &fixture,
          .read = &Read,
          .observation_context = &fixture,
          .observe = &Observe,
          .counters = &fixture.counters};
}

void Capture(Fixture &fixture) {
  CaptureAroundOriginal(Ops(fixture), fixture.guest, fixture.base, 0x1111u);
}

void TestStableRawSnapshotsAndStructuralCorrelation() {
  auto fixture = StableFixture();
  Capture(fixture);
  Check(fixture.originals == 1 && fixture.observations == 1 &&
            fixture.next_read == 16,
        "two complete pre and post passes surround retail exactly once");
  for (const auto *snapshot :
       {&fixture.observation.pre, &fixture.observation.post}) {
    Check(snapshot->coherent_state == ReadState::Stable &&
              snapshot->manager_global_state == ReadState::Stable &&
              snapshot->manager_class == ManagerClass::Usable &&
              snapshot->request_token_state == ReadState::Stable &&
              snapshot->stored_request_state == ReadState::Stable &&
              snapshot->launch_flag_state == ReadState::Stable &&
              snapshot->request_token == 0xA1B2C3D4u &&
              snapshot->stored_request == 0xA1B2C3D4u &&
              snapshot->launch_flag_byte == 1 && snapshot->TokensCorrelate(),
          "stable snapshot retains raw opaque values and correlation only");
  }
  Check(fixture.counters.SnapshotCounters().Balanced(),
        "normal capture accounting balances");
  Check(fixture.observation.manager_relation == ManagerRelation::Same,
        "stable pre/post manager identity is reduced without exposing it");
}

void TestTokenMismatchIsStructuralOnly() {
  auto fixture = StableFixture(1, 2, 7);
  Capture(fixture);
  Check(fixture.observation.pre.coherent_state == ReadState::Stable &&
            fixture.observation.pre.request_token == 1 &&
            fixture.observation.pre.stored_request == 2 &&
            fixture.observation.pre.launch_flag_byte == 7 &&
            !fixture.observation.pre.TokensCorrelate(),
        "raw stable mismatch is retained without semantic completion label");
}

void TestStableManagerChangeIsReducedWithoutPointerExposure() {
  auto fixture = StableFixture();
  for (std::size_t index = 8; index < 16; index += 4) {
    fixture.reads[index].value = 0x30000000u;
    fixture.reads[index + 1].address = 0x30000098u;
    fixture.reads[index + 2].address = 0x3000009Cu;
    fixture.reads[index + 3].address = 0x3000003Du;
  }
  Capture(fixture);
  Check(fixture.observation.pre.coherent_state == ReadState::Stable &&
            fixture.observation.post.coherent_state == ReadState::Stable &&
            fixture.observation.manager_relation == ManagerRelation::Changed,
        "stable pre/post manager change is reduced to a pointer-free relation");
}

void TestTornAndUnavailableSnapshots() {
  auto torn = StableFixture();
  torn.reads[5].value = 0x55667788u;
  Capture(torn);
  Check(torn.observation.pre.request_token_state == ReadState::Torn &&
            torn.observation.pre.coherent_state == ReadState::Torn &&
            !torn.observation.pre.TokensCorrelate(),
        "cross-pass field change tears the complete snapshot");

  auto manager_torn = StableFixture();
  manager_torn.reads[4].value = 0x30000000u;
  manager_torn.reads[5].address = 0x30000098u;
  manager_torn.reads[6].address = 0x3000009Cu;
  manager_torn.reads[7].address = 0x3000003Du;
  Capture(manager_torn);
  Check(manager_torn.observation.pre.manager_global_state == ReadState::Torn &&
            manager_torn.observation.pre.coherent_state == ReadState::Torn,
        "global manager change tears the complete snapshot without exposure");

  auto unavailable = StableFixture();
  unavailable.reads[2].available = false;
  Capture(unavailable);
  Check(unavailable.observation.pre.stored_request_state ==
                ReadState::Unavailable &&
            unavailable.observation.pre.coherent_state ==
                ReadState::Unavailable,
        "one failed field fails the complete snapshot closed");
}

void TestManagerClassesSuppressRelativeReads() {
  for (const auto [manager, expected] :
       {std::pair{0u, ManagerClass::Null},
        std::pair{0x20000001u, ManagerClass::Misaligned},
        std::pair{0xFFFFFFFCu, ManagerClass::AddressOverflow}}) {
    Fixture fixture;
    fixture.reads = {{kManagerGlobalAddress, manager, 4},
                     {kManagerGlobalAddress, manager, 4},
                     {kManagerGlobalAddress, manager, 4},
                     {kManagerGlobalAddress, manager, 4}};
    Capture(fixture);
    Check(
        fixture.observation.pre.manager_class == expected &&
            fixture.observation.post.manager_class == expected &&
            fixture.next_read == 4 &&
            fixture.observation.pre.coherent_state == ReadState::Unavailable,
        "invalid manager class is pointer-free and suppresses relative reads");
  }
}

void TestCallbackFaultContainmentAndRetailPropagation() {
  auto read_fault = StableFixture();
  read_fault.reads[2].throws = true;
  Capture(read_fault);
  Check(read_fault.originals == 1 && read_fault.observations == 1 &&
            read_fault.counters.SnapshotCounters().diagnostic_read_faults == 1,
        "diagnostic read exception is contained and counted");

  auto sink_fault = StableFixture();
  sink_fault.throw_sink = true;
  Capture(sink_fault);
  Check(sink_fault.originals == 1 &&
            sink_fault.counters.SnapshotCounters().sink_faults == 1,
        "sink exception is contained after retail return");

  auto retail_fault = StableFixture();
  retail_fault.throw_original = true;
  bool propagated = false;
  try {
    Capture(retail_fault);
  } catch (const std::runtime_error &) {
    propagated = true;
  }
  const auto counters = retail_fault.counters.SnapshotCounters();
  Check(propagated && retail_fault.originals == 1 &&
            retail_fault.observations == 0 && retail_fault.next_read == 8 &&
            counters.faults == 1 && counters.returns == 0 &&
            counters.Balanced(),
        "retail fault propagates without post snapshot or observation");
}

void TestNullDiagnosticsAndLiveInflightAccounting() {
  Fixture no_diagnostics;
  auto ops = Ops(no_diagnostics);
  ops.read = nullptr;
  ops.observe = nullptr;
  CaptureAroundOriginal(ops, no_diagnostics.guest, no_diagnostics.base,
                        0x1111u);
  Check(no_diagnostics.originals == 1 && no_diagnostics.next_read == 0 &&
            no_diagnostics.counters.SnapshotCounters().Balanced(),
        "null reader and sink still call retail exactly once");

  auto blocked = StableFixture();
  blocked.block_original = true;
  std::thread worker([&] { Capture(blocked); });
  {
    std::unique_lock lock(blocked.mutex);
    blocked.condition.wait(lock, [&] { return blocked.original_entered; });
  }
  const auto live = blocked.counters.SnapshotCounters();
  Check(live.entries == 1 && live.original_calls == 1 && live.returns == 0 &&
            live.faults == 0 && live.inflight == 1 && live.Balanced(),
        "live accounting balances while retail is blocked");
  {
    std::lock_guard lock(blocked.mutex);
    blocked.release_original = true;
  }
  blocked.condition.notify_all();
  worker.join();
  Check(blocked.counters.SnapshotCounters().Balanced() &&
            blocked.counters.SnapshotCounters().inflight == 0,
        "terminal accounting balances after normal return");
}

} // namespace

int main() {
  TestStableRawSnapshotsAndStructuralCorrelation();
  TestTokenMismatchIsStructuralOnly();
  TestStableManagerChangeIsReducedWithoutPointerExposure();
  TestTornAndUnavailableSnapshots();
  TestManagerClassesSuppressRelativeReads();
  TestCallbackFaultContainmentAndRetailPropagation();
  TestNullDiagnosticsAndLiveInflightAccounting();
  return 0;
}
