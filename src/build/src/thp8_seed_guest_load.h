#pragma once

#include <atomic>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace thps8::thp8_seed_guest {

enum class PackageId : std::uint8_t {
  RecompUiSeed = 0,
  RecompUiSeedLoadOnly = 1,
  RecompUiSeedRegisterLoaded = 2,
  RecompUiSeedActivateRegistered = 3,
};

inline constexpr std::uint32_t kCStructConstruct = 0x82211B90u;
inline constexpr std::uint32_t kCStructAddString = 0x82214768u;
inline constexpr std::uint32_t kCStructAddChecksum = 0x82214A50u;
inline constexpr std::uint32_t kLoadPak = 0x821FAC60u;
inline constexpr std::uint32_t kLoadQb = 0x822A4628u;
inline constexpr std::uint32_t kRunScript = 0x822109A0u;
inline constexpr std::uint32_t kCStructDestroy = 0x82213B18u;
inline constexpr std::uint32_t kRegisterSettingsStateScript = 0x93E9B7B3u;
inline constexpr std::uint32_t kUiChangeStateScript = 0x9510A3CBu;
inline constexpr std::uint32_t kUiCreateMainOptionsScript = 0xA70D9A1Du;
inline constexpr std::uint32_t kStateParameter = 0x5C6C2D04u;
inline constexpr std::uint32_t kSettingsState = 0x188A7865u;
inline constexpr std::uint32_t kAboutState = 0x03ADF27Cu;
inline constexpr std::uint32_t kGlobalSymbolTablePointer = 0x8274A4B4u;
inline constexpr std::uint32_t kUiStateManagerPointer = 0x826E3C3Cu;
inline constexpr std::uint32_t kPanelCount = 0xAAE0A88Bu;
inline constexpr std::uint32_t kPanelScale = 0xC37FC96Du;
inline constexpr std::uint32_t kPanelTone = 0x19CEA92Eu;
inline constexpr std::uint32_t kItemCount = 0x5081A04Du;
inline constexpr std::uint32_t kThp8Tone = 0xAB8BB18Cu;
inline constexpr std::uint32_t kSplitFile = 0xBEEC52D1u;
inline constexpr std::uint32_t kIsRaw = 0xA9288762u;
inline constexpr std::uint8_t kIntegerSymbolType = 1u;
inline constexpr std::uint8_t kFloatSymbolType = 2u;
inline constexpr std::uint8_t kQbKeySymbolType = 13u;
inline constexpr std::string_view kPakBasename =
    "thp8/seed/recomp_ui_seed.pak";
inline constexpr std::string_view kRootQb = "recomp_ui/root.qb";
inline constexpr std::string_view kOptionsQb = "recomp_ui/options.qb";
inline constexpr std::uint32_t kSeedPakOpenReturn = 0x821FAE4Cu;
inline constexpr std::uint32_t kSeedPabOpenReturn = 0x821FAEECu;
inline constexpr std::uint32_t kSeedPakAllocateReturn = 0x821FB06Cu;
inline constexpr std::uint32_t kSeedPabAllocateReturn = 0x821FB098u;
inline constexpr std::uint32_t kSeedNonSplitPakAllocateReturn = 0x821FB0B4u;
inline constexpr std::uint32_t kSeedFallbackBytes = 4096u;

using ScopedLoadPakCall = void (*)(void *);

// Establishes one stacked, thread-local seed invocation scope. A matching
// failed-open escape is caught here and nowhere else; ordinary exceptions are
// not consumed. Nested scopes restore their predecessor exactly.
[[nodiscard]] bool InvokeScopedLoadPak(void *context,
                                       ScopedLoadPakCall call);
// Called by the strong file-open wrapper only after retail returns. It throws
// an implementation-private sentinel solely for a null result at one of the
// two exact seed LoadPak callsites while a seed scope is active.
void EscapeFailedOpenForActiveSeed(std::uint32_t return_address,
                                   std::uint64_t result);
[[nodiscard]] bool SeedInvocationScopeActiveForTesting() noexcept;

using AllocateFallback = std::uint32_t (*)(void *, std::uint32_t) noexcept;
using FreeFallback = void (*)(void *, std::uint32_t) noexcept;

