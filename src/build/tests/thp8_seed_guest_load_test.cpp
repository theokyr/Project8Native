#include "thp8_seed_guest_load.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

namespace {
using namespace thps8::thp8_seed_guest;

void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  std::vector<std::string> events;
  std::map<std::uint32_t, std::uint8_t> memory;
  std::uint32_t next_stack = 0x90001000u;
  std::uint32_t fail_call = 0;
  std::uint32_t fail_call_occurrence = 0;
  std::uint32_t matching_calls = 0;
  bool fail_zero = false;
  bool fail_string = false;
  bool fail_read = false;
  bool fail_read_after_load = false;
  bool loaded = false;
  std::uint32_t loaded_qbs = 0;
  bool load_pak_accepted = true;
  bool expose_before_load = false;
  bool register_settings_state = true;
  bool register_about_state = true;
  bool registration_script_ran = false;
  bool preexisting_settings_state = false;
  bool preexisting_about_state = false;
  std::uint32_t settings_state_count = 1;
  std::uint32_t settings_state_next = 0;
  std::uint32_t about_state_count = 1;
  std::uint32_t about_state_next = 0;
  bool simulate_failed_open_escape = false;

  void U32(std::uint32_t address, std::uint32_t value) {
    memory[address] = static_cast<std::uint8_t>(value >> 24);
    memory[address + 1] = static_cast<std::uint8_t>(value >> 16);
    memory[address + 2] = static_cast<std::uint8_t>(value >> 8);
    memory[address + 3] = static_cast<std::uint8_t>(value);
  }
};

bool PushZeroed(void *opaque, std::size_t size,
                std::uint32_t *address) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  f.events.push_back("push_zeroed:" + std::to_string(size));
  if (f.fail_zero)
    return false;
  *address = f.next_stack;
  f.next_stack += static_cast<std::uint32_t>(size);
  return true;
}

bool PushString(void *opaque, std::string_view value,
                std::uint32_t *address) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  f.events.push_back("push_string:" + std::string(value));
  if (f.fail_string)
    return false;
  *address = f.next_stack;
  f.next_stack += static_cast<std::uint32_t>(value.size() + 1);
  return true;
}

bool Invoke(void *opaque, std::uint32_t function,
            std::span<const std::uint32_t> args) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  std::string event = "call:" + std::to_string(function);
  for (const auto arg : args)
    event += ":" + std::to_string(arg);
  f.events.push_back(std::move(event));
  if (function == f.fail_call) {
    ++f.matching_calls;
    if (f.fail_call_occurrence == 0 ||
        f.matching_calls == f.fail_call_occurrence)
      return false;
  }
  if (function == kRunScript && args.size() == 6 &&
      args[0] == kRegisterSettingsStateScript)
    f.registration_script_ran = true;
  return true;
}

bool InvokeLoadPak(void *opaque, std::span<const std::uint32_t> args,
                   bool *accepted) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  if (!accepted || args.size() != 2 || !Invoke(opaque, kLoadPak, args))
    return false;
  if (f.simulate_failed_open_escape) {
    return InvokeScopedLoadPak(
        &f, +[](void *) { EscapeFailedOpenForActiveSeed(kSeedPakOpenReturn, 0); });
  }
  *accepted = f.load_pak_accepted;
  f.loaded_qbs = 0;
  return true;
}

bool InvokeLoadQb(void *opaque,
                  std::span<const std::uint32_t> args) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  if (args.size() != 2 || !Invoke(opaque, kLoadQb, args))
    return false;
  if (++f.loaded_qbs == 2)
    f.loaded = true;
  return true;
}

struct ScopeFixture {
  bool entered = false;
  bool after_escape = false;
  bool active_after_nested = false;
};

struct FallbackFixture {
  std::uint32_t next = 0xA0000000u;
  std::vector<std::uint32_t> sizes;
  std::vector<std::uint32_t> frees;
  bool fail = false;
};

std::uint32_t AllocateFallbackBuffer(void *opaque, std::uint32_t size) noexcept {
  auto &fixture = *static_cast<FallbackFixture *>(opaque);
  fixture.sizes.push_back(size);
  if (fixture.fail)
    return 0;
  const auto address = fixture.next;
  fixture.next += 0x1000u;
  return address;
}

void FreeFallbackBuffer(void *opaque, std::uint32_t address) noexcept {
  static_cast<FallbackFixture *>(opaque)->frees.push_back(address);
}

void NullSeedOpen(void *opaque) {
  auto &fixture = *static_cast<ScopeFixture *>(opaque);
  fixture.entered = SeedInvocationScopeActiveForTesting();
  EscapeFailedOpenForActiveSeed(kSeedPakOpenReturn, 0);
  fixture.after_escape = true;
}

void NullSeedPabOpen(void *opaque) {
  auto &fixture = *static_cast<ScopeFixture *>(opaque);
  fixture.entered = SeedInvocationScopeActiveForTesting();
  EscapeFailedOpenForActiveSeed(kSeedPabOpenReturn, 0);
  fixture.after_escape = true;
}

