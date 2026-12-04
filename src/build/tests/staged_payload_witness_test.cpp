#if __has_include(<rex/graphics/staged_payload_witness.h>)
#include <rex/graphics/staged_payload_witness.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using rex::graphics::StagedPayloadWitness;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "staged_payload_witness_test: " << message << '\n';
    std::exit(1);
  }
}

void Missing(const StagedPayloadWitness& witness, uint32_t base, uint32_t size,
             uint64_t serial, uint64_t sequence, const char* message) {
  StagedPayloadWitness::Snapshot out{};
  out.base = 123;
  out.size = 144;
  out.arm_serial = 55;
  out.write_seq = 66;
  std::fill(std::begin(out.bytes), std::end(out.bytes), uint8_t{0xAB});
  Check(!witness.Read(base, size, serial, sequence, &out), message);
  Check(out.base == 0 && out.size == 0 && out.arm_serial == 0 && out.write_seq == 0,
        "rejected read clears snapshot metadata");
  for (const auto byte : out.bytes) Check(byte == 0, "rejected read clears every byte");
}

template <size_t N>
void Present(const StagedPayloadWitness& witness, uint32_t base, uint64_t serial,
             uint64_t sequence, const std::array<uint8_t, N>& expected) {
  StagedPayloadWitness::Snapshot out{};
  Check(witness.Read(base, static_cast<uint32_t>(N), serial, sequence, &out),
        "complete exact witness can be read");
  Check(out.base == base && out.size == N && out.arm_serial == serial &&
            out.write_seq == sequence,
        "published snapshot retains exact range and generation metadata");
  Check(std::equal(expected.begin(), expected.end(), std::begin(out.bytes)),
        "snapshot matches independently assembled staged bytes");
  for (size_t i = N; i < 144; ++i)
    Check(out.bytes[i] == 0, "unused snapshot tail is zero");
}

template <size_t N>
void Upload(StagedPayloadWitness& witness, uint32_t base,
            const std::array<uint8_t, N>& bytes, uint64_t sequence) {
  witness.BeginUpload();
  witness.ObserveCopy(base, bytes.data(), static_cast<uint32_t>(N));
  witness.FinishUpload(true, sequence);
}

void SplitOverlapAndOwnedBytes() {
  StagedPayloadWitness witness;
  constexpr uint32_t base = 0x2000;
  std::array<uint8_t, 16> source{};
  for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i + 1);
  auto expected = source;
  Check(witness.Arm(base, 16, 7), "valid arm accepted");
  Check(witness.armed() && witness.base() == base && witness.size() == 16,
        "getters expose the currently armed range");
  witness.BeginUpload();
  witness.ObserveCopy(base + 9, source.data() + 9, 7);
  witness.ObserveCopy(base, source.data(), 5);
  witness.ObserveCopy(base + 5, source.data() + 5, 4);
  const std::array<uint8_t, 5> replacement{91, 92, 93, 94, 95};
  witness.ObserveCopy(base + 3, replacement.data(), 5);
  std::copy(replacement.begin(), replacement.end(), expected.begin() + 3);
  witness.FinishUpload(true, 19);
  source.fill(0xCC);
  Present(witness, base, 7, 19, expected);
  Missing(witness, base, 16, 7, 20, "later same-page sequence invalidates exact witness");
  Missing(witness, base, 16, 7, 18, "earlier sequence cannot claim witness");
  Missing(witness, base + 1, 16, 7, 19, "base mismatch is rejected");
  Missing(witness, base, 15, 7, 19, "size mismatch is rejected");
  Missing(witness, base, 16, 8, 19, "arm serial mismatch is rejected");
  Missing(witness, base, 16, 7, 0, "zero sequence is rejected");
  Check(!witness.Read(base, 16, 7, 19, nullptr), "null output is rejected");
  Present(witness, base, 7, 19, expected);
}