// Replaces only a null retail allocation made by the scoped seed LoadPak at
// one of its three exact buffer-allocation callsites. A zero retail size uses
// the fixed seed half size; a nonzero retail size remains authoritative. At
// most the split PAK and PAB pair are retained. Retail's later unload remains
// the lifetime owner:
// ConsumeFallbackFree redirects those registered bases to their matching
// system-heap free callback instead of the title's pool allocator.
[[nodiscard]] std::uint32_t TryAllocateFallbackForActiveSeed(
    std::uint32_t return_address, std::uint32_t original_result,
    std::uint32_t size, void *context, AllocateFallback allocate,
    FreeFallback free) noexcept;
[[nodiscard]] bool ConsumeFallbackFree(std::uint32_t address) noexcept;

// Crash B: how often the seed's fallback heap served an allocation during play, with the last address and return address.
extern std::atomic<std::uint32_t> g_seed_fallback_count, g_seed_fallback_address, g_seed_fallback_lr;

enum class Outcome : std::uint8_t {
  LoadedAndVerified,
  LoadedWithoutRegistration,
  RegisteredAndVerified,
  InvalidPackage,
  StackUnavailable,
  StringUnavailable,
  GuestCallUnavailable,
  GuestCallFailed,
  PreloadReadFailed,
  PreloadMalformed,
  PreexistingSymbol,
  VerificationReadFailed,
  VerificationMalformed,
  VerificationMissing,
  PartialRegistration,
  VerificationMismatch,
  PreexistingState,
  StateVerificationReadFailed,
  StateVerificationMalformed,
  StateVerificationMissing,
  DuplicateStateRegistration,
  LoadPakRejected,
  ActivatedRegisteredState,
};

// A fixed, pointer-free terminal receipt. Counts are sufficient to prove the
// exact lifecycle without retaining the guest frame, stack object, or path.
struct Receipt {
  PackageId package = PackageId::RecompUiSeed;
  Outcome outcome = Outcome::InvalidPackage;
  std::uint32_t construct_calls = 0;
  std::uint32_t add_string_calls = 0;
  std::uint32_t add_checksum_calls = 0;
  std::uint32_t load_pak_calls = 0;
  std::uint32_t load_qb_calls = 0;
  std::uint32_t registration_script_calls = 0;
  std::uint32_t transition_script_calls = 0;
  std::uint32_t finalize_calls = 0;
  std::uint32_t stack_restores = 0;
  std::uint32_t verification_reads = 0;
  std::uint32_t verification_nodes = 0;
  std::uint32_t preload_symbols_absent = 0;
  std::uint32_t postload_symbols_verified = 0;
  std::uint32_t verified_panel_count = 0;
  std::uint32_t settings_state_matches_before = 0;
  std::uint32_t settings_state_matches_after = 0;
  std::uint32_t about_state_matches_before = 0;
  std::uint32_t about_state_matches_after = 0;

  [[nodiscard]] bool Success() const noexcept {
    return outcome == Outcome::LoadedAndVerified ||
           outcome == Outcome::LoadedWithoutRegistration ||
           outcome == Outcome::RegisteredAndVerified ||
           outcome == Outcome::ActivatedRegisteredState;
  }
  [[nodiscard]] bool ConservationValid() const noexcept;
};

using PushZeroed = bool (*)(void *, std::size_t, std::uint32_t *) noexcept;
using PushString = bool (*)(void *, std::string_view,
                            std::uint32_t *) noexcept;
using Invoke = bool (*)(void *, std::uint32_t,
                        std::span<const std::uint32_t>) noexcept;
using InvokeLoadPak = bool (*)(void *, std::span<const std::uint32_t>,
                               bool *) noexcept;
using InvokeLoadQb = bool (*)(void *, std::span<const std::uint32_t>) noexcept;
using Read = bool (*)(void *, std::uint32_t, void *, std::size_t) noexcept;
using RestoreStack = void (*)(void *) noexcept;

struct Ops {
  void *context = nullptr;
  PushZeroed push_zeroed = nullptr;
  PushString push_string = nullptr;
  Invoke invoke = nullptr;
  InvokeLoadPak invoke_load_pak = nullptr;
  InvokeLoadQb invoke_load_qb = nullptr;
  Read read = nullptr;
  RestoreStack restore_stack = nullptr;
};

// Executes one fixed package command. Restore is attempted exactly once on
// every path, and CStruct destruction is attempted exactly once after a
// successful constructor, before restore, even when a later operation fails.
[[nodiscard]] Receipt Execute(PackageId package, const Ops &ops) noexcept;

} // namespace thps8::thp8_seed_guest
