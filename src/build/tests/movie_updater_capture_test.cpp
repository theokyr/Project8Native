#include "movie_updater_capture.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

namespace {

using namespace thps8::movie;

void Check(bool condition, const char* message) {
  if (!condition) {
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
  void* expected_guest_context = nullptr;
  std::uint8_t* expected_base = nullptr;
  std::vector<int> events;
  std::vector<ReadAttempt> reads;
  std::vector<std::uint64_t> values;
  int fail_read = 0;
  int original_calls = 0;
  int observations = 0;
  MovieUpdaterObservation observation{};
  BoundaryOwnerToken producer_owner = 0;
};

void Original(void* context, void* guest_context, std::uint8_t* base) {
  auto& fixture = *static_cast<Fixture*>(context);
  Check(guest_context == fixture.expected_guest_context,
        "guest context is forwarded unchanged");
  Check(base == fixture.expected_base, "base is forwarded unchanged");
  ++fixture.original_calls;
  fixture.events.push_back(1);
}

bool Read(void* context, std::uint32_t address, void* destination,
          std::size_t size) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(2);
  fixture.reads.push_back({address, size});
  const auto read_number = static_cast<int>(fixture.reads.size());
  if (read_number == fixture.fail_read) return false;
  Check(static_cast<std::size_t>(read_number) <= fixture.values.size(),
        "fixture supplies a value for each successful read");
  const auto value = fixture.values[read_number - 1];
  if (size == 4) {
    const std::uint8_t bytes[] = {
        static_cast<std::uint8_t>(value >> 24),
        static_cast<std::uint8_t>(value >> 16),
        static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value)};
    std::memcpy(destination, bytes, sizeof(bytes));
  } else {
    std::memcpy(destination, &value, size);
  }
  return true;
}

void Observe(void* context, MovieUpdaterObservation observation,
             BoundaryOwnerToken producer_owner) {
  auto& fixture = *static_cast<Fixture*>(context);
  fixture.events.push_back(3);
  ++fixture.observations;
  fixture.observation = observation;
  fixture.producer_owner = producer_owner;
}

MovieUpdaterCaptureOps Ops(Fixture& fixture) {
  return {.original_context = &fixture,
          .original = &Original,
          .read_context = &fixture,
          .read = &Read,
          .observation_context = &fixture,
          .observe = &Observe};
}

Fixture MakeFixture(std::vector<std::uint64_t> values) {
  Fixture fixture;
  static int guest_context;
  static std::uint8_t base;
  fixture.expected_guest_context = &guest_context;
  fixture.expected_base = &base;
  fixture.values = std::move(values);
  return fixture;
}

void Capture(Fixture& fixture, std::uint32_t owner = 0x12340000u) {
  CaptureMovieUpdaterAfterOriginal(
      Ops(fixture), fixture.expected_guest_context, fixture.expected_base,
      owner, 0x7Bu, 0x1111u, MovieCallerClass::MediaMovieUpdater);
}

void TestSuccessOrderingXboxBigEndianDecodeAndPointerFreeValues() {
  auto fixture = MakeFixture({0x11u, 0x22u, 0x33u, 0x20000000u,
                              0x44556677u, 0x30000000u});
  Capture(fixture);

  Check(fixture.original_calls == 1, "original is called exactly once");
  Check(fixture.events == std::vector<int>({1, 2, 2, 2, 2, 2, 2, 3}),
        "original precedes the fixed read sequence and observation");
  Check(fixture.reads ==
            std::vector<ReadAttempt>({
                {kMovieGlobalGateByte, 1},
                {0x1234020Cu, 1},
                {0x1234020Du, 1},
                {0x12340210u, 4},
                {0x20000064u, 4},
                {0x12340214u, 4},
            }),
        "the recovered guest fields use the deterministic bounded snapshot order");
  Check(fixture.reads[3] == ReadAttempt{0x12340210u, 4} &&
            fixture.reads[4] == ReadAttempt{0x20000064u, 4},
        "Xbox BE bytes 20 00 00 00 decode to 0x20000000 before the nested read");
  const auto& observation = fixture.observation;
  Check(fixture.observations == 1 &&
            observation.caller == MovieCallerClass::MediaMovieUpdater &&
            observation.caller_state_byte == 0x7Bu &&
            fixture.producer_owner == 0x1111u &&
            observation.global_gate_valid &&
            observation.global_gate_byte == 0x11u &&
            observation.enabled_valid && observation.enabled_byte == 0x22u &&
            observation.playing_latch_valid &&
            observation.playing_latch_byte == 0x33u &&
            observation.primary_present_valid &&
            observation.primary_present &&
            observation.primary_plus_64_word_valid &&
            observation.primary_plus_64_word == 0x44556677u &&
            observation.secondary_present_valid &&
            observation.secondary_present,
        "pointer-free observation preserves metadata and recovered values");
}