void ClippedCopiesAndOneMissingByte() {
  StagedPayloadWitness witness;
  constexpr uint32_t base = 0x4000;
  const std::array<uint8_t, 12> enclosing{10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21};
  const std::array<uint8_t, 8> expected{12, 13, 14, 15, 16, 17, 18, 19};
  Check(witness.Arm(base, 8, 1), "subrange arm accepted");
  Upload(witness, base - 2, enclosing, 1);
  Present(witness, base, 1, 1, expected);

  witness.BeginUpload();
  witness.ObserveCopy(base, expected.data(), 3);
  witness.ObserveCopy(base + 4, expected.data() + 4, 4);
  witness.FinishUpload(true, 2);
  Missing(witness, base, 8, 1, 2, "one uncovered byte poisons new witness");
  Missing(witness, base, 8, 1, 1, "partial overlapping upload drops old publication");
  Upload(witness, base, expected, 3);
  Present(witness, base, 1, 3, expected);
}

void FailureAndUnrelatedUploads() {
  StagedPayloadWitness witness;
  constexpr uint32_t base = 0x8000;
  const std::array<uint8_t, 4> bytes{1, 2, 3, 4};
  Check(witness.Arm(base, 4, 1), "upload lifecycle arm accepted");
  Upload(witness, base, bytes, 10);
  witness.BeginUpload();
  witness.ObserveCopy(base + 100, bytes.data(), 4);
  witness.FinishUpload(true, 11);
  Present(witness, base, 1, 10, bytes);
  witness.BeginUpload();
  witness.ObserveCopy(base + 100, bytes.data(), 4);
  witness.FinishUpload(false, 11);
  Present(witness, base, 1, 10, bytes);
  Missing(witness, base, 4, 1, 11, "unrelated upload does not relabel old sequence");
  witness.BeginUpload();
  witness.ObserveCopy(base, bytes.data(), 4);
  witness.FinishUpload(false, 12);
  Missing(witness, base, 4, 1, 12, "failed upload cannot publish full coverage");
  Missing(witness, base, 4, 1, 10, "failed overlapping upload drops previous witness");
  Upload(witness, base, bytes, 13);
  Present(witness, base, 1, 13, bytes);
  witness.BeginUpload();
  witness.ObserveCopy(base, bytes.data(), 4);
  witness.FinishUpload(true, 0);
  Missing(witness, base, 4, 1, 0, "zero final write sequence cannot publish");
  Missing(witness, base, 4, 1, 13, "zero-sequence overlap cannot retain previous witness");
}

void ResetRearmAndInvalidArms() {
  StagedPayloadWitness witness;
  const std::array<uint8_t, 4> bytes{5, 6, 7, 8};
  Missing(witness, 0x1000, 4, 1, 1, "default instance has no witness");
  Check(witness.Arm(0x1000, 4, 1), "reset test arm accepted");
  Upload(witness, 0x1000, bytes, 1);
  witness.Reset();
  Check(!witness.armed() && witness.base() == 0 && witness.size() == 0,
        "reset clears armed metadata");
  Missing(witness, 0x1000, 4, 1, 1, "reset drops publication");
  Check(witness.Arm(0x1000, 4, 2), "rearm accepted");
  Missing(witness, 0x1000, 4, 1, 1, "old arm cannot read after rearm");
  Upload(witness, 0x1000, bytes, 2);
  Present(witness, 0x1000, 2, 2, bytes);
  Check(witness.Arm(0x1000, 4, 2), "same valid arm request accepted");
  Missing(witness, 0x1000, 4, 2, 2, "even identical rearm starts without publication");

  struct InvalidArm { uint32_t base, size; uint64_t serial; };
  constexpr InvalidArm invalid[] = {
      {0x1000, 0, 1}, {0x1000, 145, 1}, {0x1000, 4, 0},
      {0x20000000, 1, 1}, {0x1FFFFFFF, 2, 1},
      {std::numeric_limits<uint32_t>::max(), 4, 1}};
  for (const auto request : invalid) {
    Check(witness.Arm(0x1000, 4, 3), "valid survivor precedes invalid rearm");
    Upload(witness, 0x1000, bytes, 3);
    Check(!witness.Arm(request.base, request.size, request.serial), "invalid arm rejected");
    Check(!witness.armed() && witness.base() == 0 && witness.size() == 0,
          "invalid arm cannot leave stale armed metadata");
    Missing(witness, 0x1000, 4, 3, 3, "invalid arm resets prior publication");
    Check(witness.Arm(0x1000, 4, 4), "valid survivor follows invalid rearm");
    Upload(witness, 0x1000, bytes, 4);
    Present(witness, 0x1000, 4, 4, bytes);
  }
}

