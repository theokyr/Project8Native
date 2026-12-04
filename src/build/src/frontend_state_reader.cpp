#include "frontend_state_reader.h"

#include <array>
#include <limits>
#include <vector>

namespace thps8::state {
namespace {

constexpr std::uint32_t kOwnerStateOffset = 0x20u;
constexpr std::uint32_t kStateMapOffset = 0xA8u;
constexpr std::uint32_t kStateKeyOffset = 0xB0u;
constexpr std::uint32_t kMapBitsOffset = 0x00u;
constexpr std::uint32_t kMapBucketsOffset = 0x04u;
constexpr std::uint32_t kMapPolicyOffset = 0x15u;
constexpr std::uint32_t kEntryStride = 12u;
constexpr std::uint32_t kEntryKeyOffset = 0x00u;
constexpr std::uint32_t kEntryValueOffset = 0x04u;
constexpr std::uint32_t kEntryNextOffset = 0x08u;
constexpr std::uint32_t kFrontendValueOffset = 0x0Cu;

struct FieldObservation {
  std::uint32_t address = 0;
  std::uint32_t value = 0;
  std::uint8_t width = 0;

  friend bool operator==(const FieldObservation&,
                         const FieldObservation&) = default;
};

struct PathObservation {
  FrontendReadState state = FrontendReadState::Unavailable;
  std::vector<FieldObservation> fields;

  friend bool operator==(const PathObservation&,
                         const PathObservation&) = default;
};

class Reader {
 public:
  Reader(GuestReadCallback read, void* context, FrontendReaderLimits limits)
      : read_(read), context_(context), limits_(limits) {}

  FrontendReadResult Run() {
    if (read_ == nullptr) {
      return Unavailable(FrontendUnavailableReason::ReadFailure);
    }

    PathObservation first;
    if (!Observe(first)) return Failure();
    PathObservation second;
    if (!Observe(second)) return Failure();
    if (first != second) {
      return Unavailable(FrontendUnavailableReason::TornSnapshot);
    }

    result_.state = first.state;
    result_.reason = FrontendUnavailableReason::None;
    return result_;
  }

 private:
  bool Observe(PathObservation& observation) {
    current_fields_ = &observation.fields;
    std::size_t entries_this_pass = 0;

    std::uint32_t owner = 0;
    if (!StableU32(kFrontendOwnerGlobal, owner) || !Pointer(owner)) return false;

    std::uint32_t state = 0;
    if (!StableU32Offset(owner, kOwnerStateOffset, state) || !Pointer(state)) {
      return false;
    }

    std::uint32_t map = 0;
    if (!StableU32Offset(state, kStateMapOffset, map) || !Pointer(map)) {
      return false;
    }

    std::uint32_t key = 0;
    if (!StableU32Offset(state, kStateKeyOffset, key)) return false;

    std::uint32_t bits = 0;
    if (!StableU32Offset(map, kMapBitsOffset, bits)) return false;
    if (bits >= 32u) return Fail(FrontendUnavailableReason::InvalidHashBits);

    std::uint32_t buckets = 0;
    if (!StableU32Offset(map, kMapBucketsOffset, buckets) ||
        !Pointer(buckets)) {
      return false;
    }

    std::uint8_t policy = 0;
    if (!StableU8Offset(map, kMapPolicyOffset, policy)) return false;
    (void)policy;

    const std::uint32_t mask = bits == 0u ? 0u : ((1u << bits) - 1u);
    const std::uint32_t index = key & mask;
    if (index > std::numeric_limits<std::uint32_t>::max() / kEntryStride) {
      return Fail(FrontendUnavailableReason::AddressOverflow);
    }

    std::uint32_t entry = 0;
    if (!Add(buckets, index * kEntryStride, entry) || !Pointer(entry)) {
      return false;
    }

    std::vector<std::uint32_t> visited;
    while (entry != 0u) {
      if (entries_this_pass == limits_.max_entries) {
        return Fail(FrontendUnavailableReason::EntryBudgetExhausted);
      }
      for (const auto prior : visited) {
        if (prior == entry) {
          return Fail(FrontendUnavailableReason::CycleDetected);
        }
      }
      visited.push_back(entry);
      ++entries_this_pass;
      ++result_.entries_visited;

      std::uint32_t entry_key = 0;
      std::uint32_t value = 0;
      std::uint32_t next = 0;
      if (!StableU32Offset(entry, kEntryKeyOffset, entry_key) ||
          !StableU32Offset(entry, kEntryValueOffset, value) ||
          !StableU32Offset(entry, kEntryNextOffset, next)) {
        return false;
      }

      if (entry_key == key) {
        // Retail's policy byte can make a null value count as a match and then
        // read address 0x0000000C. The safe contract rejects every null match.
        if (value == 0u) return Fail(FrontendUnavailableReason::NullPointer);
        if (!Pointer(value)) return false;
        std::uint32_t frontend_word = 0;
        if (!StableU32Offset(value, kFrontendValueOffset, frontend_word)) {
          return false;
        }
        observation.state = frontend_word != 0u
                                ? FrontendReadState::Frontend
                                : FrontendReadState::NotFrontend;
        return true;
      }

      if (next == 0u) return Fail(FrontendUnavailableReason::LookupMiss);
      if (!Pointer(next)) return false;
      entry = next;
    }

    return Fail(FrontendUnavailableReason::LookupMiss);
  }

