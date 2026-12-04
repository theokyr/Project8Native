#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::manager_slot_transfer_v56 {

inline constexpr std::uint32_t kCallerALr = 0x821418A8u;
inline constexpr std::uint32_t kCallerBLr = 0x82185CF4u;
inline constexpr std::uint32_t kCallerCLr = 0x82181FDCu;
inline constexpr std::uint32_t kCurrentOffset = 0x9Cu;
inline constexpr std::uint32_t kPreviousOffset = 0xA0u;

enum class CallerClass : std::uint8_t { CallerA, CallerB, CallerC, Unknown };
enum class Relation : std::uint8_t { Unavailable, Equal, Different };
enum class ReadState : std::uint8_t { Unavailable, Stable, Torn };
enum class ManagerClass : std::uint8_t { Null, Misaligned, Overflow, Usable };
using ProducerToken = std::uintptr_t;

struct CheckedPair {
  std::uint32_t current = 0;
  std::uint32_t previous = 0;
  ReadState state = ReadState::Unavailable;
};

struct Observation {
  CallerClass caller = CallerClass::Unknown;
  ManagerClass manager = ManagerClass::Null;
  Relation post_current_to_proposed = Relation::Unavailable;
  ReadState pre_state = ReadState::Unavailable;
  ReadState post_state = ReadState::Unavailable;
  bool poisoned = false;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

[[nodiscard]] constexpr CallerClass ClassifyCaller(std::uint32_t lr) noexcept {
  return lr == kCallerALr   ? CallerClass::CallerA
         : lr == kCallerBLr ? CallerClass::CallerB
         : lr == kCallerCLr ? CallerClass::CallerC
                            : CallerClass::Unknown;
}
[[nodiscard]] constexpr Relation Relate(bool available, std::uint32_t lhs,
                                        std::uint32_t rhs) noexcept {
  return !available   ? Relation::Unavailable
         : lhs == rhs ? Relation::Equal
                      : Relation::Different;
}

using CheckedRead = bool (*)(void *, std::uint32_t, void *, std::size_t);
using OriginalCall = void (*)(void *, void *, std::uint8_t *);
using ObservationSink = bool (*)(void *, Observation, ProducerToken);

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
};
struct CaptureCounters {
  std::uint64_t calls = 0, original_attempts = 0, original_returns = 0,
                original_faults = 0, original_inflight = 0;
  std::uint64_t known_callers = 0, unknown_callers = 0;
  std::uint64_t pre_coherent = 0, pre_unavailable = 0, pre_torn = 0;
  std::uint64_t post_coherent = 0, post_unavailable = 0, post_torn = 0;
  std::uint64_t records_published = 0, records_rejected = 0, sink_faults = 0;
};

[[nodiscard]] CheckedPair ReadCoherentPair(const CaptureOps &, std::uint32_t);
void CaptureAroundOriginal(const CaptureOps &, void *, std::uint8_t *,
                           std::uint32_t manager, std::uint32_t proposed,
                           CallerClass, ProducerToken, CaptureCounters &);

enum class AdmissionStatus : std::uint8_t { Accepted, Full, Closed };
struct Admission {
  AdmissionStatus status = AdmissionStatus::Full;
  std::uint64_t sequence = 0;
};
struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool producer_match = false;
  bool usable = false;
};
struct IngressCounters {
  std::uint64_t submitted = 0, accepted = 0, full = 0, rejected_closed = 0;
  std::uint64_t drained = 0, pending = 0, wrong_owner_drains = 0;
  std::uint64_t producer_mismatches = 0, poisoned = 0, unusable = 0;
  bool closed = false;
  bool admission_integrity = true;
  bool retention_integrity = true;
};
class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;
  explicit Ingress(ProducerToken owner) noexcept : owner_(owner) {}
  [[nodiscard]] Admission Submit(Observation, ProducerToken) noexcept;
  [[nodiscard]] std::size_t Drain(ProducerToken, std::span<Evidence>) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool Closed() const noexcept;
  [[nodiscard]] IngressCounters SnapshotCounters() const noexcept;

private:
  struct Entry {
    Observation observation{};
    ProducerToken producer = 0;
    std::uint64_t sequence = 0;
  };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t head_ = 0, size_ = 0;
  std::uint64_t next_sequence_ = 1;
  ProducerToken owner_ = 0;
  bool closed_ = false;
  IngressCounters counters_{};
};

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed };
struct PrebindCounters {
  std::uint64_t observed = 0, retained = 0, full = 0, rejected_closed = 0;
  std::uint64_t replayed = 0, replay_failures = 0, shutdown_discards = 0,
                pending = 0;
  bool bound = false, closed = false;
  bool admission_integrity = true;
  bool retention_integrity = true;
};
class PrebindFifo {
public:
  static constexpr std::size_t kCapacity = 16;
  [[nodiscard]] PrebindStatus Buffer(Observation, ProducerToken) noexcept;
  void BindAndReplay(Ingress &) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool Bound() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;
  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;

private:
  struct Entry {
    Observation observation{};
    ProducerToken producer = 0;
  };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};

} // namespace thps8::manager_slot_transfer_v56