void UnrelatedNullOpen(void *opaque) {
  auto &fixture = *static_cast<ScopeFixture *>(opaque);
  fixture.entered = SeedInvocationScopeActiveForTesting();
  EscapeFailedOpenForActiveSeed(0x12345678u, 0);
  fixture.after_escape = true;
}

void SuccessfulSeedOpen(void *opaque) {
  auto &fixture = *static_cast<ScopeFixture *>(opaque);
  fixture.entered = SeedInvocationScopeActiveForTesting();
  EscapeFailedOpenForActiveSeed(kSeedPabOpenReturn, 1);
  fixture.after_escape = true;
}

void NestedSeedOpen(void *opaque) {
  auto &fixture = *static_cast<ScopeFixture *>(opaque);
  ScopeFixture inner;
  Check(!InvokeScopedLoadPak(&inner, &NullSeedOpen),
        "inner failed-open escapes only inner scope");
  fixture.active_after_nested = SeedInvocationScopeActiveForTesting();
}

struct OrdinaryFault final {};
void ThrowOrdinaryFault(void *) { throw OrdinaryFault{}; }

bool Read(void *opaque, std::uint32_t address, void *destination,
          std::size_t size) noexcept {
  auto &f = *static_cast<Fixture *>(opaque);
  if (f.fail_read || (f.loaded && f.fail_read_after_load))
    return false;
  constexpr std::uint32_t table = 0x90004000u;
  constexpr std::uint32_t state_table = 0x90005000u;
  constexpr std::uint32_t state_buckets = 0x90006000u;
  constexpr std::uint32_t settings_wrapper = 0x90007100u;
  constexpr std::uint32_t about_wrapper = 0x90007200u;
  if (size == 4 && address == state_table + 8u) {
    const bool settings_visible = f.preexisting_settings_state ||
        (f.registration_script_ran && f.register_settings_state);
    const bool about_visible = f.preexisting_about_state ||
        (f.registration_script_ran && f.register_about_state);
    const auto value = (settings_visible ? f.settings_state_count : 0u) +
                       (about_visible ? f.about_state_count : 0u);
    const std::array<std::uint8_t, 4> bytes{
        static_cast<std::uint8_t>(value >> 24),
        static_cast<std::uint8_t>(value >> 16),
        static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value)};
    std::memcpy(destination, bytes.data(), bytes.size());
    return true;
  }
  const auto settings_bucket =
      state_buckets + (kSettingsState & 0xFu) * 12u;
  const auto about_bucket = state_buckets + (kAboutState & 0xFu) * 12u;
  const bool settings_address = address >= settings_bucket &&
      address <= settings_bucket + 8u &&
      ((address - settings_bucket) & 3u) == 0u;
  const bool about_address = address >= about_bucket &&
      address <= about_bucket + 8u &&
      ((address - about_bucket) & 3u) == 0u;
  if (size == 4 && (settings_address || about_address)) {
    const bool settings_visible = f.preexisting_settings_state ||
        (f.registration_script_ran && f.register_settings_state);
    const bool about_visible = f.preexisting_about_state ||
        (f.registration_script_ran && f.register_about_state);
    const auto bucket = settings_address ? settings_bucket : about_bucket;
    const auto visible = settings_address ? settings_visible : about_visible;
    const auto key = settings_address ? kSettingsState : kAboutState;
    const auto wrapper = settings_address ? settings_wrapper : about_wrapper;
    const auto next = settings_address ? f.settings_state_next
                                       : f.about_state_next;
    std::uint32_t value = 0;
    if (visible) {
      if (address == bucket)
        value = key;
      else if (address == bucket + 4u)
        value = wrapper;
      else
        value = next;
    }
    const std::array<std::uint8_t, 4> bytes{
        static_cast<std::uint8_t>(value >> 24),
        static_cast<std::uint8_t>(value >> 16),
        static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value)};
    std::memcpy(destination, bytes.data(), bytes.size());
    return true;
  }
  if (!f.loaded && !f.expose_before_load && size == 4) {
    for (const auto key : {kPanelCount, kPanelScale, kPanelTone, kItemCount}) {
      if (address == table + ((key << 2) & 0x1FFFCu)) {
        std::memset(destination, 0, size);
        return true;
      }
    }
  }
  auto *out = static_cast<std::uint8_t *>(destination);
  for (std::size_t i = 0; i < size; ++i) {
    const auto it = f.memory.find(address + static_cast<std::uint32_t>(i));
    if (it == f.memory.end())
      return false;
    out[i] = it->second;
  }
  return true;
}

void Restore(void *opaque) noexcept {
  static_cast<Fixture *>(opaque)->events.push_back("restore");
}

Ops MakeOps(Fixture &fixture) {
  return {&fixture, &PushZeroed, &PushString, &Invoke, &InvokeLoadPak,
          &InvokeLoadQb, &Read, &Restore};
}

std::uint32_t Node(std::size_t index) {
  return 0x90002000u + static_cast<std::uint32_t>(index * 0x100u);
}

