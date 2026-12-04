#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::movie {

// Closed classification of the recovered direct caller. Guest addresses are
// never retained in evidence; an unrecognized return address stays explicit.
enum class MovieCallerClass : std::uint8_t {
  MediaMovieUpdater,
  Unknown,
};

[[nodiscard]] constexpr MovieCallerClass ClassifyMovieCaller(
    std::uint32_t link_register) noexcept {
  return link_register == 0x822DEA34
             ? MovieCallerClass::MediaMovieUpdater
             : MovieCallerClass::Unknown;
}

// Captured immediately after the original updater returns. Every guest read
// has an explicit validity bit so an unavailable read cannot masquerade as a
// legitimate zero. This POD intentionally contains no guest address, pointer,
// or host-thread identity and is therefore safe to serialize.
struct MovieUpdaterObservation {
  MovieCallerClass caller = MovieCallerClass::Unknown;
  std::uint8_t global_gate_byte = 0;
  bool global_gate_valid = false;
  std::uint8_t enabled_byte = 0;
  bool enabled_valid = false;
  std::uint8_t playing_latch_byte = 0;
  bool playing_latch_valid = false;
  bool primary_present = false;
  bool primary_present_valid = false;
  std::uint32_t primary_plus_64_word = 0;
  bool primary_plus_64_word_valid = false;
  bool secondary_present = false;
  bool secondary_present_valid = false;
  // Low byte passed in r4 by the recovered caller. Retained as diagnostic
  // context only; sub_822DE058 does not consume it, so it is not required for
  // structural usability.
  std::uint8_t caller_state_byte = 0;
};

static_assert(std::is_trivially_copyable_v<MovieUpdaterObservation>);
static_assert(std::is_standard_layout_v<MovieUpdaterObservation>);

struct MovieTransitionEvidence {
  MovieUpdaterObservation observation{};
  std::uint64_t sequence = 0;
  // Usable only means structurally corroborated updater evidence. It does not
  // assign a semantic title phase or claim that a movie is playing.
  bool usable = false;
  // Derived equality result only. The process-local producer token remains in
  // the private queue envelope and is never copied into traceable evidence.
  bool producer_owner_match = false;
};

enum class AdmissionStatus : std::uint8_t {
  Accepted,
  QueueFull,
  Closed,
};

struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  std::uint64_t sequence = 0;
};

enum class DrainStatus : std::uint8_t {
  Drained,
  WrongBoundaryOwner,
};

struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct MovieIngressCounters {
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t producer_owner_mismatches = 0;
  std::uint64_t drained = 0;
};

// Opaque process-local identity of a guest XThread. Producer and boundary
// identities are compared for equality only and must never be serialized.
using BoundaryOwnerToken = std::uintptr_t;

// Allocation-free, fixed-capacity multi-producer ingress with one explicit
// guest boundary-owner consumer. The first valid Drain binds the owner token;
// host-thread migration remains valid when that guest token is unchanged.
class MovieTransitionIngress {
 public:
  static constexpr std::size_t kCapacity = 64;

  MovieTransitionIngress() = default;
  MovieTransitionIngress(const MovieTransitionIngress&) = delete;
  MovieTransitionIngress& operator=(const MovieTransitionIngress&) = delete;

  [[nodiscard]] Admission Submit(MovieUpdaterObservation observation,
                                 BoundaryOwnerToken producer_owner) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(
      BoundaryOwnerToken owner,
      std::span<MovieTransitionEvidence> destination) noexcept;
  [[nodiscard]] MovieIngressCounters Counters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

 private:
  static bool AllRequiredReadsValid(
      const MovieUpdaterObservation& observation) noexcept;
  static bool IsUsable(const MovieUpdaterObservation& observation) noexcept;

  mutable std::mutex mutex_;
  struct QueuedEvidence {
    MovieTransitionEvidence evidence{};
    BoundaryOwnerToken producer_owner = 0;
  };
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool boundary_owner_bound_ = false;
  bool closed_ = false;

  std::atomic<std::uint64_t> accepted_{0};
  std::atomic<std::uint64_t> dropped_{0};
  std::atomic<std::uint64_t> rejected_closed_{0};
  std::atomic<std::uint64_t> wrong_owner_drains_{0};
  std::atomic<std::uint64_t> producer_owner_mismatches_{0};
  std::atomic<std::uint64_t> drained_{0};
};

}  // namespace thps8::movie
