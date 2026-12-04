#include "thp8_seed_guest_load.h"

#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>

namespace thps8::thp8_seed_guest {
namespace {

struct FailedOpenSentinel final {};
struct InvocationScope final {
  InvocationScope *previous = nullptr;
};
thread_local InvocationScope *g_invocation_scope = nullptr;

struct FallbackAllocation {
  std::uint32_t address = 0;
  void *context = nullptr;
  FreeFallback free = nullptr;
};
std::mutex g_fallback_mutex;
std::array<FallbackAllocation, 2> g_fallback_allocations{};

class InvocationScopeGuard final {
public:
  InvocationScopeGuard() noexcept {
    scope_.previous = g_invocation_scope;
    g_invocation_scope = &scope_;
  }
  ~InvocationScopeGuard() { g_invocation_scope = scope_.previous; }
  InvocationScopeGuard(const InvocationScopeGuard &) = delete;
  InvocationScopeGuard &operator=(const InvocationScopeGuard &) = delete;

private:
  InvocationScope scope_{};
};

constexpr std::size_t kStructBytes = 16;
constexpr std::uint32_t kBucketMask = 0x1FFFCu;
constexpr std::uint32_t kMaxNodes = 4096;
constexpr std::uint32_t kMaxStateTableExponent = 30;
constexpr std::uint32_t kMinimumSuccessReads = 58;
constexpr std::uint32_t kMinimumLoadOnlySuccessReads = 28;
constexpr std::uint32_t kMinimumRegistrationOnlySuccessReads = 30;
// Four pre-load misses can each consume root + bucket + 2 reads per bounded
// node. Four post-load hits can consume one additional type/value pair at the
// final node. Four state-table scans cover both keys before and after the one
// aggregate registration call.
constexpr std::uint32_t kMaximumVerificationReads =
    4u * (2u + 2u * kMaxNodes) + 4u * (3u + 2u * kMaxNodes) +
    4u * (4u + 4u * kMaxNodes);

struct ExpectedSymbol {
  std::uint32_t checksum;
  std::uint8_t type;
  std::uint32_t value;
};
constexpr std::array<ExpectedSymbol, 4> kExpectedSymbols{{
    {kPanelCount, kIntegerSymbolType, 2u},
    {kPanelScale, kFloatSymbolType, 0x3F800000u},
    {kPanelTone, kQbKeySymbolType, kThp8Tone},
    {kItemCount, kIntegerSymbolType, 3u},
}};

enum class LookupState : std::uint8_t { Missing, Found, ReadFailed, Malformed };
struct LookupResult {
  LookupState state = LookupState::Missing;
  std::uint8_t type = 0;
  std::uint32_t value = 0;
};

struct StateLookupResult {
  LookupState state = LookupState::Missing;
  std::uint32_t matches = 0;
};

bool Add(std::uint32_t base, std::uint32_t offset,
         std::uint32_t &result) noexcept {
  if (offset > std::numeric_limits<std::uint32_t>::max() - base)
    return false;
  result = base + offset;
  return true;
}

bool ReadBytes(const Ops &ops, Receipt &receipt, std::uint32_t address,
               void *destination, std::size_t size) noexcept {
  ++receipt.verification_reads;
  return ops.read && destination && size &&
         ops.read(ops.context, address, destination, size);
}

bool ReadU32(const Ops &ops, Receipt &receipt, std::uint32_t address,
             std::uint32_t &value) noexcept {
  if ((address & 3u) != 0u)
    return false;
  std::array<std::uint8_t, 4> bytes{};
  if (!ReadBytes(ops, receipt, address, bytes.data(), bytes.size()))
    return false;
  value = (std::uint32_t{bytes[0]} << 24) |
          (std::uint32_t{bytes[1]} << 16) |
          (std::uint32_t{bytes[2]} << 8) | std::uint32_t{bytes[3]};
  return true;
}

bool ReadU8(const Ops &ops, Receipt &receipt, std::uint32_t address,
            std::uint8_t &value) noexcept {
  return ReadBytes(ops, receipt, address, &value, sizeof(value));
}

LookupResult Lookup(const Ops &ops, Receipt &receipt,
                    std::uint32_t wanted) noexcept {
  std::uint32_t table = 0;
  if (!ReadU32(ops, receipt, kGlobalSymbolTablePointer, table))
    return {LookupState::ReadFailed};
  if (!table || (table & 3u) != 0u)
    return {LookupState::Malformed};

  std::uint32_t bucket = 0;
  if (!Add(table, (wanted << 2) & kBucketMask, bucket))
    return {LookupState::Malformed};
  std::uint32_t node = 0;
  if (!ReadU32(ops, receipt, bucket, node))
    return {LookupState::ReadFailed};

  std::array<std::uint32_t, kMaxNodes> visited{};
  std::size_t visited_count = 0;
  while (node) {
    if ((node & 3u) != 0u || visited_count == kMaxNodes)
      return {LookupState::Malformed};
    for (std::size_t index = 0; index < visited_count; ++index) {
      if (visited[index] == node)
        return {LookupState::Malformed};
    }
    visited[visited_count++] = node;
    ++receipt.verification_nodes;

    std::uint32_t checksum_address = 0;
    if (!Add(node, 4u, checksum_address))
      return {LookupState::Malformed};
    std::uint32_t checksum = 0;
    if (!ReadU32(ops, receipt, checksum_address, checksum))
      return {LookupState::ReadFailed};
    if (checksum == wanted) {
      std::uint32_t type_address = 0;
      std::uint32_t value_address = 0;
      if (!Add(node, 2u, type_address) || !Add(node, 12u, value_address))
        return {LookupState::Malformed};
      std::uint8_t type = 0;
      std::uint32_t value = 0;
      if (!ReadU8(ops, receipt, type_address, type) ||
          !ReadU32(ops, receipt, value_address, value))
        return {LookupState::ReadFailed};
      return {LookupState::Found, type, value};
    }
    std::uint32_t next_address = 0;
    if (!Add(node, 16u, next_address))
      return {LookupState::Malformed};
    if (!ReadU32(ops, receipt, next_address, node))
      return {LookupState::ReadFailed};
  }
  return {LookupState::Missing};
}

StateLookupResult LookupStateRegistration(const Ops &ops, Receipt &receipt,
                                          std::uint32_t wanted) noexcept {
  std::uint32_t table = 0;
  if (!ReadU32(ops, receipt, kUiStateManagerPointer, table))
    return {LookupState::ReadFailed};
  if (!table || (table & 3u) != 0u)
    return {LookupState::Malformed};

  std::uint32_t exponent = 0;
  std::uint32_t buckets = 0;
  std::uint32_t node_count = 0;
  std::uint32_t address = 0;
  if (!ReadU32(ops, receipt, table, exponent))
    return {LookupState::ReadFailed};
  if (!Add(table, 4u, address))
    return {LookupState::Malformed};
  if (!ReadU32(ops, receipt, address, buckets))
    return {LookupState::ReadFailed};
  if (!Add(table, 8u, address))
    return {LookupState::Malformed};
  if (!ReadU32(ops, receipt, address, node_count))
    return {LookupState::ReadFailed};
  if (exponent > kMaxStateTableExponent || !buckets ||
      (buckets & 3u) != 0u || node_count > kMaxNodes)
    return {LookupState::Malformed};

  const auto mask = (std::uint32_t{1} << exponent) - 1u;
  const auto bucket_index = wanted & mask;
  if (bucket_index >
      (std::numeric_limits<std::uint32_t>::max() / 12u))
    return {LookupState::Malformed};
  if (!Add(buckets, bucket_index * 12u, address))
    return {LookupState::Malformed};

  std::array<std::uint32_t, kMaxNodes> visited{};
  std::size_t visited_count = 0;
  std::uint32_t matches = 0;
  std::uint32_t node = address;
  while (node) {
    if ((node & 3u) != 0u || visited_count == kMaxNodes)
      return {LookupState::Malformed};
    for (std::size_t index = 0; index < visited_count; ++index) {
      if (visited[index] == node)
        return {LookupState::Malformed};
    }

    std::uint32_t key = 0;
    std::uint32_t wrapper = 0;
    std::uint32_t next = 0;
    if (!ReadU32(ops, receipt, node, key))
      return {LookupState::ReadFailed};
    if (!Add(node, 4u, address))
      return {LookupState::Malformed};
    if (!ReadU32(ops, receipt, address, wrapper))
      return {LookupState::ReadFailed};
    if (!Add(node, 8u, address))
      return {LookupState::Malformed};
    if (!ReadU32(ops, receipt, address, next))
      return {LookupState::ReadFailed};

    if (key == 0u) {
      if (wrapper != 0u || next != 0u)
        return {LookupState::Malformed};
      break;
    }
    if (visited_count >= node_count)
      return {LookupState::Malformed};
    visited[visited_count++] = node;
    ++receipt.verification_nodes;
    if (key == wanted) {
      std::uint32_t owned_state = 0;
      if (!wrapper || (wrapper & 3u) != 0u ||
          !Add(wrapper, 4u, address))
        return {LookupState::Malformed};
      if (!ReadU32(ops, receipt, address, owned_state))
        return {LookupState::ReadFailed};
      if (!owned_state || (owned_state & 3u) != 0u)
        return {LookupState::Malformed};
      ++matches;
    }
    node = next;
  }
  return {matches == 0 ? LookupState::Missing : LookupState::Found, matches};
}

Outcome VerifyStateBeforeRegistration(const Ops &ops,
                                      Receipt &receipt) noexcept {
  const auto settings = LookupStateRegistration(ops, receipt, kSettingsState);
  receipt.settings_state_matches_before = settings.matches;
  switch (settings.state) {
  case LookupState::Missing:
    break;
  case LookupState::Found:
    return Outcome::PreexistingState;
  case LookupState::ReadFailed:
    return Outcome::StateVerificationReadFailed;
  case LookupState::Malformed:
    return Outcome::StateVerificationMalformed;
  }
  const auto about = LookupStateRegistration(ops, receipt, kAboutState);
  receipt.about_state_matches_before = about.matches;
  switch (about.state) {
  case LookupState::Missing:
    return Outcome::LoadedAndVerified;
  case LookupState::Found:
    return Outcome::PreexistingState;
  case LookupState::ReadFailed:
    return Outcome::StateVerificationReadFailed;
  case LookupState::Malformed:
    return Outcome::StateVerificationMalformed;
  }
  return Outcome::StateVerificationMalformed;
}

Outcome VerifyStateAfterRegistration(const Ops &ops,
                                     Receipt &receipt) noexcept {
  const auto settings = LookupStateRegistration(ops, receipt, kSettingsState);
  receipt.settings_state_matches_after = settings.matches;
  switch (settings.state) {
  case LookupState::Missing:
    return Outcome::StateVerificationMissing;
  case LookupState::Found:
    if (settings.matches != 1)
      return Outcome::DuplicateStateRegistration;
    break;
  case LookupState::ReadFailed:
    return Outcome::StateVerificationReadFailed;
  case LookupState::Malformed:
    return Outcome::StateVerificationMalformed;
  }
  const auto about = LookupStateRegistration(ops, receipt, kAboutState);
  receipt.about_state_matches_after = about.matches;
  switch (about.state) {
  case LookupState::Missing:
    return Outcome::StateVerificationMissing;
  case LookupState::Found:
    return about.matches == 1 ? Outcome::LoadedAndVerified
                              : Outcome::DuplicateStateRegistration;
  case LookupState::ReadFailed:
    return Outcome::StateVerificationReadFailed;
  case LookupState::Malformed:
    return Outcome::StateVerificationMalformed;
  }
  return Outcome::StateVerificationMalformed;
}

Outcome VerifyAbsentBeforeLoad(const Ops &ops, Receipt &receipt) noexcept {
  for (const auto &expected : kExpectedSymbols) {
    const auto found = Lookup(ops, receipt, expected.checksum);
    switch (found.state) {
    case LookupState::Missing:
      ++receipt.preload_symbols_absent;
      break;
    case LookupState::Found:
      return Outcome::PreexistingSymbol;
    case LookupState::ReadFailed:
      return Outcome::PreloadReadFailed;
    case LookupState::Malformed:
      return Outcome::PreloadMalformed;
    }
  }
  return Outcome::LoadedAndVerified;
}

Outcome VerifyAfterLoad(const Ops &ops, Receipt &receipt) noexcept {
  for (const auto &expected : kExpectedSymbols) {
    const auto found = Lookup(ops, receipt, expected.checksum);
    switch (found.state) {
    case LookupState::Missing:
      break;
    case LookupState::ReadFailed:
      return Outcome::VerificationReadFailed;
    case LookupState::Malformed:
      return Outcome::VerificationMalformed;
    case LookupState::Found:
      if (found.type != expected.type || found.value != expected.value)
        return Outcome::VerificationMismatch;
      ++receipt.postload_symbols_verified;
      if (expected.checksum == kPanelCount)
        receipt.verified_panel_count = found.value;
      break;
    }
  }
  if (receipt.postload_symbols_verified == kExpectedSymbols.size())
    return Outcome::LoadedAndVerified;
  return receipt.postload_symbols_verified == 0
             ? Outcome::VerificationMissing
             : Outcome::PartialRegistration;
}

} // namespace

bool InvokeScopedLoadPak(void *context, ScopedLoadPakCall call) {
  if (!call)
    return false;
  InvocationScopeGuard scope;
  try {
    call(context);
    return true;
  } catch (const FailedOpenSentinel &) {
    return false;
  }
}

void EscapeFailedOpenForActiveSeed(std::uint32_t return_address,
                                   std::uint64_t result) {
  if (result == 0 && g_invocation_scope != nullptr &&
      (return_address == kSeedPakOpenReturn ||
       return_address == kSeedPabOpenReturn)) {
    throw FailedOpenSentinel{};
  }
}

std::atomic<std::uint32_t> g_seed_fallback_count{0}, g_seed_fallback_address{0}, g_seed_fallback_lr{0};

bool SeedInvocationScopeActiveForTesting() noexcept {
  return g_invocation_scope != nullptr;
}

std::uint32_t TryAllocateFallbackForActiveSeed(
    std::uint32_t return_address, std::uint32_t original_result,
    std::uint32_t size, void *context, AllocateFallback allocate,
    FreeFallback free) noexcept {
  if (original_result != 0 || g_invocation_scope == nullptr ||
      context == nullptr || allocate == nullptr || free == nullptr ||
      (return_address != kSeedPakAllocateReturn &&
       return_address != kSeedPabAllocateReturn &&
       return_address != kSeedNonSplitPakAllocateReturn)) {
    return original_result;
  }

  const auto address = allocate(context, size != 0 ? size : kSeedFallbackBytes);
  {
    // Crash B's other candidate: if the fixed-package seed's invocation scope is somehow still active during play, this is the heap a title object lands in - a guest
    // system heap, not the engine allocator's pool - and the engine's free then faults on it. Counted here, reported by the allocator override that has logging.
    static std::atomic<std::uint32_t> logged{0};
    if (address != 0u && logged.fetch_add(1, std::memory_order_relaxed) < 8u) {
      g_seed_fallback_address.store(address, std::memory_order_relaxed);
      g_seed_fallback_lr.store(return_address, std::memory_order_relaxed);
      g_seed_fallback_count.fetch_add(1u, std::memory_order_relaxed);
    }
  }
  if (address == 0)
    return 0;
  {
    std::lock_guard lock(g_fallback_mutex);
    for (auto &slot : g_fallback_allocations) {
      if (slot.address == 0) {
        slot = {address, context, free};
        return address;
      }
    }
  }
  free(context, address);
  return 0;
}

bool ConsumeFallbackFree(std::uint32_t address) noexcept {
  if (address == 0)
    return false;
  FallbackAllocation allocation;
  {
    std::lock_guard lock(g_fallback_mutex);
    for (auto &slot : g_fallback_allocations) {
      if (slot.address == address) {
        allocation = slot;
        slot = {};
        break;
      }
    }
  }
  if (allocation.address == 0)
    return false;
  allocation.free(allocation.context, allocation.address);
  return true;
}

bool LoadFixedQbMember(const Ops &ops, Receipt &receipt,
                       std::string_view member) noexcept {
  {
    std::uint32_t object = 0;
    if (!ops.push_zeroed(ops.context, kStructBytes, &object) || !object) {
      receipt.outcome = Outcome::StackUnavailable;
      return false;
    }
    const std::array<std::uint32_t, 1> construct_args{object};
    ++receipt.construct_calls;
    if (!ops.invoke(ops.context, kCStructConstruct, construct_args)) {
      receipt.outcome = Outcome::GuestCallFailed;
      return false;
    }
    struct Finalize final {
      const Ops &ops;
      Receipt &receipt;
      std::uint32_t object;
      ~Finalize() {
        const std::array<std::uint32_t, 1> args{object};
        ++receipt.finalize_calls;
        if (!ops.invoke(ops.context, kCStructDestroy, args))
          receipt.outcome = Outcome::GuestCallFailed;
      }
    } finalize{ops, receipt, object};

    std::uint32_t path = 0;
    if (!ops.push_string(ops.context, member, &path) || !path) {
      receipt.outcome = Outcome::StringUnavailable;
      return false;
    }
    const std::array<std::uint32_t, 3> string_args{object, 0u, path};
    ++receipt.add_string_calls;
    if (!ops.invoke(ops.context, kCStructAddString, string_args)) {
      receipt.outcome = Outcome::GuestCallFailed;
      return false;
    }
    const std::array<std::uint32_t, 2> load_args{object, 0u};
    ++receipt.load_qb_calls;
    if (!ops.invoke_load_qb(ops.context, load_args)) {
      receipt.outcome = Outcome::GuestCallFailed;
      return false;
    }
  }
  return receipt.outcome != Outcome::GuestCallFailed;
}

bool Receipt::ConservationValid() const noexcept {
  if (stack_restores != 1 || construct_calls > 3 || add_string_calls > 3 ||
      add_checksum_calls > 2 || load_pak_calls > 1 || load_qb_calls > 2 ||
      registration_script_calls > 1 || transition_script_calls > 1 ||
      finalize_calls > 3)
    return false;
  if (add_string_calls > construct_calls ||
      (add_checksum_calls != 0 && add_string_calls == 0 &&
       package != PackageId::RecompUiSeedActivateRegistered) ||
      (load_pak_calls != 0 && add_checksum_calls != 2) ||
      load_qb_calls > load_pak_calls * 2 ||
      load_qb_calls + load_pak_calls > add_string_calls ||
      (package != PackageId::RecompUiSeedRegisterLoaded &&
       registration_script_calls > load_qb_calls / 2) ||
      (package != PackageId::RecompUiSeedActivateRegistered &&
       transition_script_calls != 0) ||
      finalize_calls > construct_calls || finalize_calls < add_string_calls)
    return false;
  if (verification_reads > kMaximumVerificationReads)
    return false;
  if (settings_state_matches_before > kMaxNodes ||
      settings_state_matches_after > kMaxNodes ||
      about_state_matches_before > kMaxNodes ||
      about_state_matches_after > kMaxNodes ||
      ((settings_state_matches_before != 0 ||
        about_state_matches_before != 0) &&
       registration_script_calls != 0) ||
      ((settings_state_matches_after != 0 ||
        about_state_matches_after != 0) &&
       registration_script_calls != 1))
    return false;
  if (outcome == Outcome::LoadedWithoutRegistration) {
    return package == PackageId::RecompUiSeedLoadOnly &&
           construct_calls == 3 && add_string_calls == 3 &&
           add_checksum_calls == 2 && load_pak_calls == 1 &&
           load_qb_calls == 2 && registration_script_calls == 0 &&
           finalize_calls == 3 && verified_panel_count == 2 &&
           settings_state_matches_before == 0 &&
           settings_state_matches_after == 0 &&
           about_state_matches_before == 0 &&
           about_state_matches_after == 0 &&
           preload_symbols_absent == kExpectedSymbols.size() &&
           postload_symbols_verified == kExpectedSymbols.size() &&
           verification_nodes >= kExpectedSymbols.size() &&
           verification_reads >= kMinimumLoadOnlySuccessReads;
  }
  if (outcome == Outcome::RegisteredAndVerified) {
    return package == PackageId::RecompUiSeedRegisterLoaded &&
           construct_calls == 0 && add_string_calls == 0 &&
           add_checksum_calls == 0 && load_pak_calls == 0 &&
           load_qb_calls == 0 && registration_script_calls == 1 &&
           finalize_calls == 0 && verified_panel_count == 0 &&
           settings_state_matches_before == 0 &&
           settings_state_matches_after == 1 &&
           about_state_matches_before == 0 &&
           about_state_matches_after == 1 &&
           preload_symbols_absent == 0 && postload_symbols_verified == 0 &&
           verification_nodes >= 2 &&
           verification_reads >= kMinimumRegistrationOnlySuccessReads;
  }
  if (outcome == Outcome::ActivatedRegisteredState) {
    return package == PackageId::RecompUiSeedActivateRegistered &&
           construct_calls == 1 && add_string_calls == 0 &&
           add_checksum_calls == 1 && load_pak_calls == 0 &&
           load_qb_calls == 0 && registration_script_calls == 0 &&
           transition_script_calls == 1 && finalize_calls == 1 &&
           verification_reads == 0 && verification_nodes == 0 &&
           preload_symbols_absent == 0 && postload_symbols_verified == 0 &&
           verified_panel_count == 0 &&
           settings_state_matches_before == 0 &&
           settings_state_matches_after == 0 &&
           about_state_matches_before == 0 &&
           about_state_matches_after == 0;
  }
  return outcome != Outcome::LoadedAndVerified ||
         (package == PackageId::RecompUiSeed &&
          construct_calls == 3 && add_string_calls == 3 &&
          add_checksum_calls == 2 && load_pak_calls == 1 &&
          load_qb_calls == 2 && registration_script_calls == 1 &&
          finalize_calls == 3 &&
          verified_panel_count == 2 &&
          settings_state_matches_before == 0 &&
          settings_state_matches_after == 1 &&
          about_state_matches_before == 0 &&
          about_state_matches_after == 1 &&
          preload_symbols_absent == kExpectedSymbols.size() &&
          postload_symbols_verified == kExpectedSymbols.size() &&
          verification_nodes >= kExpectedSymbols.size() + 2 &&
          verification_reads >= kMinimumSuccessReads);
}

Receipt Execute(PackageId package, const Ops &ops) noexcept {
  Receipt receipt;
  receipt.package = package;
  receipt.outcome = Outcome::InvalidPackage;

  struct Restore final {
    const Ops &ops;
    Receipt &receipt;
    ~Restore() {
      if (ops.restore_stack) {
        ops.restore_stack(ops.context);
        ++receipt.stack_restores;
      }
    }
  } restore{ops, receipt};

  if (package != PackageId::RecompUiSeed &&
      package != PackageId::RecompUiSeedLoadOnly &&
      package != PackageId::RecompUiSeedRegisterLoaded &&
      package != PackageId::RecompUiSeedActivateRegistered)
    return receipt;
  if (package == PackageId::RecompUiSeedActivateRegistered) {
    if (!ops.push_zeroed || !ops.invoke || !ops.restore_stack) {
      receipt.outcome = Outcome::GuestCallUnavailable;
      return receipt;
    }
    std::uint32_t object = 0;
    if (!ops.push_zeroed(ops.context, kStructBytes, &object) || !object) {
      receipt.outcome = Outcome::StackUnavailable;
      return receipt;
    }
    const std::array<std::uint32_t, 1> construct_args{object};
    ++receipt.construct_calls;
    if (!ops.invoke(ops.context, kCStructConstruct, construct_args)) {
      receipt.outcome = Outcome::GuestCallFailed;
      return receipt;
    }
    bool transition_succeeded = false;
    {
      struct Finalize final {
        const Ops &ops;
        Receipt &receipt;
        std::uint32_t object;
        ~Finalize() {
          const std::array<std::uint32_t, 1> args{object};
          ++receipt.finalize_calls;
          if (!ops.invoke(ops.context, kCStructDestroy, args))
            receipt.outcome = Outcome::GuestCallFailed;
        }
      } finalize{ops, receipt, object};
      const std::array<std::uint32_t, 3> state_args{
          object, kStateParameter, kSettingsState};
      ++receipt.add_checksum_calls;
      if (!ops.invoke(ops.context, kCStructAddChecksum, state_args)) {
        receipt.outcome = Outcome::GuestCallFailed;
      } else {
        const std::array<std::uint32_t, 6> transition_args{
            kUiChangeStateScript, object, 0u, 0u, 0u, 0u};
        ++receipt.transition_script_calls;
        if (!ops.invoke(ops.context, kRunScript, transition_args)) {
          receipt.outcome = Outcome::GuestCallFailed;
        } else {
          transition_succeeded = true;
        }
      }
    }
    // Finalize must publish before success is selected; do not depend on NRVO
    // to make a destructor-side failure visible in the returned receipt.
    if (!transition_succeeded || receipt.outcome == Outcome::GuestCallFailed)
      return receipt;
    receipt.outcome = Outcome::ActivatedRegisteredState;
    return receipt;
  }
  if (package == PackageId::RecompUiSeedRegisterLoaded) {
    if (!ops.invoke || !ops.read || !ops.restore_stack) {
      receipt.outcome = Outcome::GuestCallUnavailable;
      return receipt;
    }
    receipt.outcome = VerifyStateBeforeRegistration(ops, receipt);
    if (receipt.outcome != Outcome::LoadedAndVerified)
      return receipt;
    const std::array<std::uint32_t, 6> registration_args{
        kRegisterSettingsStateScript, 0u, 0u, 0u, 0u, 0u};
    ++receipt.registration_script_calls;
    if (!ops.invoke(ops.context, kRunScript, registration_args)) {
      receipt.outcome = Outcome::GuestCallFailed;
      return receipt;
    }
    receipt.outcome = VerifyStateAfterRegistration(ops, receipt);
    if (receipt.outcome == Outcome::LoadedAndVerified)
      receipt.outcome = Outcome::RegisteredAndVerified;
    return receipt;
  }
  if (!ops.push_zeroed || !ops.push_string || !ops.invoke ||
      !ops.invoke_load_pak || !ops.invoke_load_qb || !ops.read ||
      !ops.restore_stack) {
    receipt.outcome = Outcome::GuestCallUnavailable;
    return receipt;
  }

  receipt.outcome = VerifyAbsentBeforeLoad(ops, receipt);
  if (receipt.outcome != Outcome::LoadedAndVerified)
    return receipt;

  {
  std::uint32_t object = 0;
  if (!ops.push_zeroed(ops.context, kStructBytes, &object) || !object) {
    receipt.outcome = Outcome::StackUnavailable;
    return receipt;
  }

  const std::array<std::uint32_t, 1> construct_args{object};
  ++receipt.construct_calls;
  if (!ops.invoke(ops.context, kCStructConstruct, construct_args)) {
    // A failed constructor did not establish an object to finalize.
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }

  struct Finalize final {
    const Ops &ops;
    Receipt &receipt;
    std::uint32_t object;
    ~Finalize() {
      const std::array<std::uint32_t, 1> args{object};
      ++receipt.finalize_calls;
      if (!ops.invoke(ops.context, kCStructDestroy, args))
        receipt.outcome = Outcome::GuestCallFailed;
    }
  } finalize{ops, receipt, object};

  std::uint32_t basename = 0;
  if (!ops.push_string(ops.context, kPakBasename, &basename) || !basename) {
    receipt.outcome = Outcome::StringUnavailable;
    return receipt;
  }
  const std::array<std::uint32_t, 3> string_args{object, 0u, basename};
  ++receipt.add_string_calls;
  if (!ops.invoke(ops.context, kCStructAddString, string_args)) {
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }

  const std::array<std::uint32_t, 3> checksum_args{object, 0u, kSplitFile};
  ++receipt.add_checksum_calls;
  if (!ops.invoke(ops.context, kCStructAddChecksum, checksum_args)) {
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }

  const std::array<std::uint32_t, 3> raw_args{object, 0u, kIsRaw};
  ++receipt.add_checksum_calls;
  if (!ops.invoke(ops.context, kCStructAddChecksum, raw_args)) {
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }

  const std::array<std::uint32_t, 2> load_args{object, 0u};
  ++receipt.load_pak_calls;
  bool load_accepted = false;
  if (!ops.invoke_load_pak(ops.context, load_args, &load_accepted)) {
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }
  if (!load_accepted) {
    receipt.outcome = Outcome::LoadPakRejected;
    return receipt;
  }
  }
  if (receipt.outcome == Outcome::GuestCallFailed)
    return receipt;

  if (!LoadFixedQbMember(ops, receipt, kRootQb) ||
      !LoadFixedQbMember(ops, receipt, kOptionsQb))
    return receipt;

  if (package == PackageId::RecompUiSeedLoadOnly) {
    receipt.outcome = VerifyAfterLoad(ops, receipt);
    if (receipt.outcome == Outcome::LoadedAndVerified)
      receipt.outcome = Outcome::LoadedWithoutRegistration;
    return receipt;
  }

  receipt.outcome = VerifyStateBeforeRegistration(ops, receipt);
  if (receipt.outcome != Outcome::LoadedAndVerified)
    return receipt;

  const std::array<std::uint32_t, 6> registration_args{
      kRegisterSettingsStateScript, 0u, 0u, 0u, 0u, 0u};
  ++receipt.registration_script_calls;
  if (!ops.invoke(ops.context, kRunScript, registration_args)) {
    receipt.outcome = Outcome::GuestCallFailed;
    return receipt;
  }

  receipt.outcome = VerifyStateAfterRegistration(ops, receipt);
  if (receipt.outcome != Outcome::LoadedAndVerified)
    return receipt;

  receipt.outcome = VerifyAfterLoad(ops, receipt);
  return receipt;
}

} // namespace thps8::thp8_seed_guest