void TestAbsentPrimarySkipsConditionalRead() {
  auto fixture =
      MakeFixture({0x11u, 0x22u, 0x33u, 0u, 0x30000000u});
  Capture(fixture);
  Check(fixture.reads.size() == 5 &&
            fixture.reads[4] == ReadAttempt{0x12340214u, 4},
        "absent primary skips primary plus 0x64 and continues to secondary");
  Check(fixture.observation.primary_present_valid &&
            !fixture.observation.primary_present &&
            !fixture.observation.primary_plus_64_word_valid &&
            fixture.observation.secondary_present_valid,
        "conditional read validity remains explicit when primary is absent");
}

void TestReadFailuresEmitPartialObservations() {
  for (int failed_read = 1; failed_read <= 6; ++failed_read) {
    auto fixture = MakeFixture({0x11u, 0x22u, 0x33u, 0x20000000u,
                                0x44556677u, 0x30000000u});
    fixture.fail_read = failed_read;
    Capture(fixture);
    Check(fixture.original_calls == 1 && fixture.observations == 1,
          "each read failure still emits one partial observation");
    Check(!fixture.events.empty() && fixture.events.front() == 1 &&
              fixture.events.back() == 3,
          "original remains first and observation remains last");
    const auto& observation = fixture.observation;
    Check(observation.global_gate_valid == (failed_read != 1) &&
              observation.enabled_valid == (failed_read != 2) &&
              observation.playing_latch_valid == (failed_read != 3) &&
              observation.primary_present_valid == (failed_read != 4) &&
              observation.primary_plus_64_word_valid ==
                  (failed_read != 4 && failed_read != 5) &&
              observation.secondary_present_valid == (failed_read != 6),
          "only failed or dependent fields lose validity");
  }

  auto missing_reader = MakeFixture({});
  auto ops = Ops(missing_reader);
  ops.read = nullptr;
  CaptureMovieUpdaterAfterOriginal(
      ops, missing_reader.expected_guest_context, missing_reader.expected_base,
      0x12340000u, 0x6Au, 0, MovieCallerClass::Unknown);
  Check(missing_reader.original_calls == 1 && missing_reader.reads.empty() &&
            missing_reader.observations == 1 &&
            missing_reader.observation.caller == MovieCallerClass::Unknown &&
            missing_reader.observation.caller_state_byte == 0x6Au &&
            missing_reader.producer_owner == 0 &&
            !missing_reader.observation.global_gate_valid &&
            !missing_reader.observation.enabled_valid &&
            !missing_reader.observation.playing_latch_valid &&
            !missing_reader.observation.primary_present_valid &&
            !missing_reader.observation.secondary_present_valid,
        "missing reader emits metadata with every guest field invalid");
}

void TestMissingSinkAvoidsReads() {
  auto fixture = MakeFixture({});
  auto ops = Ops(fixture);
  ops.observe = nullptr;
  CaptureMovieUpdaterAfterOriginal(
      ops, fixture.expected_guest_context, fixture.expected_base,
      0x12340000u, 0x7Bu, 0x1111u,
      MovieCallerClass::MediaMovieUpdater);
  Check(fixture.original_calls == 1 && fixture.reads.empty() &&
            fixture.observations == 0 && fixture.events == std::vector<int>{1},
        "missing sink returns after original without performing guest reads");
}

void TestAddressOverflowProducesPartialValidity() {
  auto owner_overflow = MakeFixture({0x11u});
  Capture(owner_overflow,
          std::numeric_limits<std::uint32_t>::max() - 0x20Bu);
  Check(owner_overflow.reads ==
            std::vector<ReadAttempt>{{kMovieGlobalGateByte, 1}} &&
            owner_overflow.observations == 1 &&
            owner_overflow.observation.global_gate_valid &&
            !owner_overflow.observation.enabled_valid &&
            !owner_overflow.observation.playing_latch_valid &&
            !owner_overflow.observation.primary_present_valid &&
            !owner_overflow.observation.secondary_present_valid,
        "owner member overflow skips unsafe reads but emits partial evidence");

  auto primary_overflow =
      MakeFixture({0x11u, 0x22u, 0x33u,
                   std::numeric_limits<std::uint32_t>::max() - 0x63u,
                   0x30000000u});
  Capture(primary_overflow);
  Check(primary_overflow.reads.size() == 5 &&
            primary_overflow.reads.back() == ReadAttempt{0x12340214u, 4} &&
            primary_overflow.observation.primary_present_valid &&
            primary_overflow.observation.primary_present &&
            !primary_overflow.observation.primary_plus_64_word_valid &&
            primary_overflow.observation.secondary_present_valid,
        "primary plus 0x64 overflow skips only the nested read");
}

}  // namespace

int main() {
  TestSuccessOrderingXboxBigEndianDecodeAndPointerFreeValues();
  TestAbsentPrimarySkipsConditionalRead();
  TestReadFailuresEmitPartialObservations();
  TestMissingSinkAvoidsReads();
  TestAddressOverflowProducesPartialValidity();
  return 0;
}