void PutSymbol(Fixture &fixture, std::size_t index, std::uint32_t key,
               std::uint8_t type, std::uint32_t value) {
  constexpr std::uint32_t table = 0x90004000u;
  const auto node = Node(index);
  fixture.U32(table + ((key << 2) & 0x1FFFCu), node);
  fixture.memory[node + 2] = type;
  fixture.U32(node + 4, key);
  fixture.U32(node + 12, value);
  fixture.U32(node + 16, 0u);
}

void SeedSuccessMemory(Fixture &fixture) {
  constexpr std::uint32_t table = 0x90004000u;
  fixture.U32(kGlobalSymbolTablePointer, table);
  constexpr std::uint32_t state_table = 0x90005000u;
  constexpr std::uint32_t state_buckets = 0x90006000u;
  constexpr std::uint32_t settings_wrapper = 0x90007100u;
  constexpr std::uint32_t about_wrapper = 0x90007200u;
  constexpr std::uint32_t settings_owned = 0x90007300u;
  constexpr std::uint32_t about_owned = 0x90007400u;
  fixture.U32(kUiStateManagerPointer, state_table);
  fixture.U32(state_table, 4u);
  fixture.U32(state_table + 4u, state_buckets);
  fixture.U32(state_table + 8u, 0u);
  fixture.U32(settings_wrapper + 4u, settings_owned);
  fixture.U32(about_wrapper + 4u, about_owned);
  PutSymbol(fixture, 0, kPanelCount, kIntegerSymbolType, 2u);
  PutSymbol(fixture, 1, kPanelScale, kFloatSymbolType, 0x3F800000u);
  PutSymbol(fixture, 2, kPanelTone, kQbKeySymbolType, kThp8Tone);
  PutSymbol(fixture, 3, kItemCount, kIntegerSymbolType, 3u);
}

void TestExactFixedCallAndPrivacyContract() {
  static_assert(std::is_trivially_copyable_v<Receipt>);
  Fixture f;
  SeedSuccessMemory(f);
  const auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.Success(), "fixed package succeeds");
  Check(receipt.ConservationValid(), "success equations hold");
  Check(receipt.construct_calls == 3 && receipt.add_string_calls == 3 &&
            receipt.add_checksum_calls == 2 && receipt.load_pak_calls == 1 &&
            receipt.load_qb_calls == 2 &&
            receipt.registration_script_calls == 1 &&
            receipt.finalize_calls == 3 &&
            receipt.stack_restores == 1,
        "one exact lifecycle");
  Check(receipt.verified_panel_count == 2 &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 1 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 1 &&
            receipt.preload_symbols_absent == 4 &&
            receipt.postload_symbols_verified == 4 &&
            receipt.verification_reads == 58,
        "fixed global and state witnesses published without addresses");
  auto impossible = receipt;
  impossible.verification_reads = 200000u;
  Check(!impossible.ConservationValid(),
        "receipt above the eight bounded traversals is rejected");

  const std::uint32_t object = 0x90001000u;
  const std::uint32_t basename = object + 16u;
  const std::uint32_t root_object =
      basename + static_cast<std::uint32_t>(kPakBasename.size()) + 1u;
  const std::uint32_t root_path = root_object + 16u;
  const std::uint32_t options_object =
      root_path + static_cast<std::uint32_t>(kRootQb.size()) + 1u;
  const std::uint32_t options_path = options_object + 16u;
  const std::vector<std::string> expected{
      "push_zeroed:16",
      "call:" + std::to_string(kCStructConstruct) + ":" +
          std::to_string(object),
      "push_string:" + std::string(kPakBasename),
      "call:" + std::to_string(kCStructAddString) + ":" +
          std::to_string(object) + ":0:" + std::to_string(basename),
      "call:" + std::to_string(kCStructAddChecksum) + ":" +
          std::to_string(object) + ":0:" + std::to_string(kSplitFile),
      "call:" + std::to_string(kCStructAddChecksum) + ":" +
          std::to_string(object) + ":0:" + std::to_string(kIsRaw),
      "call:" + std::to_string(kLoadPak) + ":" + std::to_string(object) +
          ":0",
      "call:" + std::to_string(kCStructDestroy) + ":" +
          std::to_string(object),
      "push_zeroed:16",
      "call:" + std::to_string(kCStructConstruct) + ":" +
          std::to_string(root_object),
      "push_string:" + std::string(kRootQb),
      "call:" + std::to_string(kCStructAddString) + ":" +
          std::to_string(root_object) + ":0:" + std::to_string(root_path),
      "call:" + std::to_string(kLoadQb) + ":" +
          std::to_string(root_object) + ":0",
      "call:" + std::to_string(kCStructDestroy) + ":" +
          std::to_string(root_object),
      "push_zeroed:16",
      "call:" + std::to_string(kCStructConstruct) + ":" +
          std::to_string(options_object),
      "push_string:" + std::string(kOptionsQb),
      "call:" + std::to_string(kCStructAddString) + ":" +
          std::to_string(options_object) + ":0:" +
          std::to_string(options_path),
      "call:" + std::to_string(kLoadQb) + ":" +
          std::to_string(options_object) + ":0",
      "call:" + std::to_string(kCStructDestroy) + ":" +
          std::to_string(options_object),
      "call:" + std::to_string(kRunScript) + ":" +
          std::to_string(kRegisterSettingsStateScript) + ":0:0:0:0:0",
      "restore"};
  Check(f.events == expected, "exact unnamed fields and finalize-before-restore");
}

