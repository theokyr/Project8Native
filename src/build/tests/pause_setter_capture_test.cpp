#include "pause_setter_capture.h"
#include "pause_state_reader.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {

using namespace thps8::pause;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  void* expected_guest_context = nullptr;
  std::uint8_t* expected_base = nullptr;
  std::vector<int> events;
  std::vector<std::uint32_t> addresses;
  int fail_read = 0;
  int reads = 0;
  int original_calls = 0;
  int observations = 0;
  PauseSetterObservation observation{};
};

void Original(void* context, void* guest_context, std::uint8_t* base) {
  auto& fixture = *static_cast<Fixture*>(context);
  Check(guest_context == fixture.expected_guest_context,
        "guest context is forwarded unchanged");
  Check(base == fixture.expected_base, "base is forwarded unchanged");
  ++fixture.original_calls;
  fixture.events.push_back(1);
}

bool Read(void* context, std::uint32_t address, std::uint8_t* value) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(2);
  fixture.addresses.push_back(address);
  ++fixture.reads;
  if (fixture.reads == fixture.fail_read) return false;
  *value = fixture.reads == 1 ? 0x5Au : 0xA5u;
  return true;
}

void Observe(void* context, PauseSetterObservation observation) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(3);
  ++fixture.observations;
  fixture.observation = observation;
}

PauseSetterCaptureOps Ops(Fixture& fixture) {
  return {.original_context = &fixture,
          .original = &Original,
          .read_context = &fixture,
          .read = &Read,
          .observation_context = &fixture,
          .observe = &Observe};
}

Fixture MakeFixture() {
  Fixture fixture;
  static int guest_context;
  static std::uint8_t base;
  fixture.expected_guest_context = &guest_context;
  fixture.expected_base = &base;
  return fixture;
}

void TestSuccessOrderingAndValues() {
  auto fixture = MakeFixture();
  CapturePauseSetterAfterOriginal(Ops(fixture), fixture.expected_guest_context,
                                  fixture.expected_base, 0x12340000u, 0x7Bu,
                                  PauseCallerClass::PauseGame);
  Check(fixture.original_calls == 1, "original is called exactly once");
  Check(fixture.events == std::vector<int>({1, 2, 2, 3}),
        "original precedes reads and observation");
  Check(fixture.addresses ==
            std::vector<std::uint32_t>({thps8::state::kPauseStateByte,
                                        0x12340018u}),
        "the two exact guest addresses are read");
  Check(fixture.observations == 1, "success emits one observation");
  Check(fixture.observation.caller == PauseCallerClass::PauseGame &&
            fixture.observation.requested_low_byte == 0x7Bu &&
            fixture.observation.global_byte == 0x5Au &&
            fixture.observation.owner_plus_18_byte == 0xA5u,
        "observation preserves metadata and captured bytes");
}

void TestReadFailuresEmitNothing() {
  for (int failed_read : {1, 2}) {
    auto fixture = MakeFixture();
    fixture.fail_read = failed_read;
    CapturePauseSetterAfterOriginal(
        Ops(fixture), fixture.expected_guest_context, fixture.expected_base,
        0x2000u, 1u, PauseCallerClass::UnPauseGame);
    Check(fixture.original_calls == 1, "read failure still calls original once");
    Check(fixture.observations == 0,
          "either read failure emits no observation");
    Check(!fixture.events.empty() && fixture.events.front() == 1,
          "original remains first on read failure");
  }
}

void TestUnavailableCallbacksAndOverflowFailClosed() {
  auto missing_read = MakeFixture();
  auto missing_read_ops = Ops(missing_read);
  missing_read_ops.read = nullptr;
  CapturePauseSetterAfterOriginal(missing_read_ops,
                                  missing_read.expected_guest_context,
                                  missing_read.expected_base, 0x2000u, 1u,
                                  PauseCallerClass::PauseGame);
  Check(missing_read.original_calls == 1 && missing_read.observations == 0,
        "missing reader fails closed after original");

  auto missing_sink = MakeFixture();
  auto missing_sink_ops = Ops(missing_sink);
  missing_sink_ops.observe = nullptr;
  CapturePauseSetterAfterOriginal(missing_sink_ops,
                                  missing_sink.expected_guest_context,
                                  missing_sink.expected_base, 0x2000u, 1u,
                                  PauseCallerClass::PauseGame);
  Check(missing_sink.original_calls == 1 && missing_sink.reads == 0 &&
            missing_sink.observations == 0,
        "missing sink fails closed without reading");

  auto overflow = MakeFixture();
  CapturePauseSetterAfterOriginal(
      Ops(overflow), overflow.expected_guest_context, overflow.expected_base,
      std::numeric_limits<std::uint32_t>::max() - 0x17u, 1u,
      PauseCallerClass::PauseGame);
  Check(overflow.original_calls == 1 && overflow.reads == 0 &&
            overflow.observations == 0,
        "owner plus 0x18 overflow fails closed without reading");
}

}  // namespace

int main() {
  TestSuccessOrderingAndValues();
  TestReadFailuresEmitNothing();
  TestUnavailableCallbacksAndOverflowFailClosed();
  return 0;
}
