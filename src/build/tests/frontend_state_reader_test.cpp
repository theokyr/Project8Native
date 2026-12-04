#include "frontend_state_reader.h"

#include <cstdlib>
#include <iostream>
#include <unordered_map>

namespace {

using namespace thps8::state;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "frontend_state_reader_test: " << message << '\n';
    std::exit(1);
  }
}

struct Memory {
  std::unordered_map<std::uint32_t, std::uint8_t> bytes;
  std::unordered_map<std::uint32_t, std::size_t> reads_by_address;
  std::uint32_t torn_address = 0;
  std::uint32_t between_passes_target = 0;
  std::uint32_t between_passes_value = 0;

  void U8(std::uint32_t address, std::uint8_t value) {
    bytes[address] = value;
  }

  void U32(std::uint32_t address, std::uint32_t value) {
    bytes[address + 0] = static_cast<std::uint8_t>(value >> 24u);
    bytes[address + 1] = static_cast<std::uint8_t>(value >> 16u);
    bytes[address + 2] = static_cast<std::uint8_t>(value >> 8u);
    bytes[address + 3] = static_cast<std::uint8_t>(value);
  }

  static bool Read(void* context, std::uint32_t address, void* destination,
                   std::size_t byte_count) {
    auto& memory = *static_cast<Memory*>(context);
    auto& address_reads = memory.reads_by_address[address];
    ++address_reads;
    // The third global read is the first callback of the second complete pass.
    // Mutating another field here cannot be caught by adjacent duplicate reads.
    if (address == kFrontendOwnerGlobal && address_reads == 3u &&
        memory.between_passes_target != 0u) {
      memory.U32(memory.between_passes_target,
                 memory.between_passes_value);
    }
    auto* output = static_cast<std::uint8_t*>(destination);
    for (std::size_t i = 0; i != byte_count; ++i) {
      const auto found = memory.bytes.find(address +
                                           static_cast<std::uint32_t>(i));
      if (found == memory.bytes.end()) return false;
      output[i] = found->second;
    }
    if (address == memory.torn_address && address_reads == 2u) {
      output[byte_count - 1] ^= 1u;
    }
    return true;
  }
};

constexpr std::uint32_t kOwner = 0x1000u;
constexpr std::uint32_t kState = 0x2000u;
constexpr std::uint32_t kMap = 0x3000u;
constexpr std::uint32_t kBuckets = 0x4000u;
constexpr std::uint32_t kValue = 0x5000u;
constexpr std::uint32_t kKey = 5u;
constexpr std::uint32_t kEntry = kBuckets + 12u;

Memory ValidMemory(std::uint32_t frontend_word) {
  Memory memory;
  memory.U32(kFrontendOwnerGlobal, kOwner);
  memory.U32(kOwner + 0x20u, kState);
  memory.U32(kState + 0xA8u, kMap);
  memory.U32(kState + 0xB0u, kKey);
  memory.U32(kMap, 2u);
  memory.U32(kMap + 4u, kBuckets);
  memory.U8(kMap + 0x15u, 0u);
  memory.U32(kEntry, kKey);
  memory.U32(kEntry + 4u, kValue);
  memory.U32(kEntry + 8u, 0u);
  memory.U32(kValue + 0x0Cu, frontend_word);
  return memory;
}

FrontendReadResult Read(Memory& memory, FrontendReaderLimits limits = {}) {
  return ReadFrontendState(&Memory::Read, &memory, limits);
}

void ReadsFrontendWordTruthTable() {
  struct Case {
    std::uint32_t word;
    FrontendReadState expected;
    const char* message;
  };
  constexpr Case cases[] = {
      {0u, FrontendReadState::NotFrontend,
       "a zero value word reports not-frontend"},
      {1u, FrontendReadState::Frontend,
       "a low-byte nonzero value word reports frontend"},
      {0x01000000u, FrontendReadState::Frontend,
       "a high-byte nonzero value word reports frontend"},
      {0xffffffffu, FrontendReadState::Frontend,
       "an all-bits-set value word reports frontend"},
  };

  for (const auto& test_case : cases) {
    auto memory = ValidMemory(test_case.word);
    const auto result = Read(memory);
    Check(result.state == test_case.expected &&
              result.reason == FrontendUnavailableReason::None,
          test_case.message);
  }
}