  bool ReadBytes(std::uint32_t address, void* destination,
                 std::size_t byte_count) {
    if (result_.reads_attempted == limits_.max_reads) {
      failure_ = FrontendUnavailableReason::ReadBudgetExhausted;
      return false;
    }
    ++result_.reads_attempted;
    if (!read_(context_, address, destination, byte_count)) {
      failure_ = FrontendUnavailableReason::ReadFailure;
      return false;
    }
    return true;
  }

  bool StableU32(std::uint32_t address, std::uint32_t& value) {
    if ((address & 3u) != 0u) {
      failure_ = FrontendUnavailableReason::MisalignedPointer;
      return false;
    }
    std::array<std::uint8_t, 4> first{};
    std::array<std::uint8_t, 4> second{};
    if (!ReadBytes(address, first.data(), first.size()) ||
        !ReadBytes(address, second.data(), second.size())) {
      return false;
    }
    if (first != second) {
      failure_ = FrontendUnavailableReason::TornSnapshot;
      return false;
    }
    value = (static_cast<std::uint32_t>(first[0]) << 24u) |
            (static_cast<std::uint32_t>(first[1]) << 16u) |
            (static_cast<std::uint32_t>(first[2]) << 8u) |
            static_cast<std::uint32_t>(first[3]);
    current_fields_->push_back({address, value, 4});
    return true;
  }

  bool StableU8(std::uint32_t address, std::uint8_t& value) {
    std::uint8_t first = 0;
    std::uint8_t second = 0;
    if (!ReadBytes(address, &first, sizeof(first)) ||
        !ReadBytes(address, &second, sizeof(second))) {
      return false;
    }
    if (first != second) {
      failure_ = FrontendUnavailableReason::TornSnapshot;
      return false;
    }
    value = first;
    current_fields_->push_back({address, value, 1});
    return true;
  }

  bool Add(std::uint32_t base, std::uint32_t offset,
           std::uint32_t& address) {
    if (base > std::numeric_limits<std::uint32_t>::max() - offset) {
      failure_ = FrontendUnavailableReason::AddressOverflow;
      return false;
    }
    address = base + offset;
    return true;
  }

  bool StableU32Offset(std::uint32_t base, std::uint32_t offset,
                       std::uint32_t& value) {
    std::uint32_t address = 0;
    return Add(base, offset, address) && StableU32(address, value);
  }

  bool StableU8Offset(std::uint32_t base, std::uint32_t offset,
                      std::uint8_t& value) {
    std::uint32_t address = 0;
    return Add(base, offset, address) && StableU8(address, value);
  }

  bool Pointer(std::uint32_t pointer) {
    if (pointer == 0u) {
      failure_ = FrontendUnavailableReason::NullPointer;
      return false;
    }
    if ((pointer & 3u) != 0u) {
      failure_ = FrontendUnavailableReason::MisalignedPointer;
      return false;
    }
    return true;
  }

  bool Fail(FrontendUnavailableReason reason) {
    failure_ = reason;
    return false;
  }

  FrontendReadResult Failure() { return Unavailable(failure_); }

  FrontendReadResult Unavailable(FrontendUnavailableReason reason) {
    result_.state = FrontendReadState::Unavailable;
    result_.reason = reason;
    return result_;
  }

  GuestReadCallback read_ = nullptr;
  void* context_ = nullptr;
  FrontendReaderLimits limits_{};
  FrontendReadResult result_{};
  FrontendUnavailableReason failure_ =
      FrontendUnavailableReason::ReadFailure;
  std::vector<FieldObservation>* current_fields_ = nullptr;
};

}  // namespace

FrontendReadResult ReadFrontendState(GuestReadCallback read, void* context,
                                     FrontendReaderLimits limits) {
  return Reader(read, context, limits).Run();
}

}  // namespace thps8::state
