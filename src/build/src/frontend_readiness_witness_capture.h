#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <type_traits>

namespace thps8::frontend_readiness {

inline constexpr std::uint32_t kFrontendOwnerGlobal = 0x82731994u;
inline constexpr std::uint32_t kFrontendStateOffset = 0x20u;
inline constexpr std::uint32_t kNaturalWitnessLinkRegister = 0x8214B330u;

using ProducerToken = std::uintptr_t;

enum class WitnessDisposition : std::uint8_t {
  CapturedFalse,
  CapturedTrue,
  ReadUnavailable,
  ZeroPointer,
  AddressOverflow,
  TornSnapshot,
  ReceiverMismatch,
  NonCanonicalResult,
};

// Closed and pointer-free. Raw guest addresses, receiver identity and producer
// identity are deliberately absent from this public record.
struct WitnessEvidence {
  WitnessDisposition disposition = WitnessDisposition::ReadUnavailable;
  bool exact_candidate = false;
  bool stable_owner_state = false;
  bool receiver_matches_state = false;
  bool canonical_result = false;
  bool value = false;
};

static_assert(std::is_trivially_copyable_v<WitnessEvidence>);
static_assert(std::is_standard_layout_v<WitnessEvidence>);

enum class CapturePhase : std::uint8_t {
  Armed,
  Capturing,
  Captured,
  Failed,
};

struct CaptureCounters {
  std::uint64_t calls = 0;
  std::uint64_t non_candidates = 0;
  std::uint64_t capture_attempts = 0;
  std::uint64_t captured = 0;
  std::uint64_t failed = 0;
  std::uint64_t reentries = 0;
  std::uint64_t overlaps = 0;
  std::uint64_t repeats = 0;
  std::uint64_t captured_terminal_passthroughs = 0;
  std::uint64_t failed_terminal_passthroughs = 0;
  std::uint64_t originals = 0;
  std::uint64_t original_returns = 0;
  std::uint64_t original_faults = 0;
  std::uint64_t original_inflight = 0;
  std::uint64_t observations = 0;
  std::uint64_t observation_delivery_failures = 0;
};

struct CaptureSnapshot {
  CapturePhase phase = CapturePhase::Armed;
  CaptureCounters counters{};
};

using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t byte_count);
using OriginalCall = std::uint64_t (*)(void *context, void *guest_context,
                                       std::uint8_t *base);
using ObservationSink = void (*)(void *context, WitnessEvidence evidence,
                                 ProducerToken private_producer);

struct CaptureOps {
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
};

// One-shot natural-call witness. Only LR 0x8214B330 can leave Armed. Both
// owner/state passes and receiver correlation happen before retail executes;
// after `original` returns only its already-returned scalar is inspected.
class WitnessCapture {
public:
  WitnessCapture() = default;
  WitnessCapture(const WitnessCapture &) = delete;
  WitnessCapture &operator=(const WitnessCapture &) = delete;

  [[nodiscard]] std::uint64_t Capture(const CaptureOps &ops,
                                      void *guest_context, std::uint8_t *base,
                                      std::uint32_t link_register,
                                      std::uint32_t entry_receiver,
                                      ProducerToken producer);
  [[nodiscard]] CaptureSnapshot Snapshot() const noexcept;

private:
  mutable std::mutex capture_mutex_;
  std::atomic<CapturePhase> phase_{CapturePhase::Armed};
  std::atomic<std::uint64_t> calls_{0};
  std::atomic<std::uint64_t> non_candidates_{0};
  std::atomic<std::uint64_t> capture_attempts_{0};
  std::atomic<std::uint64_t> captured_{0};
  std::atomic<std::uint64_t> failed_{0};
  std::atomic<std::uint64_t> reentries_{0};
  std::atomic<std::uint64_t> overlaps_{0};
  std::atomic<std::uint64_t> repeats_{0};
  std::atomic<std::uint64_t> captured_terminal_passthroughs_{0};
  std::atomic<std::uint64_t> failed_terminal_passthroughs_{0};
  std::atomic<std::uint64_t> originals_{0};
  std::atomic<std::uint64_t> original_returns_{0};
  std::atomic<std::uint64_t> original_faults_{0};
  std::atomic<std::uint64_t> original_inflight_{0};
  std::atomic<std::uint64_t> observations_{0};
  std::atomic<std::uint64_t> observation_delivery_failures_{0};
};

} // namespace thps8::frontend_readiness