void RejectsMissesAndNulls() {
  auto miss = ValidMemory(0u);
  miss.U32(kEntry, kKey + 1u);
  Check(Read(miss).reason == FrontendUnavailableReason::LookupMiss,
        "a missing key is unavailable instead of using the retail low read");

  auto null_policy = ValidMemory(0u);
  null_policy.U32(kEntry + 4u, 0u);
  null_policy.U8(kMap + 0x15u, 1u);
  Check(Read(null_policy).reason == FrontendUnavailableReason::NullPointer,
        "a policy-accepted null value cannot reach the low-address fallback");

  auto null_skipped = ValidMemory(0u);
  null_skipped.U32(kEntry + 4u, 0u);
  Check(Read(null_skipped).reason == FrontendUnavailableReason::NullPointer,
        "a policy-rejected null match also fails closed");

  auto null_owner = ValidMemory(0u);
  null_owner.U32(kFrontendOwnerGlobal, 0u);
  Check(Read(null_owner).reason == FrontendUnavailableReason::NullPointer,
        "a null structural pointer is unavailable");
}

void BoundsTraversalAndReads() {
  auto cycle = ValidMemory(0u);
  cycle.U32(kEntry, kKey + 1u);
  cycle.U32(kEntry + 8u, kEntry);
  Check(Read(cycle).reason == FrontendUnavailableReason::CycleDetected,
        "a self-referential chain is rejected");

  auto chain = ValidMemory(0u);
  constexpr std::uint32_t kSecond = 0x6000u;
  chain.U32(kEntry, kKey + 1u);
  chain.U32(kEntry + 8u, kSecond);
  chain.U32(kSecond, kKey);
  chain.U32(kSecond + 4u, kValue);
  chain.U32(kSecond + 8u, 0u);
  const auto bounded = Read(chain, {.max_reads = 512, .max_entries = 1});
  Check(bounded.reason == FrontendUnavailableReason::EntryBudgetExhausted &&
            bounded.entries_visited == 1u,
        "entry traversal cannot exceed its explicit budget");

  auto reads = ValidMemory(0u);
  const auto read_bounded =
      Read(reads, {.max_reads = 2, .max_entries = 64});
  Check(read_bounded.reason == FrontendUnavailableReason::ReadBudgetExhausted &&
            read_bounded.reads_attempted == 2u,
        "callback invocations cannot exceed their explicit budget");

  auto one_pass_only = ValidMemory(0u);
  const auto globally_bounded =
      Read(one_pass_only, {.max_reads = 22, .max_entries = 64});
  Check(globally_bounded.reason ==
            FrontendUnavailableReason::ReadBudgetExhausted &&
            globally_bounded.reads_attempted == 22u,
        "the second validation pass shares the same global read budget");
}

void RejectsInvalidStructure() {
  auto bits = ValidMemory(0u);
  bits.U32(kMap, 32u);
  Check(Read(bits).reason == FrontendUnavailableReason::InvalidHashBits,
        "oversized hash shifts are rejected");

  auto misaligned = ValidMemory(0u);
  misaligned.U32(kFrontendOwnerGlobal, kOwner + 1u);
  Check(Read(misaligned).reason ==
            FrontendUnavailableReason::MisalignedPointer,
        "misaligned guest pointers are rejected");

  auto overflow = ValidMemory(0u);
  overflow.U32(kFrontendOwnerGlobal, 0xfffffff0u);
  Check(Read(overflow).reason == FrontendUnavailableReason::AddressOverflow,
        "offset arithmetic cannot wrap the guest address space");

  auto missing = ValidMemory(0u);
  missing.bytes.erase(kState + 0xB0u + 3u);
  Check(Read(missing).reason == FrontendUnavailableReason::ReadFailure,
        "the callback owns range validation and failures stay unavailable");

  Check(ReadFrontendState(nullptr, nullptr).reason ==
            FrontendUnavailableReason::ReadFailure,
        "a missing reader fails closed");
}

void RejectsTornStructuralAndValueReads() {
  auto torn_map = ValidMemory(0u);
  torn_map.torn_address = kState + 0xA8u;
  Check(Read(torn_map).reason == FrontendUnavailableReason::TornSnapshot,
        "a changing structural field is rejected");

  auto torn_entry = ValidMemory(0u);
  torn_entry.torn_address = kEntry + 8u;
  Check(Read(torn_entry).reason == FrontendUnavailableReason::TornSnapshot,
        "a changing traversed entry field is rejected");

  auto torn_value = ValidMemory(0u);
  torn_value.torn_address = kValue + 0x0Cu;
  Check(Read(torn_value).reason == FrontendUnavailableReason::TornSnapshot,
        "a changing result word cannot publish a phase observation");

  auto between_passes = ValidMemory(0u);
  between_passes.between_passes_target = kValue + 0x0Cu;
  between_passes.between_passes_value = 1u;
  Check(Read(between_passes).reason ==
            FrontendUnavailableReason::TornSnapshot,
        "a coherent mutation between complete passes is rejected");
}

}  // namespace

int main() {
  ReadsFrontendWordTruthTable();
  RejectsMissesAndNulls();
  BoundsTraversalAndReads();
  RejectsInvalidStructure();
  RejectsTornStructuralAndValueReads();
  return 0;
}
