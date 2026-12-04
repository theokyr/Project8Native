#include "skater_lifetime_capture.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

namespace {
using namespace thps8::skater;

void Check(bool value, const char* message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct ReadAttempt {
  std::uint32_t address = 0;
  std::size_t size = 0;
  bool operator==(const ReadAttempt&) const = default;
};

struct Fixture {
  void* guest = nullptr;
  std::uint8_t* base = nullptr;
  std::vector<int> events;
  std::vector<ReadAttempt> reads;
  std::vector<std::uint32_t> values;
  int fail_read = 0;
  int original_calls = 0;
  int observations = 0;
  RegistryObservation observation{};
  PrivateRegistryEnvelope envelope{};
};

void Original(void* context, void* guest, std::uint8_t* base) {
  auto& fixture = *static_cast<Fixture*>(context);
  Check(guest == fixture.guest && base == fixture.base,
        "retail arguments are forwarded unchanged");
  ++fixture.original_calls;
  fixture.events.push_back(1);
}

bool Read(void* context, std::uint32_t address, void* destination,
          std::size_t size) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(2);
  fixture.reads.push_back({address, size});
  const auto index = fixture.reads.size();
  if (static_cast<int>(index) == fixture.fail_read) return false;
  Check(index <= fixture.values.size(), "fixture supplies every read value");
  const auto value = fixture.values[index - 1];
  const std::uint8_t bytes[4] = {
      static_cast<std::uint8_t>(value >> 24),
      static_cast<std::uint8_t>(value >> 16),
      static_cast<std::uint8_t>(value >> 8),
      static_cast<std::uint8_t>(value)};
  std::memcpy(destination, bytes, size);
  return true;
}

void Observe(void* context, RegistryObservation observation,
             PrivateRegistryEnvelope envelope) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(3);
  ++fixture.observations;
  fixture.observation = observation;
  fixture.envelope = envelope;
}

Fixture Make(std::vector<std::uint32_t> values) {
  static int guest;
  static std::uint8_t base;
  Fixture result;
  result.guest = &guest;
  result.base = &base;
  result.values = std::move(values);
  return result;
}

RegistryCaptureOps Ops(Fixture& fixture) {
  return {.original_context = &fixture,
          .original = &Original,
          .read_context = &fixture,
          .read = &Read,
          .observation_context = &fixture,
          .observe = &Observe};
}

void Capture(Fixture& fixture, RegistryCallerClass caller,
             std::uint32_t object = 0x20000000u,
             std::uint32_t requested = 0x55667788u) {
  CaptureRegistryOperationAfterOriginal(
      Ops(fixture), fixture.guest, fixture.base, 0x12345678u, object,
      requested, 0x1111u, caller);
}

void TestOrderBigEndianAndShapes() {
  auto attached = Make({0x12345678u, 0x55667788u, 0x30000000u,
                        0x40000000u});
  Capture(attached, RegistryCallerClass::FinalAttach);
  Check(attached.original_calls == 1 && attached.observations == 1,
        "retail and observer each run exactly once");
  Check(attached.events == std::vector<int>({1, 2, 2, 2, 2, 3}),
        "retail precedes the deterministic post-read sequence");
  Check(attached.reads ==
            std::vector<ReadAttempt>({{kRegistryManagerGlobal, 4},
                                      {0x2000014Cu, 4},
                                      {0x20000150u, 4},
                                      {0x20000154u, 4}}),
        "capture reads the recovered fields in fixed order");
  Check(attached.observation.manager_matches_global &&
            attached.observation.requested_key_matches_post &&
            attached.observation.post_links_valid &&
            attached.observation.link_shape == LinkShape::Attached &&
            attached.envelope.producer == 0x1111u &&
            attached.envelope.object == 0x20000000u &&
            attached.envelope.key == 0x55667788u &&
            attached.envelope.key_valid,
        "BE values classify attached structure and remain private");

  auto detached = Make({0x12345678u, 9u, 0x20000144u, 0x20000144u});
  Capture(detached, RegistryCallerClass::FinalDetach);
  Check(detached.observation.link_shape == LinkShape::Detached &&
            !detached.observation.requested_key_matches_post &&
            detached.envelope.key == 9u && detached.envelope.key_valid,
        "unregister captures a private post key and detached links");

  auto partial = Make({0x12345678u, 9u, 0x20000144u, 0x40000000u});
  Capture(partial, RegistryCallerClass::FinalDetach);
  Check(partial.observation.link_shape == LinkShape::Partial,
        "one self-link is explicitly partial");
}