void MaximumAndNullCopies() {
  StagedPayloadWitness witness;
  constexpr uint32_t base = 0x20000000 - 144;
  std::array<uint8_t, 144> bytes{};
  for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i ^ 0x5A);
  Check(witness.Arm(base, 144, std::numeric_limits<uint64_t>::max()),
        "maximum payload ending exactly at aperture end is valid");
  Upload(witness, base, bytes, std::numeric_limits<uint64_t>::max());
  Present(witness, base, std::numeric_limits<uint64_t>::max(),
          std::numeric_limits<uint64_t>::max(), bytes);
  witness.BeginUpload();
  witness.ObserveCopy(base, nullptr, 144);
  witness.FinishUpload(true, 5);
  Missing(witness, base, 144, std::numeric_limits<uint64_t>::max(), 5,
          "null overlapping copy cannot fabricate coverage");
  Upload(witness, base, bytes, 6);
  Present(witness, base, std::numeric_limits<uint64_t>::max(), 6, bytes);
}

void InvalidCopiesAndUploadBoundaries() {
  StagedPayloadWitness witness;
  constexpr uint32_t base = 0x1000;
  const std::array<uint8_t, 4> bytes{11, 22, 33, 44};
  Check(witness.Arm(base, 4, 1), "copy validation arm accepted");
  Upload(witness, base, bytes, 1);
  witness.BeginUpload();
  witness.ObserveCopy(std::numeric_limits<uint32_t>::max(), nullptr, 0);
  witness.FinishUpload(true, 2);
  Present(witness, base, 1, 1, bytes);

  struct InvalidCopy { uint32_t destination, size; const void* source; };
  const InvalidCopy invalid[] = {
      {base, 4, nullptr}, {base + 100, 4, nullptr},
      {0x1FFFFFFF, 2, bytes.data()},
      {std::numeric_limits<uint32_t>::max(), 4, bytes.data()}};
  for (const auto copy : invalid) {
    Upload(witness, base, bytes, 3);
    witness.BeginUpload();
    witness.ObserveCopy(copy.destination, copy.source, copy.size);
    witness.ObserveCopy(base, bytes.data(), 4);
    witness.FinishUpload(true, 4);
    Missing(witness, base, 4, 1, 4, "invalid copy poisons entire pending upload");
    Missing(witness, base, 4, 1, 3, "invalid copy drops published witness");
    Upload(witness, base, bytes, 5);
    Present(witness, base, 1, 5, bytes);
  }
  witness.ObserveCopy(base, bytes.data(), 4);
  Missing(witness, base, 4, 1, 5, "copy outside upload invalidates publication");
  Upload(witness, base, bytes, 6);
  witness.FinishUpload(true, 7);
  Missing(witness, base, 4, 1, 6, "finish without begin invalidates publication");
  Upload(witness, base, bytes, 8);
  witness.BeginUpload();
  witness.ObserveCopy(base, bytes.data(), 2);
  witness.BeginUpload();
  witness.ObserveCopy(base + 2, bytes.data() + 2, 2);
  witness.FinishUpload(true, 9);
  Missing(witness, base, 4, 1, 9, "coverage does not accumulate across begin boundaries");
  Missing(witness, base, 4, 1, 8, "abandoned overlapping upload does not revive old witness");
  Upload(witness, base, bytes, 10);
  Present(witness, base, 1, 10, bytes);
  Check(witness.Arm(0, 4, 2), "physical aperture starts at zero");
  Upload(witness, 0, bytes, 11);
  Present(witness, 0, 2, 11, bytes);
}
}  // namespace

int main() {
  SplitOverlapAndOwnedBytes();
  ClippedCopiesAndOneMissingByte();
  FailureAndUnrelatedUploads();
  ResetRearmAndInvalidArms();
  MaximumAndNullCopies();
  InvalidCopiesAndUploadBoundaries();
  return 0;
}
#else
int main() { return 77; }  // Explicitly skip with SDKs predating the witness.
#endif