void TestLoadOnlyStopsBeforeRegistration() {
  Fixture fixture;
  SeedSuccessMemory(fixture);
  const auto receipt =
      Execute(PackageId::RecompUiSeedLoadOnly, MakeOps(fixture));
  Check(receipt.outcome == Outcome::LoadedWithoutRegistration &&
            receipt.Success() && receipt.ConservationValid(),
        "load-only mode verifies both QB members without registration");
  Check(receipt.load_pak_calls == 1 && receipt.load_qb_calls == 2 &&
            receipt.registration_script_calls == 0 &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 0 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 0 &&
            receipt.postload_symbols_verified == 4,
        "load-only receipt closes the exact pre-registration boundary");
  Check(std::none_of(fixture.events.begin(), fixture.events.end(),
                     [](const std::string &event) {
                       return event.starts_with(
                           "call:" + std::to_string(kRunScript));
                     }),
        "load-only mode never enters the retail script runner");
}

void TestRegistrationOnlyUsesAlreadyLoadedState() {
  Fixture fixture;
  SeedSuccessMemory(fixture);
  const auto receipt =
      Execute(PackageId::RecompUiSeedRegisterLoaded, MakeOps(fixture));
  Check(receipt.outcome == Outcome::RegisteredAndVerified &&
            receipt.Success() && receipt.ConservationValid(),
        "registration-only mode closes the deferred state insertion");
  Check(receipt.construct_calls == 0 && receipt.add_string_calls == 0 &&
            receipt.add_checksum_calls == 0 && receipt.load_pak_calls == 0 &&
            receipt.load_qb_calls == 0 &&
            receipt.registration_script_calls == 1 &&
            receipt.finalize_calls == 0 && receipt.stack_restores == 1 &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 1 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 1 &&
            receipt.verification_reads == 30,
        "registration-only mode performs no package or QB load work");
  const std::vector<std::string> expected{
      "call:" + std::to_string(kRunScript) + ":" +
          std::to_string(kRegisterSettingsStateScript) + ":0:0:0:0:0",
      "restore"};
  Check(fixture.events == expected,
        "registration-only mode invokes exactly one fixed script then restores");
}

void TestActivationUsesOneOwnedParameterStruct() {
  Fixture fixture;
  const auto receipt =
      Execute(PackageId::RecompUiSeedActivateRegistered, MakeOps(fixture));
  Check(receipt.outcome == Outcome::ActivatedRegisteredState &&
            receipt.Success() && receipt.ConservationValid(),
        "activation-only mode closes the fixed state transition lifecycle");
  Check(receipt.construct_calls == 1 && receipt.add_string_calls == 0 &&
            receipt.add_checksum_calls == 1 && receipt.load_pak_calls == 0 &&
            receipt.load_qb_calls == 0 &&
            receipt.registration_script_calls == 0 &&
            receipt.transition_script_calls == 1 &&
            receipt.finalize_calls == 1 && receipt.stack_restores == 1 &&
            receipt.verification_reads == 0,
        "activation-only receipt accounts for one parameter object");
  constexpr std::uint32_t object = 0x90001000u;
  const std::vector<std::string> expected{
      "push_zeroed:16",
      "call:" + std::to_string(kCStructConstruct) + ":" +
          std::to_string(object),
      "call:" + std::to_string(kCStructAddChecksum) + ":" +
          std::to_string(object) + ":" + std::to_string(kStateParameter) +
          ":" + std::to_string(kSettingsState),
      "call:" + std::to_string(kRunScript) + ":" +
          std::to_string(kUiChangeStateScript) + ":" +
          std::to_string(object) + ":0:0:0:0",
      "call:" + std::to_string(kCStructDestroy) + ":" +
          std::to_string(object),
      "restore"};
  Check(fixture.events == expected,
        "activation ABI and construct-add-run-destroy-restore order are exact");

  fixture = {};
  fixture.fail_call = kRunScript;
  const auto failed =
      Execute(PackageId::RecompUiSeedActivateRegistered, MakeOps(fixture));
  Check(failed.outcome == Outcome::GuestCallFailed &&
            failed.construct_calls == 1 && failed.add_checksum_calls == 1 &&
            failed.transition_script_calls == 1 &&
            failed.finalize_calls == 1 && failed.stack_restores == 1 &&
            failed.ConservationValid(),
        "transition failure still destroys the CStruct before stack restore");

  fixture = {};
  fixture.fail_call = kCStructDestroy;
  const auto destroy_failed =
      Execute(PackageId::RecompUiSeedActivateRegistered, MakeOps(fixture));
  Check(destroy_failed.outcome == Outcome::GuestCallFailed &&
            !destroy_failed.Success() &&
            destroy_failed.construct_calls == 1 &&
            destroy_failed.add_checksum_calls == 1 &&
            destroy_failed.transition_script_calls == 1 &&
            destroy_failed.finalize_calls == 1 &&
            destroy_failed.stack_restores == 1 &&
            destroy_failed.ConservationValid(),
        "destroy failure remains authoritative in the returned receipt");
}

