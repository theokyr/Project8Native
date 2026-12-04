#include "loading_screen_transition_capture.h"

#include <cstdlib>
#include <iostream>
#include <utility>
#include <vector>

namespace {

using namespace thps8::loading_screen;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct ReadAttempt {
  std::uint32_t address = 0;
  std::size_t size = 0;
  bool operator==(const ReadAttempt &) const = default;
};

struct Fixture {
  void *expected_guest_context = nullptr;
  std::uint8_t *expected_base = nullptr;
  std::vector<int> events;
  std::vector<ReadAttempt> reads;
  std::vector<std::uint8_t> values;
  int fail_read = 0;
  int original_calls = 0;
  int observations = 0;
  Observation observation{};
  BoundaryOwnerToken producer = 0;
};

void Original(void *context, void *guest_context, std::uint8_t *base) {
  auto &fixture = *static_cast<Fixture *>(context);
  Check(guest_context == fixture.expected_guest_context,
        "guest context is forwarded unchanged");
  Check(base == fixture.expected_base, "base is forwarded unchanged");
  ++fixture.original_calls;
  fixture.events.push_back(1);
}

bool Read(void *context, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &fixture = *static_cast<Fixture *>(context);
  fixture.events.push_back(2);
  fixture.reads.push_back({address, size});
  const auto read_number = static_cast<int>(fixture.reads.size());
  if (fixture.fail_read == read_number)
    return false;
  Check(size == 1 &&
            static_cast<std::size_t>(read_number) <= fixture.values.size(),
        "capture performs bounded U8 reads with fixture values");
  *static_cast<std::uint8_t *>(destination) = fixture.values[read_number - 1];
  return true;
}

void Observe(void *context, Observation observation,
             BoundaryOwnerToken producer) {
  auto &fixture = *static_cast<Fixture *>(context);
  fixture.events.push_back(3);
  ++fixture.observations;
  fixture.observation = observation;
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

Fixture MakeFixture(std::vector<std::uint8_t> values) {
  Fixture fixture;
  static int guest_context;
  static std::uint8_t base;
  fixture.expected_guest_context = &guest_context;
  fixture.expected_base = &base;
  fixture.values = std::move(values);
  return fixture;
}

void Capture(Fixture &fixture, Operation operation = Operation::Show,
             CallerClass caller = CallerClass::ScriptShow) {
  CaptureAfterOriginal(Ops(fixture), fixture.expected_guest_context,
                       fixture.expected_base, operation, caller, 0x1111u);
}

void TestOriginalFirstFixedReadsAndPointerFreeObservation() {
  auto fixture = MakeFixture({1});
  Capture(fixture);
  Check(fixture.original_calls == 1 && fixture.observations == 1,
        "original and sink are each called exactly once");
  Check(fixture.events == std::vector<int>({1, 2, 3}),
        "retail precedes the checked post-read and observation");
  Check(fixture.reads == std::vector<ReadAttempt>({{kActiveByteAddress, 1}}),
        "capture checks only the exact recovered active U8");
  Check(fixture.observation.operation == Operation::Show &&
            fixture.observation.caller == CallerClass::ScriptShow &&
            fixture.observation.active_valid &&
            fixture.observation.active_byte == 1 && fixture.producer == 0x1111u,
        "pointer-free observation retains only classified post-state");
}

void TestReadFailuresRemainExplicit() {
  auto failed = MakeFixture({0});
  failed.fail_read = 1;
  Capture(failed, Operation::Hide, CallerClass::ScriptHide);
  Check(failed.original_calls == 1 && failed.observations == 1 &&
            failed.events.front() == 1 && failed.events.back() == 3 &&
            !failed.observation.active_valid,
        "read failure cannot bypass retail or masquerade as a valid zero");

  auto fixture = MakeFixture({});
  auto ops = Ops(fixture);
  ops.read = nullptr;
  CaptureAfterOriginal(ops, fixture.expected_guest_context,
                       fixture.expected_base, Operation::Unknown,
                       CallerClass::Unknown, 0);
  Check(fixture.original_calls == 1 && fixture.reads.empty() &&
            fixture.observations == 1 && !fixture.observation.active_valid,
        "missing reader produces metadata with invalid post-state");
}

void TestMissingSinkAvoidsDiagnosticReads() {
  auto fixture = MakeFixture({});
  auto ops = Ops(fixture);
  ops.observe = nullptr;
  CaptureAfterOriginal(ops, fixture.expected_guest_context,
                       fixture.expected_base, Operation::Show,
                       CallerClass::InternalShow, 0x1111u);
  Check(fixture.original_calls == 1 && fixture.observations == 0 &&
            fixture.reads.empty() && fixture.events == std::vector<int>{1},
        "missing sink preserves retail and skips all diagnostic reads");
}

} // namespace

int main() {
  TestOriginalFirstFixedReadsAndPointerFreeObservation();
  TestReadFailuresRemainExplicit();
  TestMissingSinkAvoidsDiagnosticReads();
  return 0;
}
