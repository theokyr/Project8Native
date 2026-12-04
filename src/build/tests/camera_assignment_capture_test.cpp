#include "camera_assignment_capture.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace thps8::camera_assignment;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  std::vector<int> events;
  std::vector<std::array<std::uint8_t, 4>> words;
  std::vector<std::uint32_t> addresses;
  int failed_read = 0;
  int original_calls = 0;
  int observations = 0;
  Observation observation{};
  BoundaryOwnerToken producer = 0;
};

void Original(void *context, void *, std::uint8_t *) {
  auto &fixture = *static_cast<Fixture *>(context);
  ++fixture.original_calls;
  fixture.events.push_back(1);
}

bool Read(void *context, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &fixture = *static_cast<Fixture *>(context);
  fixture.events.push_back(2);
  fixture.addresses.push_back(address);
  const auto index = fixture.addresses.size() - 1;
  if (fixture.failed_read == static_cast<int>(index + 1))
    return false;
  Check(size == 4 && index < fixture.words.size(), "bounded U32 read");
  auto *bytes = static_cast<std::uint8_t *>(destination);
  for (std::size_t byte = 0; byte < 4; ++byte)
    bytes[byte] = fixture.words[index][byte];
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

std::array<std::uint8_t, 4> Be(std::uint32_t value) {
  return {static_cast<std::uint8_t>(value >> 24),
          static_cast<std::uint8_t>(value >> 16),
          static_cast<std::uint8_t>(value >> 8),
          static_cast<std::uint8_t>(value)};
}

Observation Capture(std::uint32_t pre, std::uint32_t requested,
                    std::uint32_t post) {
  Fixture fixture{.words = {Be(pre), Be(post)}};
  CaptureAssignmentInterval(Ops(fixture), nullptr, nullptr, 0x1000u, requested,
                            CallerClass::PathA, 0x1111u);
  Check(fixture.events == std::vector<int>({2, 1, 2, 3}),
        "pre/original/post/sink order is exact");
  Check(fixture.addresses == std::vector<std::uint32_t>({0x1024u, 0x1024u}),
        "both checked reads target owner plus 0x24");
  Check(fixture.original_calls == 1 && fixture.observations == 1 &&
            fixture.producer == 0x1111u,
        "retail and sink counts are exact");
  return fixture.observation;
}

void TestBigEndianAndFourCandidates() {
  const auto attach = Capture(0, 0x11223344u, 0x11223344u);
  Check(attach.kind == CandidateKind::CandidateAttach && attach.owner_present &&
            attach.requested_present,
        "BE decoded zero-to-value interval is candidate attach");
  Check(Capture(0x11223344u, 0, 0).kind == CandidateKind::CandidateDetach,
        "value-to-zero interval is candidate detach");
  Check(Capture(0x11223344u, 0x55667788u, 0x55667788u).kind ==
            CandidateKind::CandidateReplace,
        "distinct values form candidate replace");
  const auto same_nonzero = Capture(0x11223344u, 0x11223344u, 0x11223344u);
  const auto same_zero = Capture(0, 0, 0);
  Check(same_nonzero.kind == CandidateKind::CandidateUnchanged &&
            same_nonzero.owner_present && same_nonzero.requested_present &&
            same_zero.kind == CandidateKind::CandidateUnchanged &&
            same_zero.owner_present && !same_zero.requested_present,
        "zero and nonzero unchanged intervals remain distinguishable");
}

void TestInvalidAddressesAndReads() {
  for (const auto owner :
       {0u, std::numeric_limits<std::uint32_t>::max() - 0x23u}) {
    Fixture fixture;
    CaptureAssignmentInterval(Ops(fixture), nullptr, nullptr, owner, 1,
                              CallerClass::PathB, 0x1111u);
    Check(fixture.original_calls == 1 && fixture.addresses.empty() &&
              fixture.observation.kind == CandidateKind::Unavailable &&
              !fixture.observation.pre_read_valid &&
              !fixture.observation.post_read_valid &&
              fixture.observation.owner_present == (owner != 0) &&
              fixture.observation.requested_present,
          "zero and overflowing owners remain unavailable");
  }

  for (int failed : {1, 2}) {
    Fixture fixture{.words = {Be(1), Be(2)}, .failed_read = failed};
    CaptureAssignmentInterval(Ops(fixture), nullptr, nullptr, 0x1000u, 2,
                              CallerClass::PathC, 0x1111u);
    Check(fixture.original_calls == 1 && fixture.addresses.size() == 2 &&
              fixture.observation.kind == CandidateKind::Unavailable,
          "either failed checked read leaves interval unavailable");
  }

  Fixture mismatch{.words = {Be(1), Be(3)}};
  CaptureAssignmentInterval(Ops(mismatch), nullptr, nullptr, 0x1000u, 2,
                            CallerClass::PathA, 0x1111u);
  Check(!mismatch.observation.retail_postcondition_match &&
            mismatch.observation.kind == CandidateKind::Unavailable,
        "postcondition mismatch is explicit and unavailable");
}

void TestMissingReaderAndSink() {
  Fixture reader;
  auto reader_ops = Ops(reader);
  reader_ops.read = nullptr;
  CaptureAssignmentInterval(reader_ops, nullptr, nullptr, 0x1000u, 2,
                            CallerClass::PathA, 0x1111u);
  Check(reader.original_calls == 1 && reader.observations == 1 &&
            reader.addresses.empty() &&
            reader.observation.kind == CandidateKind::Unavailable,
        "missing reader preserves retail and emits unavailable metadata");

  Fixture sink;
  auto sink_ops = Ops(sink);
  sink_ops.observe = nullptr;
  CaptureAssignmentInterval(sink_ops, nullptr, nullptr, 0x1000u, 2,
                            CallerClass::PathA, 0x1111u);
  Check(sink.original_calls == 1 && sink.observations == 0 &&
            sink.addresses.empty() && sink.events == std::vector<int>{1},
        "missing sink skips diagnostic reads and preserves retail");
}
} // namespace

int main() {
  TestBigEndianAndFourCandidates();
  TestInvalidAddressesAndReads();
  TestMissingReaderAndSink();
  return 0;
}