void TestStateRegistrationPresenceContract() {
  Fixture missing_settings;
  SeedSuccessMemory(missing_settings);
  missing_settings.register_settings_state = false;
  auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(missing_settings));
  Check(receipt.outcome == Outcome::StateVerificationMissing &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 0 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 0 &&
            receipt.registration_script_calls == 1 &&
            receipt.ConservationValid(),
        "registration missing Settings cannot satisfy the paired witness");

  Fixture missing;
  SeedSuccessMemory(missing);
  missing.register_about_state = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(missing));
  Check(receipt.outcome == Outcome::StateVerificationMissing &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 1 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 0 &&
            receipt.registration_script_calls == 1 &&
            receipt.ConservationValid(),
        "registration missing About cannot satisfy the paired witness");

  Fixture preexisting;
  SeedSuccessMemory(preexisting);
  preexisting.preexisting_settings_state = true;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(preexisting));
  Check(receipt.outcome == Outcome::PreexistingState &&
            receipt.settings_state_matches_before == 1 &&
            receipt.settings_state_matches_after == 0 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 0 &&
            receipt.registration_script_calls == 0 &&
            receipt.ConservationValid(),
        "preexisting Settings stops before the aggregate registration script");

  Fixture preexisting_about;
  SeedSuccessMemory(preexisting_about);
  preexisting_about.preexisting_about_state = true;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(preexisting_about));
  Check(receipt.outcome == Outcome::PreexistingState &&
            receipt.settings_state_matches_before == 0 &&
            receipt.about_state_matches_before == 1 &&
            receipt.registration_script_calls == 0 &&
            receipt.ConservationValid(),
        "preexisting About stops before the aggregate registration script");

  Fixture duplicate;
  SeedSuccessMemory(duplicate);
  constexpr std::uint32_t buckets = 0x90006000u;
  constexpr std::uint32_t first = buckets + (kSettingsState & 0xFu) * 12u;
  constexpr std::uint32_t second = 0x90007500u;
  constexpr std::uint32_t wrapper = 0x90007600u;
  constexpr std::uint32_t owned = 0x90007700u;
  duplicate.settings_state_count = 2u;
  duplicate.settings_state_next = second;
  duplicate.U32(second, kSettingsState);
  duplicate.U32(second + 4u, wrapper);
  duplicate.U32(second + 8u, 0u);
  duplicate.U32(wrapper + 4u, owned);
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(duplicate));
  Check(receipt.outcome == Outcome::DuplicateStateRegistration &&
            receipt.settings_state_matches_before == 0 &&
            receipt.settings_state_matches_after == 2 &&
            receipt.about_state_matches_before == 0 &&
            receipt.about_state_matches_after == 0 &&
            receipt.ConservationValid(),
        "duplicate state keys cannot satisfy the positive witness");

  Fixture duplicate_about;
  SeedSuccessMemory(duplicate_about);
  constexpr std::uint32_t about_second = 0x90007800u;
  constexpr std::uint32_t about_wrapper = 0x90007900u;
  constexpr std::uint32_t about_owned = 0x90007A00u;
  duplicate_about.about_state_count = 2u;
  duplicate_about.about_state_next = about_second;
  duplicate_about.U32(about_second, kAboutState);
  duplicate_about.U32(about_second + 4u, about_wrapper);
  duplicate_about.U32(about_second + 8u, 0u);
  duplicate_about.U32(about_wrapper + 4u, about_owned);
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(duplicate_about));
  Check(receipt.outcome == Outcome::DuplicateStateRegistration &&
            receipt.settings_state_matches_after == 1 &&
            receipt.about_state_matches_after == 2 &&
            receipt.ConservationValid(),
        "duplicate About keys cannot satisfy the positive witness");

  Fixture cycle;
  SeedSuccessMemory(cycle);
  cycle.settings_state_count = 2u;
  cycle.settings_state_next = first;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(cycle));
  Check(receipt.outcome == Outcome::StateVerificationMalformed,
        "state-table cycle is classified as malformed");
  Check(receipt.ConservationValid(),
        "state-table cycle fails closed within the fixed node bound");

  Fixture read_fault;
  SeedSuccessMemory(read_fault);
  read_fault.fail_read_after_load = true;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(read_fault));
  Check(receipt.outcome == Outcome::StateVerificationReadFailed &&
            receipt.registration_script_calls == 0 &&
            receipt.ConservationValid(),
        "state-table read fault is distinct and stops before script");
}

void TestUniqueBoundedReadOnlyTraversal() {
  Fixture f;
  constexpr std::uint32_t first = 0x90003000u;
  constexpr std::uint32_t second = 0x90003100u;
  SeedSuccessMemory(f);
  constexpr std::uint32_t table = 0x90004000u;
  f.U32(table + ((kPanelCount << 2) & 0x1FFFCu), first);
  f.U32(first + 4, 0x11111111u);
  f.U32(first + 16, second);
  f.memory[second + 2] = kIntegerSymbolType;
  f.U32(second + 4, kPanelCount);
  f.U32(second + 12, 2u);
  auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.Success() && receipt.verification_nodes == 7,
        "two-node panel chain, three direct globals, and both states are counted");

  f.events.clear();
  f.U32(second + 4, 0x22222222u);
  f.U32(second + 16, first);
  f.loaded = false;
  f.registration_script_ran = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.outcome == Outcome::VerificationMalformed &&
            receipt.ConservationValid(),
        "cycle fails closed within bound");
}

