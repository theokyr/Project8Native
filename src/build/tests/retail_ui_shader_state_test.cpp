#include "retail_ui_shader_state.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_shader_state_test: " << message << '\n';
    std::exit(1);
  }
}

constexpr std::array<uint32_t, 3> kIdentityOffsets{12420, 12416, 11536};
constexpr std::array<uint32_t, 3> kIdentities{0x81234567, 0x92345678, 0xa3456789};

uint32_t Payload(size_t index) {
  // These are bits, not floating-point computations: even signaling NaNs
  // must survive unchanged, including at the far end of the bank.
  constexpr std::array<uint32_t, 12> special{
      0, 0x80000000, 0x7fc12345, 0x7f800001, 0xffcabcde, 0x7f800000,
      0xff800000, 0x00000001, 0x80000001, 0xffffffff, 0xdeadbeef, 0x01234567};
  return index % 17 < special.size() ? special[index % 17]
                                    : 0x13579bdfu ^ (static_cast<uint32_t>(index) * 0x1020305u);
}

struct Fixture {
  uint32_t device = 0x10000;
  std::map<uint32_t, uint8_t> bytes;
  std::vector<std::pair<uint32_t, size_t>> reads;
  size_t fail_call = 0, partial_bytes = 0, mutate_call = 0;
  bool throws = false;

  void Word(uint32_t address, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i)
      bytes[address + i] = static_cast<uint8_t>(value >> (24 - i * 8));
  }
  explicit Fixture(uint32_t address = 0x10000) : device(address) {
    // Fixtures contain only the four permitted ranges. Shader object
    // addresses deliberately point outside this synthetic guest memory.
    for (size_t i = 0; i < kIdentities.size(); ++i)
      Word(device + kIdentityOffsets[i], kIdentities[i]);
    for (size_t i = 0; i < 1024; ++i)
      Word(device + 1792 + static_cast<uint32_t>(i) * 4, Payload(i));
  }
  static bool Read(void* context, uint32_t address, void* data, size_t count) {
    auto& f = *static_cast<Fixture*>(context);
    f.reads.emplace_back(address, count);
    const bool fail = f.reads.size() == f.fail_call;
    auto* output = static_cast<uint8_t*>(data);
    const size_t limit = fail ? std::min(count, f.partial_bytes) : count;
    for (size_t i = 0; i < limit; ++i) {
      const auto found = f.bytes.find(address + static_cast<uint32_t>(i));
      if (found == f.bytes.end()) return false;
      output[i] = found->second;
    }
    if (fail) {
      if (f.throws) throw std::runtime_error("synthetic partial read exception");
      return false;
    }
    // Model an identity change in the returned observation without allowing
    // the capture function to write anything into synthetic guest memory.
    if (f.reads.size() == f.mutate_call && count) output[0] ^= 0x40;
    return true;
  }
  ShaderState Run() {
    const auto original = bytes;
    const auto result = CaptureShaderState(Read, this, device);
    Check(bytes == original, "capture never changes guest bytes");
    return result;
  }
};

void CheckEmpty(const ShaderState& state, Status status, uint32_t device) {
  Check(state.status == status && state.device == device,
        "failure status and original device retained");
  Check(!state.vertex_shader && !state.pixel_shader && !state.declaration,
        "failure discards all shader and declaration identities");
  for (const auto& vector : state.vertex_constants)
    for (uint32_t word : vector) Check(word == 0, "failure discards the entire constant bank");
}

void TestExactBankAndBounds() {
  // The highest possible device with all identity words readable also checks
  // the inclusive last guest byte, without wrapping the four-byte read.
  for (uint32_t device : {0x10000u, UINT32_MAX - 12423u}) {
    Fixture f(device);
    const auto state = f.Run();
    Check(state.status == Status::Complete && state.device == device,
          "valid bounded state complete");
    Check(state.vertex_shader == kIdentities[0] && state.pixel_shader == kIdentities[1] &&
          state.declaration == kIdentities[2], "all big-endian identities decoded in correct slots");
    for (size_t i = 0; i < 256; ++i)
      for (size_t j = 0; j < 4; ++j)
        Check(state.vertex_constants[i][j] == Payload(i * 4 + j),
              "all 256 vectors preserve all four exact big-endian bit patterns");
    const std::vector<std::pair<uint32_t, size_t>> expected{
        {device + 12420, 4}, {device + 12416, 4}, {device + 11536, 4},
        {device + 1792, 4096},
        {device + 12420, 4}, {device + 12416, 4}, {device + 11536, 4}};
    Check(f.reads == expected, "only bounded identity rereads and one 4 KiB bank read; no object traversal");
  }
}

void TestUnavailableAndMissing() {
  Fixture f;
  CheckEmpty(CaptureShaderState(nullptr, &f, f.device), Status::Unavailable, f.device);
  CheckEmpty(CaptureShaderState(Fixture::Read, &f, 0), Status::Unavailable, 0);
  CheckEmpty(CaptureShaderState(nullptr, nullptr, 0), Status::Unavailable, 0);
  Check(f.reads.empty(), "unavailable requests do not call the reader");
  for (uint32_t offset : kIdentityOffsets) {
    Fixture missing;
    missing.Word(missing.device + offset, 0);
    CheckEmpty(missing.Run(), Status::Missing, missing.device);
    Check(missing.reads.size() == 3, "missing identity prevents all constant-bank reads");
  }
}

void TestReadFailures() {
  // Fail at every initial identity, the bank, and every final identity.
  // Both callback outcomes cover no writes, a partial write and a full write
  // to the destination before reporting failure.
  for (size_t call = 1; call <= 7; ++call) {
    for (bool throws : {false, true}) {
      for (size_t prefix : {size_t{0}, size_t{1}, size_t{3}, size_t{2049}, size_t{4096}}) {
        Fixture f;
        f.fail_call = call; f.partial_bytes = prefix; f.throws = throws;
        CheckEmpty(f.Run(), throws ? Status::CallbackException : Status::Unreadable, f.device);
        Check(f.reads.size() == call, "failed or throwing read stops immediately");
      }
    }
  }
  Fixture absent;
  absent.bytes.erase(absent.device + 1792 + 4095);
  CheckEmpty(absent.Run(), Status::Unreadable, absent.device);
  Check(absent.reads.size() == 4, "bank missing final byte cannot expose readable prefix");
}

void TestOverflowAndMutation() {
  // Exercise both offset overflow and a valid start whose end overflows.
  for (uint32_t device : {UINT32_MAX, UINT32_MAX - 12419u,
                           UINT32_MAX - 12420u, UINT32_MAX - 12422u}) {
    Fixture f;
    f.device = device;
    CheckEmpty(f.Run(), Status::Overflow, device);
    Check(f.reads.empty(), "overflow never sends a wrapped or over-end read to callback");
  }
  for (size_t call : {size_t{5}, size_t{6}, size_t{7}}) {
    Fixture f;
    f.mutate_call = call;
    CheckEmpty(f.Run(), Status::Partial, f.device);
    Check(f.reads.size() == 7, "each final identity is compared before exposing the candidate");
  }
}
}  // namespace

int main() {
  TestExactBankAndBounds();
  TestUnavailableAndMissing();
  TestReadFailures();
  TestOverflowAndMutation();
  std::cout << "retail_ui_shader_state_test: passed\n";
}