void TestInvalidReadsAndOverflow() {
  for (int failed = 1; failed <= 4; ++failed) {
    auto fixture = Make({0x12345678u, 0x55667788u, 0x30000000u,
                         0x40000000u});
    fixture.fail_read = failed;
    Capture(fixture, RegistryCallerClass::RekeyInsert);
    Check(fixture.original_calls == 1 && fixture.observations == 1 &&
              fixture.events.front() == 1 && fixture.events.back() == 3,
          "failed reads still emit one post-retail partial observation");
    Check(fixture.observation.manager_global_valid == (failed != 1) &&
              fixture.observation.post_key_valid == (failed != 2) &&
              fixture.observation.post_links_valid ==
                  (failed != 3 && failed != 4),
          "validity identifies the failed field precisely");
  }

  auto overflow = Make({0x12345678u});
  Capture(overflow, RegistryCallerClass::FinalAttach,
          std::numeric_limits<std::uint32_t>::max() - 0x143u);
  Check(overflow.reads ==
            std::vector<ReadAttempt>{{kRegistryManagerGlobal, 4}} &&
            !overflow.observation.post_key_valid &&
            !overflow.observation.post_links_valid &&
            overflow.observation.link_shape == LinkShape::Unavailable,
        "overflow suppresses every unsafe object-relative read");

  auto null_identity = Make({0u});
  CaptureRegistryOperationAfterOriginal(
      Ops(null_identity), null_identity.guest, null_identity.base, 0, 0, 0,
      0x1111u, RegistryCallerClass::FinalAttach);
  Check(null_identity.reads ==
            std::vector<ReadAttempt>{{kRegistryManagerGlobal, 4}} &&
            !null_identity.observation.manager_matches_global &&
            !null_identity.observation.object_present &&
            !null_identity.observation.post_key_valid,
        "null manager and object cannot corroborate structure");

  auto null_links = Make({0x12345678u, 0x55667788u, 0u, 0u});
  Capture(null_links, RegistryCallerClass::FinalAttach);
  Check(null_links.observation.post_links_valid &&
            null_links.observation.link_shape == LinkShape::Partial,
        "null non-self links are not classified as attached");

  auto no_reader = Make({});
  auto ops = Ops(no_reader);
  ops.read = nullptr;
  CaptureRegistryOperationAfterOriginal(
      ops, no_reader.guest, no_reader.base, 1, 2, 3, 4,
      RegistryCallerClass::Unknown);
  Check(no_reader.original_calls == 1 && no_reader.observations == 1 &&
            no_reader.reads.empty() &&
            !no_reader.observation.manager_global_valid,
        "missing reader preserves retail and emits invalid structure");

  auto no_sink = Make({});
  auto no_sink_ops = Ops(no_sink);
  no_sink_ops.observe = nullptr;
  CaptureRegistryOperationAfterOriginal(
      no_sink_ops, no_sink.guest, no_sink.base, 1, 2, 3, 4,
      RegistryCallerClass::FinalAttach);
  Check(no_sink.events == std::vector<int>{1} && no_sink.reads.empty(),
        "missing sink avoids unnecessary guest reads");
}

}  // namespace

int main() {
  TestOrderBigEndianAndShapes();
  TestInvalidReadsAndOverflow();
  return 0;
}