void TestMismatchMissingAndReadFaults() {
  Fixture f;
  SeedSuccessMemory(f);
  constexpr std::uint32_t node = 0x90002000u;
  f.memory[node + 2] = 2u;
  auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.outcome == Outcome::VerificationMismatch,
        "wrong symbol type rejected");
  f.loaded = false;
  f.memory[node + 2] = kIntegerSymbolType;
  f.U32(node + 12, 3u);
  f.registration_script_ran = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.outcome == Outcome::VerificationMismatch,
        "wrong value rejected");
  f.loaded = false;
  f.U32(node + 4, 0x12121212u);
  f.U32(node + 16, 0u);
  f.registration_script_ran = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.outcome == Outcome::PartialRegistration,
        "one missing key reports partial registration");
  f.loaded = false;
  f.fail_read_after_load = true;
  f.registration_script_ran = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
  Check(receipt.outcome == Outcome::StateVerificationReadFailed,
        "first post-load read fault is rejected at state verification");
}

void TestPreexistingAndPartialRegistrationCannotMasqueradeAsLoad() {
  Fixture preexisting;
  SeedSuccessMemory(preexisting);
  preexisting.expose_before_load = true;
  auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(preexisting));
  Check(receipt.outcome == Outcome::PreexistingSymbol &&
            receipt.construct_calls == 0 && receipt.load_pak_calls == 0,
        "preexisting collision makes no guest call");

  Fixture partial;
  SeedSuccessMemory(partial);
  constexpr std::uint32_t table = 0x90004000u;
  partial.U32(table + ((kPanelTone << 2) & 0x1FFFCu), 0u);
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(partial));
  Check(receipt.outcome == Outcome::PartialRegistration &&
            receipt.postload_symbols_verified == 3,
        "child-QB partial registration is distinct");

  Fixture missing;
  SeedSuccessMemory(missing);
  for (const auto key : {kPanelCount, kPanelScale, kPanelTone, kItemCount})
    missing.U32(table + ((key << 2) & 0x1FFFCu), 0u);
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(missing));
  Check(receipt.outcome == Outcome::VerificationMissing &&
            receipt.postload_symbols_verified == 0,
        "complete registration absence is distinct");
}

void TestEveryFixedGlobalRequiresExactTypeAndValue() {
  constexpr std::array<std::uint8_t, 4> types{
      kIntegerSymbolType, kFloatSymbolType, kQbKeySymbolType,
      kIntegerSymbolType};
  constexpr std::array<std::uint32_t, 4> values{
      2u, 0x3F800000u, kThp8Tone, 3u};
  for (std::size_t index = 0; index < types.size(); ++index) {
    Fixture wrong_type;
    SeedSuccessMemory(wrong_type);
    wrong_type.memory[Node(index) + 2] =
        static_cast<std::uint8_t>(types[index] + 1u);
    auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(wrong_type));
    Check(receipt.outcome == Outcome::VerificationMismatch,
          "each fixed global enforces its type");

    Fixture wrong_value;
    SeedSuccessMemory(wrong_value);
    wrong_value.U32(Node(index) + 12, values[index] ^ 1u);
    receipt = Execute(PackageId::RecompUiSeed, MakeOps(wrong_value));
    Check(receipt.outcome == Outcome::VerificationMismatch,
          "each fixed global enforces its value bits");
  }
}

