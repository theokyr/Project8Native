#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::skater {

enum class RegistryCallerClass : std::uint8_t {
  RekeyInsert,
  FinalAttach,
  RekeyRemove,
  FinalDetach,
  Unknown,
};

[[nodiscard]] constexpr RegistryCallerClass ClassifyRegisterCaller(
    std::uint32_t link_register) noexcept {
  switch (link_register) {
    case 0x8217FF2C:
      return RegistryCallerClass::RekeyInsert;
    case 0x821802D0:
      return RegistryCallerClass::FinalAttach;
    default:
      return RegistryCallerClass::Unknown;
  }
}

[[nodiscard]] constexpr RegistryCallerClass ClassifyUnregisterCaller(
    std::uint32_t link_register) noexcept {
  switch (link_register) {
    case 0x8217FF1C:
      return RegistryCallerClass::RekeyRemove;
    case 0x8217CC9C:
      return RegistryCallerClass::FinalDetach;
    default:
      return RegistryCallerClass::Unknown;
  }
}

enum class LinkShape : std::uint8_t {
  Unavailable,
  Detached,
  Attached,
  Partial,
};

// Pointer-free structural snapshot taken after the retail registry operation.
// No field assigns a gameplay or skater-lifetime meaning.
struct RegistryObservation {
  RegistryCallerClass caller = RegistryCallerClass::Unknown;
  bool manager_global_valid = false;
  bool manager_matches_global = false;
  bool object_present = false;
  bool post_key_valid = false;
  // Meaningful for register callers only; false for unregister callers.
  bool requested_key_matches_post = false;
  bool post_links_valid = false;
  LinkShape link_shape = LinkShape::Unavailable;
};

static_assert(std::is_trivially_copyable_v<RegistryObservation>);
static_assert(std::is_standard_layout_v<RegistryObservation>);

// These names deliberately describe candidates, not proven semantic lifetime.
enum class CandidateKind : std::uint8_t {
  Raw,
  CandidateBegin,
  CandidateEnd,
  CandidateRekey,
  IncompleteRekey,
};

struct RegistryEvidence {
  RegistryObservation observation{};
  std::uint64_t sequence = 0;
  CandidateKind kind = CandidateKind::Raw;
  bool usable = false;
  bool producer_owner_match = false;
  bool key_changed = false;
};

using BoundaryOwnerToken = std::uintptr_t;
using ObjectToken = std::uintptr_t;
using KeyToken = std::uint32_t;

struct PrivateRegistryEnvelope {
  BoundaryOwnerToken producer = 0;
  ObjectToken object = 0;
  KeyToken key = 0;
  bool key_valid = false;
};

enum class AdmissionStatus : std::uint8_t { Accepted, QueueFull, Closed };

struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  std::uint64_t sequence = 0;
};

enum class DrainStatus : std::uint8_t { Drained, WrongBoundaryOwner };

struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct RegistryIngressCounters {
  // Number of Submit calls returning Accepted. A completed rekey contributes
  // two accepted submissions but one retained CandidateRekey record.
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t manager_mismatches = 0;
  std::uint64_t key_mismatches = 0;
  std::uint64_t rekey_orphans = 0;
  std::uint64_t incomplete_rekeys = 0;
  std::uint64_t producer_owner_mismatches = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t drained = 0;
  std::uint64_t completed_rekeys = 0;
  std::uint64_t structural_failures = 0;
  std::uint64_t unknown_callers = 0;
  // Gated observations rejected by the integration layer before the proven
  // boundary owner exists. Retained outside the owner-bound queue and merged
  // into every public counter snapshot, so early evidence cannot false-clean.
  std::uint64_t unbound_owner_rejections = 0;
};

// Fixed, allocation-free MPSC admission with one externally proven guest
// boundary owner. A possible remove/insert rekey is resolved under the
// admission mutex, so a matched pair is published as one indivisible evidence
// record. Drains never interrupt a pending pair; only a subsequent nonmatching
// submission, closure, or admission failure may do so.
class SkaterLifetimeIngress {
 public:
  static constexpr std::size_t kCapacity = 64;

  explicit SkaterLifetimeIngress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  SkaterLifetimeIngress(const SkaterLifetimeIngress&) = delete;
  SkaterLifetimeIngress& operator=(const SkaterLifetimeIngress&) = delete;

  [[nodiscard]] Admission Submit(RegistryObservation observation,
                                 PrivateRegistryEnvelope envelope) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(
      BoundaryOwnerToken owner,
      std::span<RegistryEvidence> destination) noexcept;
  [[nodiscard]] RegistryIngressCounters Counters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

 private:
  struct QueuedEvidence {
    RegistryEvidence evidence{};
    BoundaryOwnerToken producer = 0;
  };

  [[nodiscard]] bool HasCapacity() const noexcept;
  Admission Enqueue(RegistryObservation observation,
                    PrivateRegistryEnvelope envelope, CandidateKind kind,
                    bool key_changed, std::uint64_t sequence = 0) noexcept;
  void MarkObservationCounters(const RegistryObservation& observation) noexcept;
  void OrphanPending() noexcept;
  static bool StructurallyCorroborated(
      const RegistryObservation& observation) noexcept;

  mutable std::mutex mutex_;
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;

  struct PendingRekey {
    RegistryObservation observation{};
    PrivateRegistryEnvelope envelope{};
    std::uint64_t sequence = 0;
  };
  bool has_pending_rekey_ = false;
  PendingRekey pending_rekey_{};

  RegistryIngressCounters counters_{};
};

}  // namespace thps8::skater
