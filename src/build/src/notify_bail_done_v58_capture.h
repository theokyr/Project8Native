#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::notify_bail_done_v58 {

inline constexpr std::uint64_t kExpectedDirectCallerLr = 0x000000008219C03Cull;
using ProducerToken = std::uintptr_t;

enum class CallerClass : std::uint8_t { ExpectedDirect, Other };
enum class InputR3Class : std::uint8_t { Zero, Nonzero };
enum class ScriptClass : std::uint8_t { Zero, Nonzero };
enum class ReturnClass : std::uint8_t { ExactOne, Other };

struct Observation {
  CallerClass caller = CallerClass::Other;
  InputR3Class input_r3 = InputR3Class::Zero;
  ScriptClass script = ScriptClass::Zero;
  ReturnClass normal_return = ReturnClass::Other;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);
static_assert(sizeof(Observation) <= 4);

[[nodiscard]] constexpr CallerClass ClassifyCaller(std::uint64_t lr) noexcept {
  return lr == kExpectedDirectCallerLr ? CallerClass::ExpectedDirect
                                       : CallerClass::Other;
}
[[nodiscard]] constexpr InputR3Class
ClassifyInputR3(std::uint64_t r3) noexcept {
  return r3 == 0 ? InputR3Class::Zero : InputR3Class::Nonzero;
}
[[nodiscard]] constexpr ScriptClass ClassifyScript(std::uint64_t r4) noexcept {
  return r4 == 0 ? ScriptClass::Zero : ScriptClass::Nonzero;
}
[[nodiscard]] constexpr ReturnClass ClassifyReturn(std::uint64_t r3) noexcept {
  return r3 == 1 ? ReturnClass::ExactOne : ReturnClass::Other;
}

// The callback calls retail and returns the full post-call r3. It does not
// synthesize or restore any guest state.
using OriginalCall = std::uint64_t (*)(void *, void *, std::uint8_t *);
using ObservationSink = bool (*)(void *, Observation, ProducerToken);
struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
};
struct CaptureCounters {
  std::uint64_t calls = 0, expected_direct = 0, other_callers = 0;
  std::uint64_t input_r3_zero = 0, input_r3_nonzero = 0;
  std::uint64_t script_zero = 0, script_nonzero = 0;
  std::uint64_t original_attempts = 0, original_returns = 0,
                original_faults = 0, original_inflight = 0;
  std::uint64_t return_exact_one = 0, return_other = 0;
  std::uint64_t records_published = 0, records_rejected = 0, sink_faults = 0;
};

[[nodiscard]] std::uint64_t
CaptureAroundOriginal(const CaptureOps &, void *, std::uint8_t *,
                      std::uint64_t lr, std::uint64_t input_r3,
                      std::uint64_t script_r4, ProducerToken,
                      CaptureCounters &);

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
  std::uint64_t producer_mismatches = 0, unusable = 0;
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

} // namespace thps8::notify_bail_done_v58