void TestEveryGuestFailureFinalizesAndRestores() {
  for (const auto failed : std::array{kCStructConstruct, kCStructAddString,
                                      kCStructAddChecksum, kLoadPak,
                                      kLoadQb, kCStructDestroy, kRunScript}) {
    Fixture f;
    SeedSuccessMemory(f);
    f.fail_call = failed;
    const auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(f));
    Check(receipt.outcome == Outcome::GuestCallFailed,
          "guest call failure typed");
    Check(receipt.stack_restores == 1, "failure restores once");
    if (failed == kCStructConstruct)
      Check(receipt.finalize_calls == 0, "failed constructor not finalized");
    else
      Check(receipt.finalize_calls >= 1,
            "each constructed object is finalized once");
    Check(receipt.ConservationValid(), "failure equations hold");
    if (failed == kRunScript)
      Check(receipt.registration_script_calls == 1 &&
                receipt.load_qb_calls == 2 && receipt.finalize_calls == 3,
            "registration transport failure follows both finalized LoadQBs");
  }

  Fixture second_checksum;
  SeedSuccessMemory(second_checksum);
  second_checksum.fail_call = kCStructAddChecksum;
  second_checksum.fail_call_occurrence = 2;
  auto second_checksum_receipt =
      Execute(PackageId::RecompUiSeed, MakeOps(second_checksum));
  Check(second_checksum_receipt.outcome == Outcome::GuestCallFailed &&
            second_checksum_receipt.add_checksum_calls == 2 &&
            second_checksum_receipt.load_pak_calls == 0 &&
            second_checksum_receipt.finalize_calls == 1 &&
            second_checksum_receipt.ConservationValid(),
        "second raw-mode checksum failure finalizes before load");

  Fixture second_qb;
  SeedSuccessMemory(second_qb);
  second_qb.fail_call = kLoadQb;
  second_qb.fail_call_occurrence = 2;
  const auto second_qb_receipt =
      Execute(PackageId::RecompUiSeed, MakeOps(second_qb));
  Check(second_qb_receipt.outcome == Outcome::GuestCallFailed &&
            second_qb_receipt.load_qb_calls == 2 &&
            second_qb_receipt.construct_calls == 3 &&
            second_qb_receipt.finalize_calls == 3 &&
            second_qb_receipt.stack_restores == 1 &&
            second_qb_receipt.ConservationValid(),
        "second fixed LoadQB failure finalizes every parameter struct");

  for (const auto failed_finalize : {2u, 3u}) {
    Fixture finalize;
    SeedSuccessMemory(finalize);
    finalize.fail_call = kCStructDestroy;
    finalize.fail_call_occurrence = failed_finalize;
    const auto finalize_receipt =
        Execute(PackageId::RecompUiSeed, MakeOps(finalize));
    Check(finalize_receipt.outcome == Outcome::GuestCallFailed &&
              finalize_receipt.construct_calls == failed_finalize &&
              finalize_receipt.finalize_calls == failed_finalize &&
              finalize_receipt.load_qb_calls == failed_finalize - 1u &&
              finalize_receipt.stack_restores == 1 &&
              finalize_receipt.ConservationValid(),
          "each LoadQB finalizer failure stops the sequence cleanly");
  }

  Fixture stack;
  SeedSuccessMemory(stack);
  stack.fail_zero = true;
  auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(stack));
  Check(receipt.outcome == Outcome::StackUnavailable &&
            receipt.stack_restores == 1 && receipt.construct_calls == 0,
        "stack rejection attempts no guest call");

  Fixture rejected;
  SeedSuccessMemory(rejected);
  rejected.load_pak_accepted = false;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(rejected));
  Check(receipt.outcome == Outcome::LoadPakRejected &&
            receipt.load_pak_calls == 1 && receipt.finalize_calls == 1 &&
            receipt.stack_restores == 1 &&
            receipt.postload_symbols_verified == 0 &&
            receipt.ConservationValid(),
        "retail LoadPak false return is terminal before post-load verification");

  Fixture string;
  SeedSuccessMemory(string);
  string.fail_string = true;
  receipt = Execute(PackageId::RecompUiSeed, MakeOps(string));
  Check(receipt.outcome == Outcome::StringUnavailable &&
            receipt.finalize_calls == 1 && receipt.load_pak_calls == 0,
        "string rejection finalizes without loading");

  Fixture invalid;
  receipt = Execute(static_cast<PackageId>(99), MakeOps(invalid));
  Check(receipt.outcome == Outcome::InvalidPackage && invalid.events.size() == 1 &&
            invalid.events[0] == "restore",
        "unsupported package performs no guest operation");
}

void TestScopedFailedOpenContainmentAndTlsRestoration() {
  Check(!SeedInvocationScopeActiveForTesting(), "scope starts null");
  // TLS-null ordinary loads, even at the same caller address, are unchanged.
  EscapeFailedOpenForActiveSeed(kSeedPakOpenReturn, 0);
  EscapeFailedOpenForActiveSeed(0x12345678u, 0);

  ScopeFixture failed;
  Check(!InvokeScopedLoadPak(&failed, &NullSeedOpen),
        "seed null open returns contained failure");
  Check(failed.entered && !failed.after_escape,
        "private escape occurs before caller continuation");
  Check(!SeedInvocationScopeActiveForTesting(),
        "failed scope restores null TLS");

  ScopeFixture failed_pab;
  Check(!InvokeScopedLoadPak(&failed_pab, &NullSeedPabOpen) &&
            failed_pab.entered && !failed_pab.after_escape,
        "seed PAB null uses the same contained escape");

  ScopeFixture unrelated;
  Check(InvokeScopedLoadPak(&unrelated, &UnrelatedNullOpen) &&
            unrelated.entered && unrelated.after_escape,
        "unrelated LR stays ordinary even inside seed scope");

  ScopeFixture success;
  Check(InvokeScopedLoadPak(&success, &SuccessfulSeedOpen),
        "non-null seed open returns normally");
  Check(success.entered && success.after_escape,
        "normal seed continuation remains intact");
  Check(!SeedInvocationScopeActiveForTesting(),
        "successful scope restores null TLS");

  ScopeFixture outer;
  Check(InvokeScopedLoadPak(&outer, &NestedSeedOpen),
        "outer scope survives contained inner escape");
  Check(outer.active_after_nested && !SeedInvocationScopeActiveForTesting(),
        "stacked TLS restores predecessor then null");

  bool ordinary_propagated = false;
  try {
    (void)InvokeScopedLoadPak(nullptr, &ThrowOrdinaryFault);
  } catch (const OrdinaryFault &) {
    ordinary_propagated = true;
  }
  Check(ordinary_propagated && !SeedInvocationScopeActiveForTesting(),
        "scope catches only its private sentinel and restores TLS on faults");

  Fixture load;
  SeedSuccessMemory(load);
  load.simulate_failed_open_escape = true;
  const auto receipt = Execute(PackageId::RecompUiSeed, MakeOps(load));
  Check(receipt.outcome == Outcome::GuestCallFailed &&
            receipt.load_pak_calls == 1 && receipt.finalize_calls == 1 &&
            receipt.stack_restores == 1 && receipt.ConservationValid(),
        "contained null produces terminal failure with destructor and restore");
}

void TestScopedSystemHeapFallbackOwnership() {
  FallbackFixture fixture;
  auto call = +[](void *opaque) {
    auto &f = *static_cast<FallbackFixture *>(opaque);
    Check(TryAllocateFallbackForActiveSeed(
              0x12345678u, 0, 4096, &f, &AllocateFallbackBuffer,
              &FreeFallbackBuffer) == 0,
          "unrelated allocator LR stays retail-null");
    Check(TryAllocateFallbackForActiveSeed(
              kSeedPakAllocateReturn, 0x1234u, 4096, &f,
              &AllocateFallbackBuffer, &FreeFallbackBuffer) == 0x1234u,
          "nonnull retail allocation passes through");
    const auto pak = TryAllocateFallbackForActiveSeed(
        kSeedPakAllocateReturn, 0, 4096, &f, &AllocateFallbackBuffer,
        &FreeFallbackBuffer);
    const auto pab = TryAllocateFallbackForActiveSeed(
        kSeedPabAllocateReturn, 0, 2048, &f, &AllocateFallbackBuffer,
        &FreeFallbackBuffer);
    Check(pak != 0 && pab != 0 && pak != pab,
          "split PAK and PAB occupy the two fixed fallback slots");
    Check(TryAllocateFallbackForActiveSeed(
              kSeedNonSplitPakAllocateReturn, 0, 1024, &f,
              &AllocateFallbackBuffer, &FreeFallbackBuffer) == 0,
          "unexpected third fallback is immediately rejected");
    Check(f.frees.size() == 1,
          "capacity rejection immediately releases its system allocation");
    Check(ConsumeFallbackFree(pak) && ConsumeFallbackFree(pab),
          "retail unload consumes both registered fallback bases");
    Check(!ConsumeFallbackFree(pak) && !ConsumeFallbackFree(0xDEADBEEFu),
          "duplicate and foreign frees remain retail-owned");
    const auto zero_sized = TryAllocateFallbackForActiveSeed(
        kSeedNonSplitPakAllocateReturn, 0, 0, &f, &AllocateFallbackBuffer,
        &FreeFallbackBuffer);
    Check(zero_sized != 0 && ConsumeFallbackFree(zero_sized),
          "exact zero-size seed allocation uses the fixed fixture size");
  };
  Check(InvokeScopedLoadPak(&fixture, call),
        "fallback ownership exercise returns through seed scope");
  Check(fixture.sizes ==
            std::vector<std::uint32_t>({4096, 2048, 1024, 4096}),
        "only exact null seed allocations call the fallback allocator");
  Check(fixture.frees.size() == 4,
        "capacity rejection and three unloads each free exactly once");

  Check(TryAllocateFallbackForActiveSeed(
            kSeedPakAllocateReturn, 0, 4096, &fixture,
            &AllocateFallbackBuffer, &FreeFallbackBuffer) == 0,
        "inactive scope never allocates");
  fixture.fail = true;
  Check(InvokeScopedLoadPak(&fixture, +[](void *opaque) {
          auto &f = *static_cast<FallbackFixture *>(opaque);
          Check(TryAllocateFallbackForActiveSeed(
                    kSeedPakAllocateReturn, 0, 4096, &f,
                    &AllocateFallbackBuffer, &FreeFallbackBuffer) == 0,
                "system allocation failure remains retail-null");
        }),
        "allocation failure returns normally through seed scope");
}

} // namespace

int main() {
  TestExactFixedCallAndPrivacyContract();
  TestLoadOnlyStopsBeforeRegistration();
  TestRegistrationOnlyUsesAlreadyLoadedState();
  TestActivationUsesOneOwnedParameterStruct();
  TestStateRegistrationPresenceContract();
  TestUniqueBoundedReadOnlyTraversal();
  TestMismatchMissingAndReadFaults();
  TestPreexistingAndPartialRegistrationCannotMasqueradeAsLoad();
  TestEveryFixedGlobalRequiresExactTypeAndValue();
  TestEveryGuestFailureFinalizesAndRestores();
  TestScopedFailedOpenContainmentAndTlsRestoration();
  TestScopedSystemHeapFallbackOwnership();
  std::cout << "thp8 seed guest load tests passed\n";
}
