#include "title_state_hooks.h"

#include <rex/ppc/context.h>

#include "sdk_generation.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <latch>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using thps8::hooks::InstallStatus;
using thps8::hooks::InstallStatusName;
using thps8::hooks::SettingsMenuCallbacks;
using thps8::hooks::TitleStateHooks;
namespace fs = std::filesystem;

fs::path seed_fixture_root;

struct ManagedSeedRoot {
  fs::path root;
  ManagedSeedRoot() {
    static std::uint32_t sequence = 0;
    root = fs::temp_directory_path() /
           ("thp8-v167-hook-seed-" + std::to_string(++sequence));
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root / "DATA/thp8/seed");
    fs::copy_file(seed_fixture_root / "recomp_ui_seed.pak",
                  root / "DATA/thp8/seed/recomp_ui_seed.pak.xen");
    fs::copy_file(seed_fixture_root / "recomp_ui_seed.pab",
                  root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
    for (const auto *leaf : {"recomp_ui_seed.pak.xen",
                             "recomp_ui_seed.pab.xen"}) {
      fs::permissions(root / "DATA/thp8/seed" / leaf,
                      fs::perms::owner_read | fs::perms::owner_write |
                          fs::perms::group_read | fs::perms::others_read,
                      fs::perm_options::replace);
    }
  }
  ~ManagedSeedRoot() {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }
};

void Check(bool condition, const char *expression) {
  if (condition)
    return;
  std::cerr << "FAIL: " << expression << '\n';
  std::exit(1);
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression)

std::size_t CountOccurrences(std::string_view text, std::string_view needle);

struct FrontendMemory {
  bool available = true;
  std::uint32_t word = 0;
  std::size_t reads = 0;
};

bool ReadFrontend(void *opaque, std::uint32_t address, void *destination,
                  std::size_t byte_count) {
  auto &memory = *static_cast<FrontendMemory *>(opaque);
  ++memory.reads;
  if (!memory.available)
    return false;
  constexpr std::uint32_t kOwner = 0x1000u;
  constexpr std::uint32_t kState = 0x2000u;
  constexpr std::uint32_t kMap = 0x3000u;
  constexpr std::uint32_t kBuckets = 0x4000u;
  constexpr std::uint32_t kValue = 0x5000u;
  constexpr std::uint32_t kKey = 5u;
  constexpr std::uint32_t kEntry = kBuckets + 12u;
  const auto word_at = [&](std::uint32_t aligned) -> std::optional<std::uint32_t> {
    switch (aligned) {
    case thps8::state::kFrontendOwnerGlobal: return kOwner;
    case kOwner + 0x20u: return kState;
    case kState + 0xA8u: return kMap;
    case kState + 0xB0u: return kKey;
    case kMap: return 2u;
    case kMap + 4u: return kBuckets;
    case kEntry: return kKey;
    case kEntry + 4u: return kValue;
    case kEntry + 8u: return 0u;
    case kValue + 0x0Cu: return memory.word;
    default: return std::nullopt;
    }
  };
  auto *out = static_cast<std::uint8_t *>(destination);
  for (std::size_t index = 0; index < byte_count; ++index) {
    const auto current = address + static_cast<std::uint32_t>(index);
    if (current == kMap + 0x15u) {
      out[index] = 0;
      continue;
    }
    const auto aligned = current & ~3u;
    const auto value = word_at(aligned);
    if (!value)
      return false;
    out[index] = static_cast<std::uint8_t>(
        *value >> ((3u - (current & 3u)) * 8u));
  }
  return true;
}

struct Fixture {
  ::PPCFunc *boundary = nullptr;
  ::PPCFunc *predicate = nullptr;
  ::PPCFunc *installed = nullptr;
  bool refuse_set = false;
  bool predicate_value = false;
  bool guest_predicate_available = true;
  bool guest_predicate_value = false;
  std::size_t guest_predicate_calls = 0;
  std::size_t guest_package_calls = 0;
  std::size_t guest_script_calls = 0;
  std::uint32_t last_guest_script = 0;
  std::size_t settings_cancel_calls = 0;
  thps8::thp8_seed_guest::PackageId last_guest_package =
      thps8::thp8_seed_guest::PackageId::RecompUiSeed;
  const PPCContext *last_guest_parent = nullptr;
  std::uintptr_t last_guest_base = 0;
  std::vector<std::string> calls;
  std::vector<std::string> trace_snapshots;
  ::PPCFunc *destructor = nullptr;
  ::PPCFunc *installed_destructor = nullptr;
  bool fail_exchange = false;
  ::PPCFunc *replace_before_exchange = nullptr;
  TitleStateHooks *trace_reentry_owner = nullptr;
  std::size_t trace_reentries = 0;
  std::size_t terminal_sink_returned_observations = 0;
};

void Original(PPCContext &, std::uint8_t *) {}
std::latch *frontend_witness_original_entered = nullptr;
std::latch *frontend_witness_original_release = nullptr;
void BlockingFrontendWitnessOriginal(PPCContext &, std::uint8_t *) {
  if (frontend_witness_original_entered && frontend_witness_original_release) {
    frontend_witness_original_entered->count_down();
    frontend_witness_original_release->wait();
  }
}
void Predicate(PPCContext &, std::uint8_t *) {}
std::atomic<std::uint32_t> retail_boundary_calls{0};
void CountingOriginal(PPCContext &, std::uint8_t *) {
  retail_boundary_calls.fetch_add(1, std::memory_order_relaxed);
}
std::atomic<std::uint32_t> retail_destructor_calls{0};
std::atomic<std::uint32_t> stale_diagnostic_admissions{0};
void CountingDestructor(PPCContext &, std::uint8_t *) {
  retail_destructor_calls.fetch_add(1, std::memory_order_relaxed);
}
void IndirectDestructorWrapper(PPCContext &context, std::uint8_t *base) {
  CountingDestructor(context, base);
}
void StaleDestructorWrapper(PPCContext &context, std::uint8_t *base) {
  CountingDestructor(context, base);
  if (TitleStateHooks::AcquireLinkedCameraCollectorProducer()) {
    stale_diagnostic_admissions.fetch_add(1, std::memory_order_relaxed);
  }
}
void ForeignDestructor(PPCContext &, std::uint8_t *) {}

thps8::frontend_readiness::WitnessEvidence FrontendWitness(bool value) {
  using namespace thps8::frontend_readiness;
  return {value ? WitnessDisposition::CapturedTrue
                : WitnessDisposition::CapturedFalse,
          true, true, true, true, value};
}

struct HookFrontendCaptureFixture {
  std::uint64_t originals = 0;
  std::uint64_t result = 1;
};

bool ReadHookFrontendCapture(void *, std::uint32_t address, void *destination,
                             std::size_t byte_count) {
  if (byte_count != 4)
    return false;
  std::uint32_t value = 0;
  if (address == thps8::frontend_readiness::kFrontendOwnerGlobal)
    value = 0x1000;
  else if (address == 0x1020)
    value = 0x2000;
  else
    return false;
  auto *out = static_cast<std::uint8_t *>(destination);
  out[0] = static_cast<std::uint8_t>(value >> 24);
  out[1] = static_cast<std::uint8_t>(value >> 16);
  out[2] = static_cast<std::uint8_t>(value >> 8);
  out[3] = static_cast<std::uint8_t>(value);
  return true;
}

std::uint64_t CallHookFrontendCaptureOriginal(void *opaque, void *,
                                              std::uint8_t *) {
  auto &fixture = *static_cast<HookFrontendCaptureFixture *>(opaque);
  ++fixture.originals;
  return fixture.result;
}

void ObserveHookFrontendCapture(
    void *opaque, thps8::frontend_readiness::WitnessEvidence evidence,
    thps8::frontend_readiness::ProducerToken producer) {
  auto &lease = *static_cast<TitleStateHooks::FrontendWitnessProducerLease *>(
      opaque);
  TitleStateHooks::ObserveLinkedFrontendWitness(lease, evidence, producer);
}

::PPCFunc *Get(void *opaque, std::uint32_t address) {
  auto &f = *static_cast<Fixture *>(opaque);
  if (address == thps8::hooks::kCollectorDestructorAddress) {
    f.calls.push_back("get-destructor");
    return f.destructor;
  }
  f.calls.push_back(address == thps8::hooks::kFrameBoundaryAddress
                        ? "get-boundary"
                        : "get-predicate");
  return address == thps8::hooks::kFrameBoundaryAddress ? f.boundary
                                                        : f.predicate;
}

bool Set(void *opaque, std::uint32_t address, ::PPCFunc *function) {
  auto &f = *static_cast<Fixture *>(opaque);
  CHECK(function != nullptr);
  CHECK(address == thps8::hooks::kFrameBoundaryAddress);
  f.calls.push_back(function == &TitleStateHooks::Wrapper ? "set-wrapper"
                                                          : "restore-original");
  f.installed = function;
  if (f.refuse_set)
    return false;
  f.boundary = function;
  return true;
}

thps8::hooks::FunctionTableOps::ExchangeResult
CompareExchange(void *opaque, std::uint32_t address, ::PPCFunc *expected,
                ::PPCFunc *desired) {
  auto &f = *static_cast<Fixture *>(opaque);
  CHECK(address == thps8::hooks::kCollectorDestructorAddress);
  CHECK(expected != nullptr);
  CHECK(desired != nullptr);
  f.calls.push_back(desired == &IndirectDestructorWrapper ? "cas-install"
                                                          : "cas-restore");
  if (f.fail_exchange)
    return thps8::hooks::FunctionTableOps::ExchangeResult::Failed;
  if (f.replace_before_exchange)
    f.destructor = std::exchange(f.replace_before_exchange, nullptr);
  if (f.destructor != expected)
    return thps8::hooks::FunctionTableOps::ExchangeResult::Mismatch;
  f.destructor = desired;
  f.installed_destructor = desired;
  return thps8::hooks::FunctionTableOps::ExchangeResult::Exchanged;
}

thps8::hooks::FunctionTableOps Ops(Fixture &f);

void TestLinkedIndirectDispatcherInstallRollbackAndRestore() {
  static_assert(static_cast<std::uint8_t>(InstallStatus::Installed) == 0);
  static_assert(static_cast<std::uint8_t>(InstallStatus::SetRefused) == 6);
  static_assert(static_cast<std::uint8_t>(
                    InstallStatus::LinkedOriginalUnavailable) == 7);
  static_assert(static_cast<std::uint8_t>(
                    InstallStatus::IndirectTargetUnavailable) == 8);
  static_assert(static_cast<std::uint8_t>(
                    InstallStatus::IndirectTargetAlreadyWrapper) == 9);
  static_assert(static_cast<std::uint8_t>(InstallStatus::ExchangeMismatch) ==
                10);
  static_assert(static_cast<std::uint8_t>(InstallStatus::ExchangeFailed) == 11);
  static_assert(static_cast<std::uint8_t>(
                    InstallStatus::DirectRecoveryPending) == 12);
  static_assert(InstallStatusName(InstallStatus::Installed) == "installed");
  static_assert(InstallStatusName(InstallStatus::AlreadyInstalled) ==
                "already_installed");
  static_assert(InstallStatusName(InstallStatus::InvalidFunctionTable) ==
                "invalid_function_table");
  static_assert(InstallStatusName(InstallStatus::BoundaryUnavailable) ==
                "boundary_unavailable");
  static_assert(InstallStatusName(InstallStatus::PredicateUnavailable) ==
                "predicate_unavailable");
  static_assert(InstallStatusName(InstallStatus::WrapperSlotBusy) ==
                "wrapper_slot_busy");
  static_assert(InstallStatusName(InstallStatus::SetRefused) == "set_refused");
  static_assert(InstallStatusName(InstallStatus::LinkedOriginalUnavailable) ==
                "linked_original_unavailable");
  static_assert(InstallStatusName(InstallStatus::IndirectTargetUnavailable) ==
                "indirect_target_unavailable");
  static_assert(InstallStatusName(
                    InstallStatus::IndirectTargetAlreadyWrapper) ==
                "indirect_target_already_wrapper");
  static_assert(InstallStatusName(InstallStatus::ExchangeMismatch) ==
                "exchange_mismatch");
  static_assert(InstallStatusName(InstallStatus::ExchangeFailed) ==
                "exchange_failed");
  static_assert(InstallStatusName(InstallStatus::DirectRecoveryPending) ==
                "direct_recovery_pending");
  static_assert(InstallStatusName(static_cast<InstallStatus>(255)) ==
                "unknown");

  TitleStateHooks no_linked_original({}, nullptr, nullptr);
  CHECK(no_linked_original.InstallLinkedOverride(nullptr) ==
        InstallStatus::LinkedOriginalUnavailable);

  Fixture unavailable{&Original, &Predicate};
  TitleStateHooks no_indirect_target(Ops(unavailable), nullptr, nullptr);
  CHECK(no_indirect_target.InstallLinkedOverride(
            &Original, thps8::hooks::kCollectorDestructorAddress,
            &IndirectDestructorWrapper) ==
        InstallStatus::IndirectTargetUnavailable);
  CHECK(unavailable.calls == std::vector<std::string>{"get-destructor"});

  retail_destructor_calls.store(0, std::memory_order_relaxed);
  Fixture fixture{&Original, &Predicate};
  fixture.destructor = &CountingDestructor;
  {
    TitleStateHooks hooks(Ops(fixture), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &IndirectDestructorWrapper) == InstallStatus::Installed);
    CHECK(fixture.boundary == &Original);
    CHECK(fixture.destructor == &IndirectDestructorWrapper);
    CHECK((fixture.calls == std::vector<std::string>{
                                "get-destructor", "cas-install"}));
    PPCContext context{};
    std::uint8_t base[1]{};
    fixture.destructor(context, base);
    CHECK(retail_destructor_calls.load(std::memory_order_relaxed) == 1);
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    CHECK(fixture.destructor == &CountingDestructor);
  }
  CHECK(fixture.boundary == &Original);
  CHECK(fixture.destructor == &CountingDestructor);
  CHECK(fixture.installed_destructor == &CountingDestructor);
  CHECK(fixture.calls.back() == "cas-restore");

  // Atomic restoration is routing-only: a guest may have acquired the old
  // wrapper immediately before the CAS. Shutdown must reject its late
  // diagnostic admission while its retained retail path remains callable.
  Fixture stale_reader{&Original, &Predicate};
  stale_reader.destructor = &CountingDestructor;
  stale_diagnostic_admissions.store(0, std::memory_order_relaxed);
  {
    TitleStateHooks hooks(Ops(stale_reader), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &StaleDestructorWrapper) == InstallStatus::Installed);
    ::PPCFunc *acquired_before_restore = stale_reader.destructor;
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    PPCContext context{};
    std::uint8_t base[1]{};
    acquired_before_restore(context, base);
    CHECK(stale_diagnostic_admissions.load(std::memory_order_relaxed) == 0);
    CHECK(retail_destructor_calls.load(std::memory_order_relaxed) == 2);
  }

  Fixture restore_refused{&Original, &Predicate};
  restore_refused.destructor = &CountingDestructor;
  {
    TitleStateHooks hooks(Ops(restore_refused), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &IndirectDestructorWrapper) == InstallStatus::Installed);
    restore_refused.fail_exchange = true;
    CHECK(!hooks.RestoreLinkedDispatcherSlots());
    CHECK(restore_refused.destructor == &IndirectDestructorWrapper);
    restore_refused.fail_exchange = false;
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    CHECK(restore_refused.destructor == &CountingDestructor);
  }

  Fixture refused{&Original, &Predicate};
  refused.destructor = &CountingDestructor;
  refused.fail_exchange = true;
  {
    TitleStateHooks hooks(Ops(refused), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &IndirectDestructorWrapper) == InstallStatus::ExchangeFailed);
    CHECK(!hooks.Installed());
    CHECK(refused.boundary == &Original);
    CHECK(refused.destructor == &CountingDestructor);
    CHECK((refused.calls ==
           std::vector<std::string>{"get-destructor", "cas-install"}));
  }

  Fixture raced{&Original, &Predicate};
  raced.destructor = &CountingDestructor;
  raced.replace_before_exchange = &ForeignDestructor;
  {
    TitleStateHooks hooks(Ops(raced), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &IndirectDestructorWrapper) == InstallStatus::ExchangeMismatch);
    CHECK(raced.destructor == &ForeignDestructor);
    CHECK((raced.calls ==
           std::vector<std::string>{"get-destructor", "cas-install"}));
  }
  // A failed exchange must retire global ownership, allowing an unrelated
  // linked owner to install immediately.
  {
    TitleStateHooks after_exchange_failure({}, nullptr, nullptr);
    CHECK(after_exchange_failure.InstallLinkedOverride(&Original) ==
          InstallStatus::Installed);
  }

  Fixture foreign_restore{&Original, &Predicate};
  foreign_restore.destructor = &CountingDestructor;
  {
    TitleStateHooks hooks(Ops(foreign_restore), nullptr, nullptr);
    CHECK(hooks.InstallLinkedOverride(
              &Original, thps8::hooks::kCollectorDestructorAddress,
              &IndirectDestructorWrapper) == InstallStatus::Installed);
    foreign_restore.destructor = &ForeignDestructor;
    CHECK(!hooks.RestoreLinkedDispatcherSlots());
    CHECK(foreign_restore.destructor == &ForeignDestructor);
    CHECK(hooks.RestoreLinkedDispatcherSlots());
    CHECK(foreign_restore.destructor == &ForeignDestructor);
  }
  // Destruction after the refusal retires global routing, so an unrelated
  // direct linked owner can install without observing a stale busy slot.
  {
    TitleStateHooks after_refusal({}, nullptr, nullptr);
    CHECK(after_refusal.InstallLinkedOverride(&Original) ==
          InstallStatus::Installed);
  }

  Fixture recursive{&Original, &Predicate};
  recursive.destructor = &IndirectDestructorWrapper;
  TitleStateHooks no_recursion(Ops(recursive), nullptr, nullptr);
  CHECK(no_recursion.InstallLinkedOverride(
            &Original, thps8::hooks::kCollectorDestructorAddress,
            &IndirectDestructorWrapper) ==
        InstallStatus::IndirectTargetAlreadyWrapper);
  CHECK(recursive.calls == std::vector<std::string>{"get-destructor"});
}

bool CallPredicate(void *opaque, ::PPCFunc *predicate, PPCContext &,
                   std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(opaque);
  CHECK(predicate == f.predicate);
  f.calls.push_back("predicate");
  return f.predicate_value;
}

std::optional<bool> CallGuestPredicate(
    void *opaque, const thps8::guest::QueryPredicate &query,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  CHECK(query.predicate == thps8::guest::Predicate::IsFrontend);
  CHECK(frame.Complete());
  fixture.calls.push_back("guest-predicate");
  ++fixture.guest_predicate_calls;
  fixture.last_guest_parent = static_cast<const PPCContext *>(frame.parent_context);
  fixture.last_guest_base = frame.guest_base;
  if (!fixture.guest_predicate_available)
    return std::nullopt;
  return fixture.guest_predicate_value;
}

std::optional<thps8::thp8_seed_guest::Receipt> CallGuestPackage(
    void *opaque, thps8::thp8_seed_guest::PackageId package,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.guest_package_calls;
  fixture.last_guest_package = package;
  fixture.last_guest_parent =
      static_cast<const PPCContext *>(frame.parent_context);
  fixture.last_guest_base = frame.guest_base;
  if ((package != thps8::thp8_seed_guest::PackageId::RecompUiSeed &&
       package !=
           thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly &&
       package != thps8::thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded &&
       package != thps8::thp8_seed_guest::PackageId::RecompUiSeedActivateRegistered) ||
      !frame.Complete())
    return std::nullopt;
  thps8::thp8_seed_guest::Receipt receipt;
  receipt.package = package;
  const bool registration_only = package ==
      thps8::thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded;
  const bool activation_only = package ==
      thps8::thp8_seed_guest::PackageId::RecompUiSeedActivateRegistered;
  const bool load_only = package ==
      thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly;
  receipt.outcome = activation_only
      ? thps8::thp8_seed_guest::Outcome::ActivatedRegisteredState
      : registration_only
      ? thps8::thp8_seed_guest::Outcome::RegisteredAndVerified
      : load_only
            ? thps8::thp8_seed_guest::Outcome::LoadedWithoutRegistration
            : thps8::thp8_seed_guest::Outcome::LoadedAndVerified;
  if (activation_only) {
    receipt.construct_calls = receipt.add_checksum_calls =
        receipt.transition_script_calls = receipt.finalize_calls =
            receipt.stack_restores = 1;
    return receipt;
  }
  if (registration_only) {
    receipt.registration_script_calls = receipt.stack_restores = 1;
    receipt.settings_state_matches_after = 1;
    receipt.about_state_matches_after = 1;
    receipt.verification_nodes = 2;
    receipt.verification_reads = 30;
    return receipt;
  }
  receipt.construct_calls = receipt.add_string_calls = receipt.finalize_calls =
      3;
  receipt.load_pak_calls = receipt.stack_restores = 1;
  receipt.load_qb_calls = 2;
  receipt.registration_script_calls = load_only ? 0 : 1;
  receipt.add_checksum_calls = 2;
  receipt.verification_nodes = load_only ? 4 : 6;
  receipt.verification_reads = load_only ? 28 : 58;
  receipt.preload_symbols_absent = 4;
  receipt.postload_symbols_verified = 4;
  receipt.verified_panel_count = 2;
  receipt.settings_state_matches_after = load_only ? 0 : 1;
  receipt.about_state_matches_after = load_only ? 0 : 1;
  return receipt;
}

bool CallFixtureGuestScript(
    void *opaque, std::uint32_t script,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  CHECK(frame.Complete());
  ++fixture.guest_script_calls;
  fixture.last_guest_script = script;
  auto &context = *static_cast<PPCContext *>(frame.parent_context);
  context.r3.u64 = 0xDEADBEEFDEADBEEFull;
  context.lr = 0xBAD0BAD0u;
  return true;
}

bool CancelFixtureSettings(void *opaque) {
  ++static_cast<Fixture *>(opaque)->settings_cancel_calls;
  return true;
}

std::optional<thps8::thp8_seed_guest::Receipt> CallFailedGuestPackage(
    void *opaque, thps8::thp8_seed_guest::PackageId,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  ++fixture.guest_package_calls;
  CHECK(frame.Complete());
  thps8::thp8_seed_guest::Receipt receipt;
  receipt.outcome = thps8::thp8_seed_guest::Outcome::GuestCallFailed;
  receipt.construct_calls = receipt.add_string_calls = receipt.load_pak_calls =
      receipt.finalize_calls = receipt.stack_restores = 1;
  receipt.add_checksum_calls = 2;
  return receipt;
}

std::optional<thps8::thp8_seed_guest::Receipt> CallMutatingGuestPackage(
    void *opaque, thps8::thp8_seed_guest::PackageId package,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto receipt = CallGuestPackage(opaque, package, frame);
  auto &context = *static_cast<PPCContext *>(frame.parent_context);
  context.r3.u64 = 0xDEADBEEFDEADBEEFull;
  context.lr = 0xBAD0BAD0u;
  thps::sdk::FpscrEnableFlushMode(context.fpscr);
  return receipt;
}

std::optional<thps8::thp8_seed_guest::Receipt>
CallNonConservingRegistrationPackage(
    void *opaque, thps8::thp8_seed_guest::PackageId package,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto receipt = CallGuestPackage(opaque, package, frame);
  if (receipt && package == thps8::thp8_seed_guest::PackageId::
                                RecompUiSeedRegisterLoaded) {
    receipt->about_state_matches_after = 0;
  }
  return receipt;
}

std::optional<bool> ThrowGuestPredicate(
    void *, const thps8::guest::QueryPredicate &,
    const thps8::guest::GuestExecutionFrame &) {
  throw std::runtime_error("injected guest predicate fault");
}

struct BlockingGuestPredicate {
  std::latch entered{1};
  std::latch release{1};
};

std::optional<bool> CallBlockingGuestPredicate(
    void *opaque, const thps8::guest::QueryPredicate &,
    const thps8::guest::GuestExecutionFrame &) {
  auto &barrier = *static_cast<BlockingGuestPredicate *>(opaque);
  barrier.entered.count_down();
  barrier.release.wait();
  return true;
}

void CaptureTrace(void *opaque, std::string_view jsonl) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  fixture.trace_snapshots.emplace_back(jsonl);
  if (fixture.trace_reentry_owner) {
    (void)fixture.trace_reentry_owner->SerializeTrace();
    ++fixture.trace_reentries;
  }
}

void CaptureOrderedTrace(void *opaque, std::string_view jsonl) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  fixture.calls.push_back("sink-returned");
  fixture.trace_snapshots.emplace_back(jsonl);
}

void ThrowingTrace(void *opaque, std::string_view) {
  auto &fixture = *static_cast<Fixture *>(opaque);
  fixture.calls.push_back("sink-threw");
  throw std::runtime_error("fixture sink failure");
}

void ObserveTerminalSinkReturned(void *opaque) noexcept {
  auto &fixture = *static_cast<Fixture *>(opaque);
  fixture.calls.push_back("terminal-observer");
  ++fixture.terminal_sink_returned_observations;
}

bool ReadPause(void *, std::uint32_t address, void *destination,
               std::size_t byte_count);

void TestTerminalSinkReturnedObserverIsTerminalSuccessfulAndExactlyOnce() {
  Fixture periodic_fixture{&Original, &Predicate};
  {
    TitleStateHooks hooks(
        Ops(periodic_fixture), &CallPredicate, &periodic_fixture,
        thps8::hooks::trace::TraceIdentity{
            "build-terminal-observer-periodic", "media-terminal-observer",
            "terminal-observer-periodic-fixture"},
        &CaptureOrderedTrace, &periodic_fixture, true, &ReadPause, nullptr,
        &ObserveTerminalSinkReturned, &periodic_fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0x8530);
    CHECK(!periodic_fixture.trace_snapshots.empty());
    CHECK(periodic_fixture.terminal_sink_returned_observations == 0);

    hooks.PublishShutdownTerminal();
    CHECK(periodic_fixture.terminal_sink_returned_observations == 1);
    CHECK(periodic_fixture.calls.size() >= 2);
    CHECK(periodic_fixture.calls[periodic_fixture.calls.size() - 2] ==
          "sink-returned");
    CHECK(periodic_fixture.calls.back() == "terminal-observer");

    hooks.PublishShutdownTerminal();
    hooks.PublishShutdownTerminal();
    CHECK(periodic_fixture.terminal_sink_returned_observations == 1);
  }
  CHECK(periodic_fixture.terminal_sink_returned_observations == 1);

  Fixture throwing_fixture{&Original, &Predicate};
  {
    TitleStateHooks hooks(
        Ops(throwing_fixture), &CallPredicate, &throwing_fixture,
        thps8::hooks::trace::TraceIdentity{
            "build-terminal-observer-throw", "media-terminal-observer",
            "terminal-observer-throw-fixture"},
        &ThrowingTrace, &throwing_fixture, true, &ReadPause, nullptr,
        &ObserveTerminalSinkReturned, &throwing_fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0x8531);
    CHECK(throwing_fixture.terminal_sink_returned_observations == 0);
    hooks.PublishShutdownTerminal();
    CHECK(throwing_fixture.terminal_sink_returned_observations == 0);
    CHECK(throwing_fixture.calls.back() == "sink-threw");
  }
  CHECK(throwing_fixture.terminal_sink_returned_observations == 0);
}

std::uint8_t pause_value = 0;
bool pause_read_available = true;

bool ReadPause(void *, std::uint32_t address, void *destination,
               std::size_t byte_count) {
  CHECK(address == thps8::state::kPauseStateByte);
  CHECK(byte_count == 1);
  *static_cast<std::uint8_t *>(destination) = pause_value;
  return pause_read_available;
}

thps8::pause::PauseSetterObservation PauseObservation() {
  return {.caller = thps8::pause::PauseCallerClass::PauseGame,
          .requested_low_byte = 1,
          .global_byte = 1,
          .owner_plus_18_byte = 1,
          .guest_owner_thread = true};
}

thps8::pause::PauseSetterObservation UnPauseObservation() {
  return {.caller = thps8::pause::PauseCallerClass::UnPauseGame,
          .requested_low_byte = 0,
          .global_byte = 0,
          .owner_plus_18_byte = 0,
          .guest_owner_thread = true};
}

thps8::movie::MovieUpdaterObservation MovieObservation() {
  return {.caller = thps8::movie::MovieCallerClass::MediaMovieUpdater,
          .global_gate_byte = 0,
          .global_gate_valid = true,
          .enabled_byte = 1,
          .enabled_valid = true,
          .playing_latch_byte = 1,
          .playing_latch_valid = true,
          .primary_present = true,
          .primary_present_valid = true,
          .primary_plus_64_word = 1,
          .primary_plus_64_word_valid = true,
          .secondary_present = false,
          .secondary_present_valid = true,
          .caller_state_byte = 1};
}

thps8::skater::RegistryObservation SkaterAttachObservation() {
  return {.caller = thps8::skater::RegistryCallerClass::FinalAttach,
          .manager_global_valid = true,
          .manager_matches_global = true,
          .object_present = true,
          .post_key_valid = true,
          .requested_key_matches_post = true,
          .post_links_valid = true,
          .link_shape = thps8::skater::LinkShape::Attached};
}

thps8::loading_screen::Observation LoadingScreenShowObservation() {
  return {.operation = thps8::loading_screen::Operation::Show,
          .caller = thps8::loading_screen::CallerClass::ScriptShow,
          .active_byte = 1,
          .active_valid = true};
}

thps8::loading_screen::Observation LoadingScreenHideObservation() {
  return {.operation = thps8::loading_screen::Operation::Hide,
          .caller = thps8::loading_screen::CallerClass::ScriptHide,
          .active_byte = 0,
          .active_valid = true};
}

thps8::level_launch::Observation LevelLaunchObservation() {
  return {.caller = thps8::level_launch::CallerClass::LaunchLevel,
          .level_id = 0xA1B2C3D4u,
          .manager_class = thps8::level_launch::ManagerClass::Usable,
          .manager_global_state = thps8::level_launch::ReadState::Stable,
          .manager_matches_global = true,
          .pre_level_id_state = thps8::level_launch::ReadState::Stable,
          .pre_level_id_matches = true,
          .post_level_id_state = thps8::level_launch::ReadState::Stable,
          .post_level_id_matches = true,
          .post_launch_flag_state = thps8::level_launch::ReadState::Stable,
          .post_launch_flag_matches = true};
}

struct LevelLaunchTraceFixture {
  std::vector<thps8::level_launch::Evidence> evidence;
  std::vector<thps8::hooks::LevelLaunchDrainProvenance> provenance;
  std::size_t boundary_callbacks = 0;
  std::size_t terminal_callbacks = 0;
  thps8::hooks::LevelLaunchTerminalSnapshot terminal{};
};

void CaptureLevelLaunchBoundary(
    void *opaque, thps8::hooks::LevelLaunchDrainProvenance provenance,
    std::span<const thps8::level_launch::Evidence> evidence,
    const thps8::level_launch::Counters &,
    const thps8::level_launch::PrebindCounters &) noexcept {
  auto &fixture = *static_cast<LevelLaunchTraceFixture *>(opaque);
  ++fixture.boundary_callbacks;
  fixture.provenance.push_back(provenance);
  fixture.evidence.insert(fixture.evidence.end(), evidence.begin(),
                          evidence.end());
}

void CaptureLevelLaunchTerminal(
    void *opaque,
    const thps8::hooks::LevelLaunchTerminalSnapshot &snapshot) noexcept {
  auto &fixture = *static_cast<LevelLaunchTraceFixture *>(opaque);
  ++fixture.terminal_callbacks;
  fixture.terminal = snapshot;
}

thps8::level_launch_followup::Snapshot LevelLaunchFollowupSnapshot(
    std::uint32_t token) {
  using namespace thps8::level_launch_followup;
  return {.coherent_state = ReadState::Stable,
          .manager_global_state = ReadState::Stable,
          .request_token_state = ReadState::Stable,
          .stored_request_state = ReadState::Stable,
          .launch_flag_state = ReadState::Stable,
          .manager_class = ManagerClass::Usable,
          .request_token = token,
          .stored_request = token,
          .launch_flag_byte = 1};
}

thps8::level_launch_followup::Observation LevelLaunchFollowupObservation(
    std::uint32_t token = 0x52525252u) {
  using namespace thps8::level_launch_followup;
  return {.operation = Operation::LaunchGame,
          .pre = LevelLaunchFollowupSnapshot(token),
          .post = LevelLaunchFollowupSnapshot(token),
          .manager_relation = ManagerRelation::Same};
}

struct LevelLaunchFollowupTraceFixture {
  std::vector<thps8::level_launch_followup::Evidence> evidence;
  std::vector<thps8::hooks::LevelLaunchDrainProvenance> provenance;
  std::size_t boundary_callbacks = 0;
  std::size_t terminal_callbacks = 0;
  thps8::hooks::LevelLaunchFollowupTerminalSnapshot terminal{};
};

void CaptureLevelLaunchFollowupBoundary(
    void *opaque, thps8::hooks::LevelLaunchDrainProvenance provenance,
    std::span<const thps8::level_launch_followup::Evidence> evidence,
    const thps8::level_launch_followup::IngressCounters &,
    const thps8::level_launch_followup::PrebindCounters &) noexcept {
  auto &fixture = *static_cast<LevelLaunchFollowupTraceFixture *>(opaque);
  ++fixture.boundary_callbacks;
  fixture.provenance.push_back(provenance);
  fixture.evidence.insert(fixture.evidence.end(), evidence.begin(),
                          evidence.end());
}

void CaptureLevelLaunchFollowupTerminal(
    void *opaque,
    const thps8::hooks::LevelLaunchFollowupTerminalSnapshot &snapshot) noexcept {
  auto &fixture = *static_cast<LevelLaunchFollowupTraceFixture *>(opaque);
  ++fixture.terminal_callbacks;
  fixture.terminal = snapshot;
}

struct LevelLaunchCoreTraceFixture {
  TitleStateHooks *hooks = nullptr;
  std::vector<thps8::level_launch_core::Evidence> evidence;
  std::vector<thps8::hooks::LevelLaunchDrainProvenance> provenance;
  std::size_t boundary_callbacks = 0;
  std::size_t terminal_callbacks = 0;
  bool callback_lock_was_free = false;
  thps8::hooks::LevelLaunchCoreTerminalSnapshot terminal{};
};

void CaptureLevelLaunchCoreBoundary(
    void *opaque, thps8::hooks::LevelLaunchDrainProvenance provenance,
    std::span<const thps8::level_launch_core::Evidence> evidence,
    const thps8::level_launch_core::IngressCounters &,
    const thps8::level_launch_core::PrebindCounters &) noexcept {
  auto &fixture = *static_cast<LevelLaunchCoreTraceFixture *>(opaque);
  ++fixture.boundary_callbacks;
  fixture.provenance.push_back(provenance);
  fixture.evidence.insert(fixture.evidence.end(), evidence.begin(),
                          evidence.end());
  if (fixture.hooks) {
    (void)fixture.hooks->LevelLaunchCoreSnapshotForTesting();
    fixture.callback_lock_was_free = true;
  }
}

void CaptureLevelLaunchCoreTerminal(
    void *opaque,
    const thps8::hooks::LevelLaunchCoreTerminalSnapshot &snapshot) noexcept {
  auto &fixture = *static_cast<LevelLaunchCoreTraceFixture *>(opaque);
  ++fixture.terminal_callbacks;
  fixture.terminal = snapshot;
}

thps8::camera_assignment::Observation
CameraAssignmentObservation(thps8::camera_assignment::CandidateKind kind) {
  const bool available =
      kind != thps8::camera_assignment::CandidateKind::Unavailable;
  return {.caller = thps8::camera_assignment::CallerClass::PathA,
          .kind = kind,
          .owner_present = true,
          .requested_present =
              kind != thps8::camera_assignment::CandidateKind::CandidateDetach,
          .pre_read_valid = available,
          .post_read_valid = available,
          .retail_postcondition_match = available};
}

thps8::camera_lifecycle::Observation CameraCreateObservation() {
  return {.kind = thps8::camera_lifecycle::OuterKind::Create,
          .caller = thps8::camera_lifecycle::CallerRole::RoleA,
          .clear_role = thps8::camera_lifecycle::ClearRole::Unknown,
          .status = thps8::camera_lifecycle::CompositionStatus::Complete,
          .owner_present = true,
          .nested_clear_seen = false,
          .pre_read_valid = false,
          .post_read_valid = true,
          .post_zero = true,
          .postcondition_match = true};
}

thps8::camera_lifecycle::Observation CameraAssignmentComposite() {
  return {.kind = thps8::camera_lifecycle::OuterKind::Assignment,
          .caller = thps8::camera_lifecycle::CallerRole::RoleC,
          .clear_role = thps8::camera_lifecycle::ClearRole::RoleD,
          .status = thps8::camera_lifecycle::CompositionStatus::Complete,
          .owner_present = true,
          .nested_clear_seen = true,
          .pre_read_valid = true,
          .post_read_valid = true,
          .post_zero = false,
          .postcondition_match = true};
}

thps8::camera_registry_producer::Observation CameraRegistryProducerObservation(
    thps8::camera_registry_producer::Caller caller =
        thps8::camera_registry_producer::Caller::CanonicalCreate) {
  return {.caller = caller,
          .descriptor_present = true,
          .post_read_valid = true,
          .owner_present = true};
}

thps8::camera_collector::SweepObservation CompleteCollectorSweep() {
  return {.caller = thps8::camera_collector::CallerRole::Periodic,
          .complete = true,
          .original_returned = true,
          .caller_known = true,
          .pre_scan_valid = true,
          .post_scan_valid = true,
          .pool_read_valid = true,
          .count_delta_matches = true,
          .no_additions = true,
          .no_unexpected_removals = true,
          .no_reuse = true,
          .survivor_order_preserved = true,
          .all_removal_candidates_complete = true,
          .pre_count = 1,
          .post_count = 0,
          .observed_pre_nodes = 1,
          .completed_removals = 1,
          .removal_candidates = 1,
          .envelope_count = 1};
}

thps8::camera_collector::PrivateRemovalEnvelope
CompleteCollectorRemoval(std::uint32_t owner) {
  return {{.status = thps8::camera_collector::RemovalStatus::Complete,
           .clear_returned = true,
           .teardown_clear_returned = true,
           .teardown_returned = true,
           .allocator_returned = true,
           .postcondition_known = true,
           .node_absent_post = true},
          owner};
}

thps8::viewport_registry_membership_v59::Observation
ViewportRegistryV59Observation(bool usable = true) {
  namespace v59 = thps8::viewport_registry_membership_v59;
  return {.caller = v59::CallerClass::Canonical,
          .request = v59::RequestClass::Insert,
          .pre_fault = v59::ScanFault::None,
          .post_fault = v59::ScanFault::None,
          .original_returned = true,
          .pre_valid = true,
          .post_valid = true,
          .descriptor_read_valid = true,
          .descriptor_owner_matches = true,
          .count_plus_one = true,
          .exactly_one_new_pair = true,
          .survivors_unchanged_ordered = true,
          .no_reuse = true,
          .usable = usable,
          .pre_count = 0,
          .post_count = 1};
}

thps8::camera_collector::PrivateRemovalEnvelope
CompleteViewportRegistryV59Removal(std::uint32_t node,
                                   std::uint32_t owner) {
  auto removal = CompleteCollectorRemoval(owner);
  removal.private_node = node;
  return removal;
}

thps8::main_handoff::Evidence MainHandoffEvidence() {
  return {.ack_entries = 1,
          .ack_returns = 1,
          .ack_expected = 1,
          .ack_unknown = 0,
          .df50_entries = 1,
          .df50_returns = 1,
          .producer_publications = 1,
          .producer_path_a = 1,
          .producer_same_thread = 0,
          .producer_other_thread = 1,
          .producer_same_owner = 1,
          .producer_other_owner = 0,
          .coordinator_thread_stable = true,
          .coordinator_exclusive = true,
          .df50_thread_match = true,
          .df50_owner_stable = true,
          .df50_balanced = true,
          .producer_epoch_stable = true,
          .ack_balanced = true,
          .ack_caller_stable = true,
          .ack_thread_match = true,
          .ack_before_coordinator = true,
          .ack_reentered = false,
          .ack_attached = true,
          .usable = true};
}

thps8::main_tail_task_visit::Evidence MainTailTaskVisitEvidence(
    std::uint64_t interval_ordinal = 1) {
  return {.interval_ordinal = interval_ordinal,
          .task_entries = 1,
          .task_returns = 1,
          .expected_caller_entries = 1,
          .unknown_caller_entries = 0,
          .opaque_entries = 1,
          .opaque_returns = 1,
          .expected_opaque_caller_entries = 1,
          .unknown_opaque_caller_entries = 0,
          .interval_thread_stable = true,
          .task_thread_match = true,
          .task_caller_stable = true,
          .task_balanced = true,
          .reentered = false,
          .opaque_thread_match = true,
          .opaque_caller_stable = true,
          .opaque_balanced = true,
          .opaque_reentered = false,
          .task_before_opaque = true,
          .boundary_thread_match = true,
          .usable = true};
}

thps8::hooks::FunctionTableOps Ops(Fixture &f) {
  return {&f, &Get, &Set, &CompareExchange};
}

void TestInstallRefusalsAndOrder() {
  Fixture missing_boundary{nullptr, &Predicate};
  TitleStateHooks a(Ops(missing_boundary), &CallPredicate, &missing_boundary);
  CHECK(a.Install() == InstallStatus::BoundaryUnavailable);
  CHECK((missing_boundary.calls == std::vector<std::string>{"get-boundary"}));

  Fixture missing_predicate{&Original, nullptr};
  TitleStateHooks b(Ops(missing_predicate), &CallPredicate, &missing_predicate);
  CHECK(b.Install() == InstallStatus::PredicateUnavailable);
  CHECK((missing_predicate.calls ==
         std::vector<std::string>{"get-boundary", "get-predicate"}));

  Fixture refused{&Original, &Predicate, nullptr, true};
  TitleStateHooks c(Ops(refused), &CallPredicate, &refused);
  CHECK(c.Install() == InstallStatus::SetRefused);
  CHECK((refused.calls == std::vector<std::string>{
                              "get-boundary", "get-predicate", "set-wrapper"}));

  {
    TitleStateHooks linked_with_direct_reader({}, nullptr, nullptr);
    CHECK(linked_with_direct_reader.InstallLinkedOverride(&Original) ==
          InstallStatus::Installed);
  }
  {
    TitleStateHooks linked_boundary_only({}, nullptr, nullptr, std::nullopt,
                                         nullptr, nullptr, false);
    CHECK(linked_boundary_only.InstallLinkedOverride(&Original) ==
          InstallStatus::Installed);
  }
}

void TestDispatcherDestructionRestoresAndReinstallCapturesRetail() {
  retail_boundary_calls.store(0, std::memory_order_relaxed);
  Fixture fixture{&CountingOriginal, &Predicate};
  {
    TitleStateHooks first(Ops(fixture), &CallPredicate, &fixture);
    CHECK(first.Install() == InstallStatus::Installed);
    CHECK(fixture.boundary == &TitleStateHooks::Wrapper);
  }
  CHECK(fixture.boundary == &CountingOriginal);
  CHECK(fixture.installed == &CountingOriginal);
  CHECK(fixture.calls.back() == "restore-original");
  PPCContext context{};
  std::uint8_t base[1]{};
  fixture.boundary(context, base);
  CHECK(retail_boundary_calls.load(std::memory_order_relaxed) == 1);

  {
    TitleStateHooks second(Ops(fixture), &CallPredicate, &fixture);
    CHECK(second.Install() == InstallStatus::Installed);
    CHECK(fixture.boundary == &TitleStateHooks::Wrapper);
  }
  CHECK(fixture.boundary == &CountingOriginal);
}

void TestLinkedInstallRefusesPendingDirectRecovery() {
  retail_boundary_calls.store(0, std::memory_order_relaxed);
  Fixture fixture{&CountingOriginal, &Predicate};
  {
    TitleStateHooks direct(Ops(fixture), &CallPredicate, &fixture);
    CHECK(direct.Install() == InstallStatus::Installed);
    fixture.refuse_set = true;
  }
  CHECK(fixture.boundary == &TitleStateHooks::Wrapper);

  TitleStateHooks linked({}, nullptr, nullptr);
  CHECK(linked.InstallLinkedOverride(&Original) ==
        InstallStatus::DirectRecoveryPending);
  PPCContext context{};
  std::uint8_t base[1]{};
  fixture.boundary(context, base);
  CHECK(retail_boundary_calls.load(std::memory_order_relaxed) == 1);

  // A direct retry recognizes Wrapper, recovers the retained retail fallback,
  // and restores the legacy slot on destruction, clearing global recovery.
  fixture.refuse_set = false;
  {
    TitleStateHooks recovery(Ops(fixture), &CallPredicate, &fixture);
    CHECK(recovery.Install() == InstallStatus::Installed);
  }
  CHECK(fixture.boundary == &CountingOriginal);
  TitleStateHooks linked_after_recovery({}, nullptr, nullptr);
  CHECK(linked_after_recovery.InstallLinkedOverride(&Original) ==
        InstallStatus::Installed);
}

void TestBoundaryMappingQueueAndShutdown() {
  Fixture fixture{&Original, &Predicate};
  // Record original execution through a fixture-specific trampoline is not
  // possible for a plain PPCFunc, so the wrapper ordering assertion uses the
  // predicate callback and an original which appends via the context below.
  static Fixture *active = nullptr;
  active = &fixture;
  auto original = +[](PPCContext &, std::uint8_t *) {
    active->calls.push_back("original");
  };
  fixture.boundary = original;

  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-test", "media-test", "hook-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause, nullptr,
                        nullptr, nullptr, nullptr, nullptr,
                        &CallGuestPredicate, &fixture);
  CHECK(hooks.Install() == InstallStatus::Installed);
  CHECK(hooks.Install() == InstallStatus::AlreadyInstalled);
  CHECK(!hooks.CoreCreated());

  thps8::guest::CommandSubmission not_ready;
  not_ready.command = thps8::guest::QueryPredicate{};
  not_ready.revision = 1;
  not_ready.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                      thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(not_ready)).status ==
        thps8::guest::AdmissionStatus::GuestUnavailable);

  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kBoundaryOwner = 0x3000;
  fixture.predicate_value = false;
  fixture.guest_predicate_value = false;
  hooks.OnFrameBoundaryForTesting(context, base, kBoundaryOwner);
  CHECK(hooks.CoreCreated());
  CHECK(!fixture.trace_snapshots.empty());
  CHECK(fixture.trace_snapshots.back().find(
            "\"record\":\"command_completed\"") != std::string::npos);
  CHECK(fixture.calls.end()[-2] == "original");
  CHECK(fixture.calls.back() == "predicate");
  CHECK(fixture.guest_predicate_calls == 0);
  CHECK(hooks.CachedInFrontend() == false);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  thps8::guest::CommandSubmission query;
  query.command = thps8::guest::QueryPredicate{};
  query.revision = 1;
  query.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                  thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(query)).status ==
        thps8::guest::AdmissionStatus::Accepted);

  fixture.predicate_value = true;
  fixture.guest_predicate_value = true;
  hooks.OnFrameBoundaryForTesting(context, base, kBoundaryOwner);
  CHECK(fixture.guest_predicate_calls == 1);
  CHECK(fixture.last_guest_parent == &context);
  CHECK(fixture.last_guest_base == reinterpret_cast<std::uintptr_t>(base));
  CHECK(hooks.CachedInFrontend() == true);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  auto completions = hooks.TakeCompletions();
  Check(completions.size() == 1, "query completion count");
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Success);
  CHECK(completions[0].execution_mode ==
        thps8::guest::ExecutionMode::GuestCallFrame);
  CHECK(std::get<thps8::guest::PredicateResult>(completions[0].result).value);

  thps8::guest::CommandSubmission pending_at_shutdown;
  pending_at_shutdown.command = thps8::guest::QueryPredicate{};
  pending_at_shutdown.revision = 1;
  pending_at_shutdown.target = {
      thps8::guest::GuestPhase::MainPostRetailBoundary,
                                thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(pending_at_shutdown)).status ==
        thps8::guest::AdmissionStatus::Accepted);

  constexpr std::string_view kTerminalRecord =
      "\"record\":\"camera_continuity_ingress_terminal_summary\"";
  CHECK(hooks.SerializeTrace().find(kTerminalRecord) == std::string::npos);
  hooks.BeginShutdown();
  CHECK(hooks.SerializeTrace().find(kTerminalRecord) == std::string::npos);
  const auto sink_count_before_exit = fixture.trace_snapshots.size();
  const auto call_count = fixture.calls.size();
  CHECK(fixture.installed != nullptr);
  hooks.OnFrameBoundaryForTesting(context, base, kBoundaryOwner);
  CHECK(fixture.calls.size() == call_count + 1);
  CHECK(fixture.calls.back() == "original");
  completions = hooks.TakeCompletions();
  Check(completions.size() == 1, "shutdown cancellation completion count");
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Cancelled);
  thps8::guest::CommandSubmission rejected;
  rejected.command = thps8::guest::QueryPredicate{};
  rejected.revision = 1;
  rejected.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                     thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(rejected)).status ==
        thps8::guest::AdmissionStatus::ShuttingDown);
  // The forced terminal sink must run outside core_mutex_: its callback is
  // allowed to reenter read-only serialization without deadlocking.
  fixture.trace_reentry_owner = &hooks;
  hooks.GuestThreadExitedForTesting(kBoundaryOwner);
  fixture.trace_reentry_owner = nullptr;
  CHECK(fixture.trace_reentries == 1);
  CHECK(fixture.trace_snapshots.size() == sink_count_before_exit + 1);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"original_first\":true") != std::string::npos);
  CHECK(trace.find("\"record\":\"command_admitted\"") != std::string::npos);
  CHECK(trace.find("\"record\":\"command_completed\"") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":true") != std::string::npos);
  CHECK(trace.find(kTerminalRecord) != std::string::npos);
  CHECK(trace.find(kTerminalRecord) == trace.rfind(kTerminalRecord));
  CHECK(trace.find("\"private_owner\":") == std::string::npos);
  CHECK(trace.find("\"owner_token\":") == std::string::npos);
  const auto sink_count_after_exit = fixture.trace_snapshots.size();
  hooks.BeginShutdown();
  hooks.GuestThreadExitedForTesting(kBoundaryOwner);
  CHECK(fixture.trace_snapshots.size() == sink_count_after_exit);
  CHECK(hooks.SerializeTrace() == trace);
}

void TestFixedSeedCommandUsesOnlyPostRetailOwnerBoundary() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                        nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                        &CallMutatingGuestPackage, &fixture,
                        {&fixture, nullptr, nullptr, nullptr, nullptr,
                         &CancelFixtureSettings},
                        &CallFixtureGuestScript, &fixture);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5150;
  // Establishing the core does not relax package admission: without a pending
  // product request even the exact retail return is inert.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 0);
  ManagedSeedRoot managed;
  const auto admission = hooks.EnqueueRecompUiSeed(managed.root);
  CHECK(admission.preflight.accepted);
  CHECK(admission.admission.status ==
        thps8::guest::AdmissionStatus::Accepted);
  CHECK(admission.deferred_until_boundary);
  CHECK(fixture.guest_package_calls == 0);
  // Wrong retail caller, changed owner, and no-pending observations are inert.
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091734u, kOwner, kOwner,
                                                 context, base);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner,
                                                 kOwner + 1, context, base);
  CHECK(fixture.guest_package_calls == 0);
  // The strong wrapper invokes this seam only after normal retail return.
  context.r3.u64 = 0x123456789ABCDEF0ull;
  context.lr = 0x82091804u;
  const auto retail_result = context;
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 1);
  CHECK(fixture.last_guest_package ==
        thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly);
  CHECK(std::memcmp(&context, &retail_result, sizeof(context)) == 0);
  CHECK(fixture.last_guest_parent == &context);
  CHECK(fixture.last_guest_base == reinterpret_cast<std::uintptr_t>(base));
  auto completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Success);
  CHECK(completions[0].execution_mode ==
        thps8::guest::ExecutionMode::GuestCallFrame);
  const auto &receipt = std::get<thps8::thp8_seed_guest::Receipt>(
      completions[0].result);
  CHECK(receipt.Success() && receipt.ConservationValid());
  // A false witness and the right witness from another owner cannot consume
  // the deferred registration.
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(false), kOwner, context, base);
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner + 1, context, base);
  CHECK(fixture.guest_package_calls == 1);
  // The first exact natural frontend witness executes registration on its
  // live frame and restores every retail register afterward.
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner, context, base);
  CHECK(fixture.guest_package_calls == 2);
  CHECK(fixture.last_guest_package ==
        thps8::thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded);
  CHECK(std::memcmp(&context, &retail_result, sizeof(context)) == 0);
  completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  const auto &registration = std::get<thps8::thp8_seed_guest::Receipt>(
      completions[0].result);
  CHECK(registration.outcome ==
        thps8::thp8_seed_guest::Outcome::RegisteredAndVerified);
  CHECK(registration.ConservationValid());
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner, context, base);
  CHECK(fixture.guest_package_calls == 2);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 2);

  // Only one owner-correlated post-retail create extends each stock
  // PauseOptions state instance. Foreign owners, drift and incomplete frames
  // are inert.
  hooks.ObservePauseOptionsCreateForTesting(kOwner + 1, kOwner + 1, context,
                                             base);
  hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner + 1, context, base);
  hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context, nullptr);
  CHECK(fixture.guest_package_calls == 2);

  context.r3.u64 = 0xFEEDFACECAFEBEEFull;
  context.lr = 0xAABBCCDDu;
  const auto pause_options_retail_result = context;
  hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context, base);
  CHECK(fixture.guest_package_calls == 2);
  CHECK(fixture.guest_script_calls == 1 && fixture.last_guest_script ==
        thps8::hooks::kAppendPauseOptionsEntryScript);
  CHECK(std::memcmp(&context, &pause_options_retail_result, sizeof(context)) ==
        0);
  auto menu = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.pause_options_create_calls == 1 && menu.row_install_calls == 1 &&
        menu.row_install_successes == 1 && menu.row_install_failures == 0);
  hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context, base);
  menu = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.pause_options_duplicate_creates == 1 && menu.row_install_calls == 1);
  hooks.ObservePauseOptionsDestroyForTesting(kOwner, kOwner, context, base);
  hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context, base);
  menu = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.pause_options_destroy_calls == 1 && menu.row_install_calls == 2 &&
        menu.row_install_successes == 2);
  CHECK(fixture.settings_cancel_calls == 1);
}

void TestSeedActivationRequiresExactRegistrationReceiptAndRunningOwner() {
  constexpr std::uintptr_t kOwner = 0x5154;
  PPCContext context{};
  std::uint8_t base[1]{};
  {
    Fixture fixture{&Original, &Predicate};
    TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                          nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                          &CallNonConservingRegistrationPackage, &fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    ManagedSeedRoot managed;
    CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
    hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                   context, base);
    hooks.ExecutePendingSeedRegistrationForTesting(
        FrontendWitness(true), kOwner, context, base);
    CHECK(fixture.guest_package_calls == 2);
    const auto completions = hooks.TakeCompletions();
    CHECK(completions.size() == 2);
    CHECK(completions[1].status ==
          thps8::guest::CompletionStatus::Rejected);
    const auto &receipt = std::get<thps8::thp8_seed_guest::Receipt>(
        completions[1].result);
    CHECK(receipt.outcome ==
          thps8::thp8_seed_guest::Outcome::RegisteredAndVerified);
    CHECK(receipt.Success());
    CHECK(!receipt.ConservationValid());
    hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context, base);
    CHECK(fixture.guest_package_calls == 2 && fixture.guest_script_calls == 0);
  }

  // Shutdown also censors a genuinely armed activation before guest entry.
  Fixture shutdown_fixture{&Original, &Predicate};
  TitleStateHooks shutdown_hooks(
      Ops(shutdown_fixture), nullptr, nullptr, std::nullopt, nullptr, nullptr,
      false, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, {}, {}, {}, &CallGuestPackage, &shutdown_fixture, {},
      &CallFixtureGuestScript, &shutdown_fixture);
  CHECK(shutdown_hooks.Install() == InstallStatus::Installed);
  shutdown_hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  ManagedSeedRoot shutdown_managed;
  CHECK(shutdown_hooks.EnqueueRecompUiSeed(shutdown_managed.root)
            .deferred_until_boundary);
  shutdown_hooks.ExecutePendingSeedAfterRetailForTesting(
      0x82091804u, kOwner, kOwner, context, base);
  shutdown_hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner, context, base);
  CHECK(shutdown_fixture.guest_package_calls == 2);
  shutdown_hooks.BeginShutdown();
  shutdown_hooks.ObservePauseOptionsCreateForTesting(kOwner, kOwner, context,
                                                      base);
  CHECK(shutdown_fixture.guest_package_calls == 2 &&
        shutdown_fixture.guest_script_calls == 0);
}

void TestExplicitSeedLoadOnlyNeverArmsRegistration() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                        nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                        &CallGuestPackage, &fixture);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5151;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  ManagedSeedRoot managed;
  CHECK(hooks.EnqueueRecompUiSeed(
                  managed.root,
                  thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly)
            .deferred_until_boundary);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 1);
  CHECK(fixture.last_guest_package ==
        thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly);
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner, context, base);
  CHECK(fixture.guest_package_calls == 1);
}

void TestShutdownCensorsArmedSeedRegistration() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                        nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                        &CallGuestPackage, &fixture);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5152;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  ManagedSeedRoot managed;
  CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 1);
  hooks.BeginShutdown();
  hooks.ExecutePendingSeedRegistrationForTesting(
      FrontendWitness(true), kOwner, context, base);
  CHECK(fixture.guest_package_calls == 1);
}

void TestPrebindFrontendWitnessRegistersAtFirstOwnerDrain() {
  Fixture fixture{};
  TitleStateHooks hooks({}, nullptr, nullptr, std::nullopt, nullptr, nullptr,
                        false, &ReadPause, nullptr, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, {}, {}, {},
                        &CallMutatingGuestPackage, &fixture);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  PPCContext context{};
  context.r3.u64 = 0x123456789ABCDEF0ull;
  context.lr = 0x8214B330u;
  const auto retail_result = context;
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5153;
  ManagedSeedRoot managed;
  CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
  hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                 context, base);
  CHECK(fixture.guest_package_calls == 1);
  CHECK(std::memcmp(&context, &retail_result, sizeof(context)) == 0);

  // The natural-call witness precedes the first frame-boundary owner bind and
  // is retained without trying to register from the wrapper callback.
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(
        lease, FrontendWitness(true), kOwner);
  }
  CHECK(fixture.guest_package_calls == 1);
  CHECK(!hooks.FrontendWitnessSnapshotForTesting().ingress_bound);

  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(fixture.guest_package_calls == 2);
  CHECK(fixture.last_guest_package ==
        thps8::thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded);
  CHECK(std::memcmp(&context, &retail_result, sizeof(context)) == 0);
  const auto snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.prebind.replayed == 1);
  CHECK(snapshot.counters.drained == 1);
  CHECK(snapshot.winner.has_value());
  CHECK(snapshot.winner->producer_class ==
        thps8::frontend_readiness::ProducerClass::SameOwner);
  auto completions = hooks.TakeCompletions();
  CHECK(completions.size() == 2);
  CHECK(std::get<thps8::thp8_seed_guest::Receipt>(completions[1].result)
            .outcome ==
        thps8::thp8_seed_guest::Outcome::RegisteredAndVerified);
}

void TestGenericPackageAdmissionCannotBypassPreflight() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                        nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                        &CallGuestPackage, &fixture);
  thps8::guest::CommandSubmission bypass;
  bypass.command = thps8::guest::LoadPackageCommand{};
  bypass.revision = 1;
  bypass.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                   thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(bypass)).status ==
        thps8::guest::AdmissionStatus::UnsupportedTarget);
  CHECK(fixture.guest_package_calls == 0);
}

void TestDeferredSeedMutationDuplicateAndShutdownFailClosed() {
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5250;

  {
    Fixture fixture{&Original, &Predicate};
    TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                          nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                          &CallGuestPackage, &fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    ManagedSeedRoot managed;
    CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
    const auto duplicate = hooks.EnqueueRecompUiSeed(managed.root);
    CHECK(duplicate.preflight.accepted);
    CHECK(duplicate.admission.status ==
          thps8::guest::AdmissionStatus::StaleRevision);
    // The setup-time success is not a durable token.
    fs::remove(managed.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
    hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                   context, base);
    CHECK(fixture.guest_package_calls == 0);
    CHECK(hooks.TakeCompletions().size() == 1);
  }

  {
    Fixture fixture{&Original, &Predicate};
    TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                          nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                          &CallGuestPackage, &fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    ManagedSeedRoot managed;
    CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
    hooks.BeginShutdown();
    hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                   context, base);
    CHECK(fixture.guest_package_calls == 0);
    CHECK(hooks.EnqueueRecompUiSeed(managed.root).admission.status ==
          thps8::guest::AdmissionStatus::ShuttingDown);
  }

  {
    Fixture fixture{&Original, &Predicate};
    TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                          nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                          &CallFailedGuestPackage, &fixture);
    CHECK(hooks.Install() == InstallStatus::Installed);
    ManagedSeedRoot managed;
    CHECK(hooks.EnqueueRecompUiSeed(managed.root).deferred_until_boundary);
    hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                   context, base);
    hooks.ExecutePendingSeedAfterRetailForTesting(0x82091804u, kOwner, kOwner,
                                                   context, base);
    CHECK(fixture.guest_package_calls == 1);
    const auto completions = hooks.TakeCompletions();
    CHECK(completions.size() == 1);
    CHECK(completions[0].status ==
          thps8::guest::CompletionStatus::Rejected);
  }
}

void TestSeedPreflightRejectionNeverAttemptsGuest() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), nullptr, nullptr, std::nullopt, nullptr,
                        nullptr, false, &ReadPause, nullptr, nullptr, nullptr,
                        nullptr, nullptr, nullptr, nullptr, {}, {}, {},
                        &CallGuestPackage, &fixture);
  const auto rejected = hooks.EnqueueRecompUiSeed(
      std::filesystem::temp_directory_path() /
      "thp8-v167-intentionally-missing-game-root");
  CHECK(!rejected.preflight.accepted);
  CHECK(rejected.admission.status ==
        thps8::guest::AdmissionStatus::GuestUnavailable);
  CHECK(!rejected.deferred_until_boundary);
  CHECK(fixture.guest_package_calls == 0);
}

void TestConsumerReadFacadeIsAbsentBeforeCoreAndReadableThroughShutdown() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        std::nullopt, nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  CHECK(!hooks.ReadState({}));
  CHECK(!hooks.StateTailCursor());

  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kBoundaryOwner = 0x47C0;
  hooks.OnFrameBoundaryForTesting(context, base, kBoundaryOwner);

  const auto tail = hooks.StateTailCursor();
  CHECK(tail.has_value());
  const auto first = hooks.ReadState({}, 1);
  CHECK(first.has_value());
  CHECK(first->snapshot != nullptr);
  CHECK(!first->trace.gap);
  CHECK(first->trace.events.size() <= 1);
  CHECK(first->trace.cursor.next <= tail->next);
  for (const auto &event : first->trace.events) {
    CHECK(event.snapshot_generation_after <=
          first->snapshot->snapshot_generation);
  }

  const auto second = hooks.ReadState(first->trace.cursor, 1);
  CHECK(second.has_value());
  CHECK(second->snapshot != nullptr);
  CHECK(!second->trace.gap);
  CHECK(second->trace.events.size() <= 1);
  CHECK(second->trace.cursor.next >= first->trace.cursor.next);
  for (const auto &event : second->trace.events) {
    CHECK(event.snapshot_generation_after <=
          second->snapshot->snapshot_generation);
  }

  const auto at_tail = hooks.ReadState(*tail, 1);
  CHECK(at_tail.has_value());
  CHECK(at_tail->trace.events.empty());
  CHECK(at_tail->trace.cursor.next == tail->next);

  hooks.BeginShutdown();
  const auto after_shutdown = hooks.ReadState({}, 2);
  CHECK(after_shutdown.has_value());
  CHECK(after_shutdown->snapshot != nullptr);
  CHECK(hooks.StateTailCursor().has_value());
}

void TestGuestQueueBindsLogicalOwnerAndExecutesTypedCallFrame() {
  Fixture fixture{&Original, &Predicate};
  fixture.predicate_value = true;
  fixture.guest_predicate_value = false;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr,
      &CallGuestPredicate, &fixture);
  CHECK(hooks.Install() == InstallStatus::Installed);

  PPCContext initial_context{};
  std::uint8_t initial_base[1]{};
  constexpr std::uintptr_t kUnproven = 0x3F00;
  constexpr std::uintptr_t kOwner = 0x4000;
  constexpr std::uintptr_t kForeign = 0x4100;

  // Neither a zero nor an explicitly unproven visit may establish queue
  // authority. The first proven nonzero boundary binds the logical guest
  // token, independently of the host worker which happens to run it.
  hooks.OnFrameBoundaryForTesting(initial_context, initial_base, 0, false);
  hooks.OnFrameBoundaryForTesting(initial_context, initial_base, kUnproven,
                                  false);
  CHECK(!hooks.CoreCreated());
  hooks.OnFrameBoundaryForTesting(initial_context, initial_base, kOwner);
  CHECK(hooks.CoreCreated());
  CHECK(hooks.CachedInFrontend() == true);

  thps8::guest::CommandSubmission query;
  query.command = thps8::guest::QueryPredicate{};
  query.revision = 1;
  query.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                  thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(query)).status ==
        thps8::guest::AdmissionStatus::Accepted);

  hooks.OnFrameBoundaryForTesting(initial_context, initial_base, kForeign);
  CHECK(fixture.guest_predicate_calls == 0);
  CHECK(hooks.TakeCompletions().empty());

  PPCContext migrated_context{};
  std::uint8_t migrated_base[1]{};
  std::thread migrated_worker([&] {
    hooks.OnFrameBoundaryForTesting(migrated_context, migrated_base, kOwner);
  });
  migrated_worker.join();
  CHECK(fixture.guest_predicate_calls == 1);
  CHECK(fixture.last_guest_parent == &migrated_context);
  CHECK(fixture.last_guest_base ==
        reinterpret_cast<std::uintptr_t>(migrated_base));
  auto completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Success);
  CHECK(completions[0].execution_mode ==
        thps8::guest::ExecutionMode::GuestCallFrame);
  // The direct FrontendMap/legacy sample remains true, but the deferred guest
  // result is false: queue execution cannot be a read of cached_frontend_.
  CHECK(!std::get<thps8::guest::PredicateResult>(completions[0].result).value);
  CHECK(hooks.CachedInFrontend() == true);

  thps8::guest::CommandSubmission pending;
  pending.command = thps8::guest::QueryPredicate{};
  pending.revision = 1;
  pending.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                    thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(pending)).status ==
        thps8::guest::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(fixture.guest_predicate_calls == 1);
  completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Cancelled);
  CHECK(completions[0].execution_mode == thps8::guest::ExecutionMode::None);
}

void TestGuestQueueMissingAdapterCompletesUnavailable() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x4200;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  thps8::guest::CommandSubmission query;
  query.command = thps8::guest::QueryPredicate{};
  query.revision = 1;
  query.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                  thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(query)).status ==
        thps8::guest::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  CHECK(completions[0].status ==
        thps8::guest::CompletionStatus::GuestUnavailable);
  CHECK(completions[0].execution_mode == thps8::guest::ExecutionMode::None);
  CHECK(std::holds_alternative<std::monostate>(completions[0].result));
}

void TestGuestQueueContainsPredicateAdapterFault() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr,
      &ThrowGuestPredicate, nullptr);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x4300;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  thps8::guest::CommandSubmission query;
  query.command = thps8::guest::QueryPredicate{};
  query.revision = 1;
  query.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                  thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(query)).status ==
        thps8::guest::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto completions = hooks.TakeCompletions();
  CHECK(completions.size() == 1);
  CHECK(completions[0].status == thps8::guest::CompletionStatus::GuestFault);
  CHECK(completions[0].execution_mode == thps8::guest::ExecutionMode::None);
  CHECK(completions[0].detail == "injected guest predicate fault");
}

void TestGuestQueueBoundaryHarvestCannotBeStolenConcurrently() {
  Fixture fixture{&Original, &Predicate};
  BlockingGuestPredicate barrier;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr,
      &CallBlockingGuestPredicate, &barrier);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x4400;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  thps8::guest::CommandSubmission query;
  query.command = thps8::guest::QueryPredicate{};
  query.revision = 1;
  query.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                  thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(query)).status ==
        thps8::guest::AdmissionStatus::Accepted);

  std::thread boundary([&] {
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  });
  barrier.entered.wait();
  std::latch taker_started{1};
  std::atomic<bool> taker_returned = false;
  std::vector<thps8::guest::CommandCompletion> delivered;
  std::thread taker([&] {
    taker_started.count_down();
    delivered = hooks.TakeCompletions();
    taker_returned.store(true, std::memory_order_release);
  });
  taker_started.wait();
  for (int attempt = 0; attempt < 1000; ++attempt)
    std::this_thread::yield();
  CHECK(!taker_returned.load(std::memory_order_acquire));

  barrier.release.count_down();
  boundary.join();
  taker.join();
  CHECK(taker_returned.load(std::memory_order_acquire));
  CHECK(delivered.size() == 1);
  CHECK(delivered[0].status == thps8::guest::CompletionStatus::Success);
  CHECK(delivered[0].execution_mode ==
        thps8::guest::ExecutionMode::GuestCallFrame);
  CHECK(hooks.TakeCompletions().empty());
}

void TestOnlyBoundaryOwnerExitBeginsShutdown() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-owner", "media-owner", "owner-exit-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  constexpr std::uintptr_t kOwner = 0x1000;
  constexpr std::uintptr_t kAuxiliary = 0x2000;

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto sink_count_before_unrelated_exit = fixture.trace_snapshots.size();
  hooks.GuestThreadExitedForTesting(0);
  const auto after_zero_exit = hooks.SerializeTrace();
  CHECK(after_zero_exit.find(
            "\"guest_exit_observations_by_owner_relation\":{"
            "\"not_applicable\":0,\"boundary_owner\":0,"
            "\"auxiliary_guest\":0,\"zero_identity\":1}") !=
        std::string::npos);
  CHECK(after_zero_exit.find("\"record\":\"guest_thread_exit\"") ==
        std::string::npos);
  CHECK(after_zero_exit.find(
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
        std::string::npos);
  CHECK(fixture.trace_snapshots.size() == sink_count_before_unrelated_exit);
  hooks.GuestThreadExitedForTesting(kAuxiliary);
  const auto after_auxiliary_exit_trace = hooks.SerializeTrace();
  CHECK(after_auxiliary_exit_trace.find(
            "\"guest_exit_observations_by_owner_relation\":{"
            "\"not_applicable\":0,\"boundary_owner\":0,"
            "\"auxiliary_guest\":1,\"zero_identity\":1}") !=
        std::string::npos);
  CHECK(after_auxiliary_exit_trace.find("\"record\":\"guest_thread_exit\"") ==
        std::string::npos);
  CHECK(after_auxiliary_exit_trace.find(
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
        std::string::npos);
  CHECK(fixture.trace_snapshots.size() == sink_count_before_unrelated_exit);
  thps8::guest::CommandSubmission after_auxiliary_exit;
  after_auxiliary_exit.command = thps8::guest::QueryPredicate{};
  after_auxiliary_exit.revision = 1;
  after_auxiliary_exit.target = {
      thps8::guest::GuestPhase::MainPostRetailBoundary,
                                 thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(after_auxiliary_exit)).status ==
        thps8::guest::AdmissionStatus::Accepted);
  CHECK(hooks.SerializeTrace().find("\"record\":\"guest_thread_exit\"") ==
        std::string::npos);

  // Retire the accepted command before the owner exits so the terminal trace
  // can independently prove a clean shutdown.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  (void)hooks.TakeCompletions();
  hooks.GuestThreadExitedForTesting(kOwner);

  thps8::guest::CommandSubmission after_owner_exit;
  after_owner_exit.command = thps8::guest::QueryPredicate{};
  after_owner_exit.revision = 1;
  after_owner_exit.target = {
      thps8::guest::GuestPhase::MainPostRetailBoundary,
                             thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(after_owner_exit)).status ==
        thps8::guest::AdmissionStatus::ShuttingDown);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"record\":\"guest_thread_exit\"") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":true") != std::string::npos);
  CHECK(trace.find(
            "\"guest_exit_observations_by_owner_relation\":{"
            "\"not_applicable\":0,\"boundary_owner\":1,"
            "\"auxiliary_guest\":1,\"zero_identity\":1}") !=
        std::string::npos);
  CHECK(fixture.trace_snapshots.size() ==
        sink_count_before_unrelated_exit + 1);
}

void TestDirectShutdownTerminalPublicationIsIdempotentPrivateAndReentrant() {
  Fixture fixture{&Original, &Predicate};
  std::size_t sink_count_after_publication = 0;
  {
    TitleStateHooks hooks(
        Ops(fixture), &CallPredicate, &fixture,
        thps8::hooks::trace::TraceIdentity{"build-direct-terminal",
                                           "media-direct-terminal",
                                           "direct-terminal-fixture"},
        &CaptureTrace, &fixture, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);

    constexpr std::uintptr_t kOwner = 0x3A00;
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);

    fixture.trace_reentry_owner = &hooks;
    const auto sink_count_before = fixture.trace_snapshots.size();
    hooks.PublishShutdownTerminal();
    fixture.trace_reentry_owner = nullptr;

    CHECK(fixture.trace_reentries == 1);
    CHECK(fixture.trace_snapshots.size() == sink_count_before + 1);
    const auto terminal = hooks.SerializeTrace();
    constexpr std::string_view kTerminalRecord =
        "\"record\":\"camera_continuity_ingress_terminal_summary\"";
    CHECK(CountOccurrences(terminal, kTerminalRecord) == 1);
    CHECK(terminal.find("\"record\":\"guest_thread_exit\"") ==
          std::string::npos);
    CHECK(terminal.find("\"private_owner\":") == std::string::npos);
    CHECK(terminal.find("\"owner_token\":") == std::string::npos);

    hooks.PublishShutdownTerminal();
    hooks.GuestThreadExitedForTesting(kOwner);
    CHECK(fixture.trace_snapshots.size() == sink_count_before + 1);
    CHECK(hooks.SerializeTrace() == terminal);
    sink_count_after_publication = fixture.trace_snapshots.size();
  }
  CHECK(fixture.trace_snapshots.size() == sink_count_after_publication);
}

void TestGuestWriterSurvivesHostThreadMigration() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  constexpr std::uintptr_t kGuestOwner = 0x3800;
  PPCContext first_context{};
  std::uint8_t first_base[1]{};
  fixture.predicate_value = false;
  hooks.OnFrameBoundaryForTesting(first_context, first_base, kGuestOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  fixture.predicate_value = true;
  std::thread migrated_host([&] {
    PPCContext migrated_context{};
    std::uint8_t migrated_base[1]{};
    hooks.OnFrameBoundaryForTesting(migrated_context, migrated_base,
                                    kGuestOwner);
  });
  migrated_host.join();
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
}

void TestUnprovenFirstBoundariesCannotPoisonOwner() {
  for (const auto first_identity :
       {std::uintptr_t{0}, std::uintptr_t{0x3900}}) {
    Fixture fixture{&Original, &Predicate};
    static Fixture *active = nullptr;
    active = &fixture;
    fixture.boundary = +[](PPCContext &, std::uint8_t *) {
      active->calls.push_back("original");
    };
    TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                          nullptr, nullptr, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, first_identity, false);
    CHECK(!hooks.CoreCreated());
    CHECK(fixture.calls.back() == "original");

    constexpr std::uintptr_t kMainOwner = 0x3A00;
    hooks.OnFrameBoundaryForTesting(context, base, kMainOwner, true);
    CHECK(hooks.CoreCreated());
    CHECK(hooks.CurrentSnapshot() != nullptr);
  }
}

void TestPauseProjectionIsPairedResetFirstAndFailClosed() {
  pause_value = 0;
  pause_read_available = true;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-project", "media-project",
                                         "pause-project-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x6100;

  // A stable raw true byte alone cannot establish semantic pause.
  pause_value = 1;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  const auto before_enter = hooks.CurrentSnapshot();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto entered = hooks.CurrentSnapshot();
  CHECK(entered->phase == thps8::state::TitlePhase::PauseOrModal);
  CHECK(entered->history_generation == before_enter->history_generation + 1);
  CHECK(entered->snapshot_generation >= before_enter->snapshot_generation + 2);

  // Repeated stable pause holds the proven claim without another reset.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        entered->snapshot_generation);

  pause_value = 0;
  CHECK(hooks.SubmitPauseSetterForTesting(UnPauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto exited = hooks.CurrentSnapshot();
  CHECK(exited->phase == thps8::state::TitlePhase::Unknown);
  CHECK(exited->history_generation == entered->history_generation + 1);

  // An internal caller can never reassert even when the raw byte is true.
  auto internal = PauseObservation();
  internal.caller = thps8::pause::PauseCallerClass::DirectPause82198460;
  pause_value = 1;
  CHECK(hooks.SubmitPauseSetterForTesting(internal).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  // Wrong-owner visits run retail only. They cannot sample, withdraw, consume
  // ingress, or execute the guest command queue.
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);
  CHECK(hooks.SubmitPauseSetterForTesting(internal).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);
  pause_value = 0;
  CHECK(hooks.SubmitPauseSetterForTesting(UnPauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  thps8::guest::CommandSubmission queued;
  queued.command = thps8::guest::QueryPredicate{};
  queued.revision = 1;
  queued.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                   thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(queued)).status ==
        thps8::guest::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, 0x6200);
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);
  CHECK(hooks.TakeCompletions().empty());

  // The trusted owner sees the full retained admission delta and can recover.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks.TakeCompletions().size() == 1);

  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"version\":60") != std::string::npos);
  CHECK(trace.find("\"reason\":\"pause_game_asserted\"") != std::string::npos);
  CHECK(trace.find("\"reason\":\"unpause_game_withdrawn\"") !=
        std::string::npos);
  CHECK(trace.find("\"reason\":\"stable_paused_held\"") != std::string::npos);
  CHECK(trace.find("\"reason\":\"unknown_or_internal_caller\"") !=
        std::string::npos);
  CHECK(trace.find("\"reset_reason\":\"source_invalidated\"") !=
        std::string::npos);
  CHECK(trace.find("0x6100") == std::string::npos);
}

void TestZeroOwnerAndReductionFailureDoNotDivergeProjector() {
  pause_value = 1;
  pause_read_available = true;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{
          "build-transaction", "media-transaction", "transaction-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x6300;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, 0);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  hooks.FailNextPauseReductionForTesting();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks.SerializeTrace().find("\"phase_claim_reduce_failures\":1") !=
        std::string::npos);
  CHECK(hooks.SerializeTrace().find("\"transaction_committed\":false") !=
        std::string::npos);

  // No new setter is required: the uncommitted candidate retries the same
  // active edge on the next stable owner boundary.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);
}

void TestStablePauseStatesDoNotResubmitPhaseClaims() {
  pause_value = 0;
  pause_read_available = true;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-noop", "media-noop", "noop-claim-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x6400;

  for (std::size_t index = 0; index < 1000; ++index) {
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  }
  auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"phase_claim_evaluated\":1000") != std::string::npos);
  CHECK(trace.find("\"phase_claim_submitted\":0") != std::string::npos);
  CHECK(trace.find("\"phase_claim_records\":1") != std::string::npos);

  CHECK(hooks.SubmitPauseSetterForTesting(UnPauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  pause_read_available = false;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  pause_read_available = true;
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"phase_claim_evaluated\":1002") != std::string::npos);
  CHECK(trace.find("\"phase_claim_submitted\":0") != std::string::npos);

  pause_value = 1;
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  for (std::size_t index = 0; index < 1000; ++index) {
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  }
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"phase_claim_evaluated\":2003") != std::string::npos);
  CHECK(trace.find("\"phase_claim_submitted\":1") != std::string::npos);
  CHECK(trace.find("\"source_sequence\":1") != std::string::npos);
  CHECK(trace.find("\"source_sequence\":2") == std::string::npos);
  CHECK(trace.find("\"dropped_records\":0") != std::string::npos);
}

void TestFrontendMapProjectsTransactionallyAndFailsClosed() {
  pause_value = 0;
  pause_read_available = true;
  FrontendMemory frontend;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-frontend", "media-frontend",
                                         "frontend-map-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause, nullptr, nullptr, nullptr,
      &ReadFrontend, &frontend);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x6510;

  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks.CachedInFrontend() == false);
  const auto stable_false_generation =
      hooks.CurrentSnapshot()->snapshot_generation;
  const auto reads_after_first = frontend.reads;
  CHECK(reads_after_first == 44);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(frontend.reads == reads_after_first + 44);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        stable_false_generation);

  frontend.word = 1;
  hooks.FailNextFrontendReductionForTesting();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks.CachedInFrontend() == true);
  // A contradictory next sample cancels the failed candidate instead of
  // replaying stale evidence.
  frontend.word = 0;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  frontend.word = 1;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Frontend);

  // Pause and frontend are independent sources. Conflicting positives resolve
  // to Unknown; withdrawing frontend restores the surviving pause claim.
  pause_value = 1;
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  frontend.word = 0;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);

  // Reassert, then make the bounded sample unavailable. Both public caches
  // clear and the active source withdraws with SourceInvalidated.
  frontend.word = 0x01000000u;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  frontend.available = false;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(!hooks.CachedInFrontend().has_value());
  CHECK(hooks.CurrentSnapshot()->phase ==
        thps8::state::TitlePhase::PauseOrModal);
  const auto unavailable_generation =
      hooks.CurrentSnapshot()->snapshot_generation;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        unavailable_generation);

  const auto reads_before_wrong_owner = frontend.reads;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner + 1);
  CHECK(frontend.reads == reads_before_wrong_owner);
  hooks.BeginShutdown();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(frontend.reads == reads_before_wrong_owner);

  const auto trace = hooks.SerializeTrace();
  const auto has_phase_record = [&](std::string_view reason,
                                    std::string_view resolution) {
    std::size_t cursor = 0;
    while ((cursor = trace.find(reason, cursor)) != std::string::npos) {
      const auto end = trace.find('\n', cursor);
      const auto record = trace.substr(cursor, end - cursor);
      if (record.find(resolution) != std::string::npos)
        return true;
      ++cursor;
    }
    return false;
  };
  CHECK(trace.find("\"source\":\"frontend_map\"") != std::string::npos);
  CHECK(trace.find("\"reason\":\"frontend_asserted\"") !=
        std::string::npos);
  CHECK(trace.find("\"reason\":\"stable_frontend_held\"") !=
        std::string::npos);
  CHECK(trace.find("\"reason\":\"stable_not_frontend_withdrawn\"") !=
        std::string::npos);
  CHECK(trace.find("\"reason\":\"frontend_unavailable_invalidated\"") !=
        std::string::npos);
  CHECK(trace.find("\"reset_reason\":\"source_invalidated\"") !=
        std::string::npos);
  CHECK(trace.find("\"transaction_committed\":false") !=
        std::string::npos);
  CHECK(has_phase_record("\"reason\":\"stable_frontend_held\"",
                         "\"resolution\":\"conflict\""));
  CHECK(has_phase_record("\"reason\":\"stable_not_frontend_withdrawn\"",
                         "\"resolution\":\"agreed\""));
  CHECK(std::find(fixture.calls.begin(), fixture.calls.end(), "predicate") ==
        fixture.calls.end());
}

void TestShutdownDrainNeverProjectsPauseEvidence() {
  pause_value = 1;
  pause_read_available = true;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-close", "media-close", "close-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x7100;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Closed);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  hooks.GuestThreadExitedForTesting(kOwner);
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Closed);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"pause_ingress_rejected_closed\":0") != std::string::npos);
  CHECK(trace.find("\"pause_ingress_pending\":1") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestPauseIngressOwnerAndTerminalAccounting() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-ingress", "media-ingress",
                                         "ingress-terminal-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x4100;
  constexpr std::uintptr_t kWrongOwner = 0x4200;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kWrongOwner, false);
  auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"pause_ingress_wrong_owner_drains\":1") ==
        std::string::npos);

  // Shutdown seals production before its terminal snapshot. A later boundary
  // still runs retail, but cannot mutate the already-completed trace state.
  hooks.BeginShutdown();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.GuestThreadExitedForTesting(kOwner);
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"pause_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"pause_ingress_drained\":0") != std::string::npos);
  CHECK(trace.find("\"pause_ingress_pending\":1") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestOwnerExitSnapshotsPendingPauseIngress() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-exit", "media-exit", "exit-pending-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x5100;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Accepted);

  // Exit is not a boundary writer: it must not drain or reduce, but the
  // terminal summary must make the retained evidence impossible to miss.
  hooks.GuestThreadExitedForTesting(kOwner);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"pause_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"pause_ingress_drained\":0") != std::string::npos);
  CHECK(trace.find("\"pause_ingress_pending\":1") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestMovieIngressDrainsOnlyAtMatchingPostOriginalBoundary() {
  Fixture fixture{&Original, &Predicate};
  static Fixture *active = nullptr;
  active = &fixture;
  auto original = +[](PPCContext &, std::uint8_t *) {
    active->calls.push_back("movie-boundary-original");
  };
  fixture.boundary = original;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-movie", "media-movie",
                                         "movie-ingress-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);

  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8100;
  constexpr std::uintptr_t kWrongOwner = 0x8200;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto generation = hooks.CurrentSnapshot()->snapshot_generation;
  const auto phase = hooks.CurrentSnapshot()->phase;
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kOwner).status ==
        thps8::movie::AdmissionStatus::Accepted);
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kWrongOwner)
            .status == thps8::movie::AdmissionStatus::Accepted);

  // An unproven/foreign visit executes retail but cannot consume the retained
  // diagnostic observation or alter title state.
  hooks.OnFrameBoundaryForTesting(context, base, kWrongOwner, false);
  auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"movie_ingress_drained\":0") != std::string::npos);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation == generation);
  CHECK(hooks.CurrentSnapshot()->phase == phase);

  // Guest ownership, rather than the host thread, controls consumption.
  std::thread migrated([&] {
    PPCContext migrated_context{};
    std::uint8_t migrated_base[1]{};
    hooks.OnFrameBoundaryForTesting(migrated_context, migrated_base, kOwner);
  });
  migrated.join();
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"record\":\"movie_updater_observation\"") !=
        std::string::npos);
  CHECK(trace.find("\"movie_ingress_accepted\":2") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_drained\":2") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_pending\":0") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_producer_owner_mismatches\":1") !=
        std::string::npos);
  CHECK(trace.find("\"reason\":\"producer_owner_mismatch\"") !=
        std::string::npos);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation == generation);
  CHECK(hooks.CurrentSnapshot()->phase == phase);
  CHECK(!fixture.calls.empty());
}

void TestMovieShutdownAccountingNeverMutatesTitleState() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{
          "build-movie-close", "media-movie-close", "movie-close-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8300;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto before = hooks.CurrentSnapshot();
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kOwner).status ==
        thps8::movie::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kOwner).status ==
        thps8::movie::AdmissionStatus::Closed);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.GuestThreadExitedForTesting(kOwner);
  const auto after = hooks.CurrentSnapshot();
  CHECK(after->snapshot_generation == before->snapshot_generation);
  CHECK(after->phase == before->phase);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"movie_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_drained\":0") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_pending\":1") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_rejected_closed\":0") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestSkaterIngressIsPostOriginalOwnerBoundAndDiagnosticOnly() {
  Fixture fixture{&CountingOriginal, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-skater", "media-skater", "skater-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8710;
  constexpr std::uintptr_t kWrongOwner = 0x8720;
  retail_boundary_calls.store(0, std::memory_order_relaxed);

  // The first proven boundary establishes immutable ingress ownership.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto before = hooks.CurrentSnapshot();
  CHECK(hooks
            .SubmitSkaterRegistryForTesting(SkaterAttachObservation(),
                                            {.producer = kOwner,
                                             .object = 0x1000,
                                             .key = 7,
                                             .key_valid = true})
            .status == thps8::skater::AdmissionStatus::Accepted);

  // A foreign, unproven visit executes retail but cannot consume evidence.
  hooks.OnFrameBoundaryForTesting(context, base, kWrongOwner, false);
  auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"skater_ingress_drained\":0") != std::string::npos);

  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"record\":\"skater_registry_edge\"") != std::string::npos);
  CHECK(trace.find("\"skater_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"skater_ingress_drained\":1") != std::string::npos);
  CHECK(retail_boundary_calls.load(std::memory_order_relaxed) == 3);
  const auto after = hooks.CurrentSnapshot();
  CHECK(after->snapshot_generation == before->snapshot_generation);
  CHECK(after->phase == before->phase);
}

void TestSkaterShutdownPreservesPendingEvidence() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{
          "build-skater-close", "media-skater-close", "skater-close-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8730;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks
            .SubmitSkaterRegistryForTesting(SkaterAttachObservation(),
                                            {.producer = kOwner,
                                             .object = 0x2000,
                                             .key = 8,
                                             .key_valid = true})
            .status == thps8::skater::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(hooks.SubmitSkaterRegistryForTesting(SkaterAttachObservation(), {})
            .status == thps8::skater::AdmissionStatus::Closed);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"skater_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"skater_ingress_drained\":0") != std::string::npos);
  CHECK(trace.find("\"skater_ingress_pending\":1") != std::string::npos);
}

void TestSkaterObservationBeforeProvenOwnerCannotFalseClean() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-skater-unbound", "media-skater-unbound",
                            "skater-unbound-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8740;
  CHECK(hooks
            .SubmitSkaterRegistryForTesting(SkaterAttachObservation(),
                                            {.producer = kOwner,
                                             .object = 0x3000,
                                             .key = 9,
                                             .key_valid = true})
            .status == thps8::skater::AdmissionStatus::QueueFull);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.BeginShutdown();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"skater_ingress_unbound_owner_rejections\":1") !=
        std::string::npos);
  CHECK(trace.find("\"skater_evidence_complete\":false") != std::string::npos);
}

void TestLoadingScreenIngressProjectsNormalizedFinalState() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        thps8::hooks::trace::TraceIdentity{
                            "build-loading-screen", "media-loading-screen",
                            "loading-screen-fixture"},
                        &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8750;

  // Pre-owner evidence is retained without exposing its private producer.
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto before = hooks.CurrentSnapshot();
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after = hooks.CurrentSnapshot();
  CHECK(after->snapshot_generation == before->snapshot_generation + 1);
  CHECK(after->phase == thps8::state::TitlePhase::Loading);
  auto trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace, "\"record\":\"loading_screen_edge\"") == 3);
  const auto first = trace.find("\"sequence\":1");
  const auto second = trace.find("\"sequence\":2");
  const auto third = trace.find("\"sequence\":3");
  CHECK(first != std::string::npos && second > first && third > second);
  CHECK(trace.find("\"boundary\":1,\"sequence\":1") != std::string::npos);
  CHECK(trace.find("\"boundary\":1,\"sequence\":2") != std::string::npos);
  CHECK(trace.find("\"boundary\":2,\"sequence\":3") != std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_accepted\":3") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_drained\":3") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_observed\":2") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_replayed\":2") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_lost\":0") !=
        std::string::npos);

  // All raw edges remain independently recorded, while only the normalized
  // final state of the complete boundary batch reaches the projector.
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after_repeated_edges = hooks.CurrentSnapshot();
  CHECK(after_repeated_edges->snapshot_generation ==
        after->snapshot_generation + 1);
  CHECK(after_repeated_edges->phase == thps8::state::TitlePhase::Unknown);
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"loading_screen_observation_records\":6") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_accepted\":6") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_drained\":6") !=
        std::string::npos);

  CHECK(
      hooks
          .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(), kOwner)
          .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"loading_screen_ingress_pending\":1") !=
        std::string::npos);
}

void TestLoadingScreenNormalizationIsOwnerDrainedPersistentAndProjected() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-loading-normalization",
                                         "media-loading-normalization",
                                         "loading-normalization-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8754;
  constexpr std::uintptr_t kWrongOwner = 0x8755;

  // The retained prebind prefix is one owner-drained boundary batch. Preserve
  // both raw edges before reducing Show -> Hide to a same-boundary transient.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto stable_spine = hooks.CurrentSnapshot();
  auto trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace,
                         "\"record\":\"loading_screen_normalization\"") ==
        1);
  const auto raw_first =
      trace.find("\"record\":\"loading_screen_edge\",\"boundary\":1,"
                 "\"sequence\":1");
  const auto raw_second =
      trace.find("\"record\":\"loading_screen_edge\",\"boundary\":1,"
                 "\"sequence\":2");
  const auto normalized_first = trace.find(
      "\"record\":\"loading_screen_normalization\",\"boundary\":1");
  CHECK(raw_first != std::string::npos && raw_second > raw_first &&
        normalized_first > raw_second);
  CHECK(trace.find("\"same_boundary_transient\":true") !=
        std::string::npos);
  CHECK(trace.find("\"had_prior_state\":false") != std::string::npos);
  CHECK(trace.find("\"final_active\":false") != std::string::npos);

  // State persists across batches: the next Show starts from the retained
  // inactive state and projects the final active state.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after_persistent_show = hooks.CurrentSnapshot();
  CHECK(after_persistent_show->snapshot_generation ==
        stable_spine->snapshot_generation + 1);
  CHECK(after_persistent_show->phase == thps8::state::TitlePhase::Loading);
  trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace,
                         "\"record\":\"loading_screen_normalization\"") ==
        2);
  CHECK(trace.find("\"boundary\":2,\"status\":\"normalized\","
                   "\"input_count\":1") != std::string::npos);
  const auto persisted =
      trace.find("\"had_prior_state\":true,\"initial_active\":false");
  CHECK(persisted != std::string::npos);
  CHECK(trace.find("\"final_active\":true", persisted) != std::string::npos);

  // A foreign boundary cannot consume or normalize the pending withdrawal.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kWrongOwner, true);
  const auto after_wrong_owner = hooks.CurrentSnapshot();
  CHECK(after_wrong_owner->snapshot_generation ==
        after_persistent_show->snapshot_generation);
  CHECK(after_wrong_owner->phase == thps8::state::TitlePhase::Loading);
  trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace,
                         "\"record\":\"loading_screen_normalization\"") ==
        2);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after_owner_withdrawal = hooks.CurrentSnapshot();
  CHECK(after_owner_withdrawal->snapshot_generation ==
        after_persistent_show->snapshot_generation + 1);
  CHECK(after_owner_withdrawal->phase == thps8::state::TitlePhase::Unknown);
  trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace,
                         "\"record\":\"loading_screen_normalization\"") ==
        3);
  CHECK(trace.find("\"boundary\":3,\"sequence\":4") != std::string::npos);

  // Shutdown closes the reducer but does not fabricate a boundary for an
  // accepted pending edge. Terminal lifecycle therefore accounts only the
  // four observations consumed by the three successful nonempty drains.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(trace,
                         "\"record\":\"loading_screen_normalization\"") ==
        3);
  CHECK(trace.find("\"loading_screen_ingress_pending\":1") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_batches\":3") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_observations\":4") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_transient_batches\":1") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_has_state\":true") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_active\":false") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_expected_sequence\":5") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_normalizer_closed\":true") !=
        std::string::npos);
}

void TestLoadingProjectionIsTraceIndependentDirtyAndTransactional() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8756;
  constexpr std::uintptr_t kWrongOwner = 0x8757;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.FailNextLoadingReductionForTesting();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto rolled_back = hooks.CurrentSnapshot();
  CHECK(rolled_back->phase == thps8::state::TitlePhase::Unknown);

  // A quiet, proven owner boundary retries from committed projector state.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto retried = hooks.CurrentSnapshot();
  CHECK(retried->phase == thps8::state::TitlePhase::Loading);
  CHECK(retried->snapshot_generation == rolled_back->snapshot_generation + 1);

  // Newer normalized evidence supersedes either direction of an uncommitted
  // retry. Failed Hide followed by Show must retain Loading, including across
  // a later quiet boundary.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.FailNextLoadingReductionForTesting();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Loading);
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Loading);

  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  // The inverse stale retry is equally forbidden: failed Show followed by a
  // newer Hide remains inactive on that boundary and the following quiet one.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.FailNextLoadingReductionForTesting();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Loading);

  auto dirty = LoadingScreenHideObservation();
  dirty.active_valid = false;
  CHECK(hooks.SubmitLoadingScreenForTesting(dirty, kOwner).status ==
        thps8::loading_screen::AdmissionStatus::Accepted);
  // The conflicting wrapper identity is rejected before any loading ingress
  // drain, so it neither consumes the pending invalid-active record nor
  // projects a withdrawal. The exact owner then drains that retained record;
  // its invalid-active evidence, not a wrong-owner drain counter, dirties the
  // cumulative transport and withdraws the committed Loading claim.
  hooks.OnFrameBoundaryForTesting(context, base, kWrongOwner, true);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Loading);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);

  // Cumulative transport dirt is sticky: later clean input cannot reassert.
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  hooks.BeginShutdown();
}

void TestLoadingScreenPrebindPreservesMismatchAndOverflowPrefix() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-loading-prebind-overflow",
                                         "media-loading-prebind-overflow",
                                         "loading-prebind-overflow-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8751;
  constexpr std::uintptr_t kForeignOwner = 0x8752;

  for (std::size_t index = 0;
       index < thps8::loading_screen::PrebindFifo::kCapacity; ++index) {
    const auto observation = index % 2 == 0 ? LoadingScreenShowObservation()
                                            : LoadingScreenHideObservation();
    const auto producer = index == 0 ? kForeignOwner : kOwner;
    CHECK(hooks.SubmitLoadingScreenForTesting(observation, producer).status ==
          thps8::loading_screen::AdmissionStatus::Accepted);
  }
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::QueueFull);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after_drain = hooks.CurrentSnapshot();
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto after_quiet_boundary = hooks.CurrentSnapshot();
  CHECK(after_quiet_boundary->snapshot_generation ==
        after_drain->snapshot_generation);
  CHECK(after_quiet_boundary->phase == after_drain->phase);

  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"loading_screen_prebind_observed\":17") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_retained\":16") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_replayed\":16") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_overflow\":1") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_prebind_lost\":1") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_accepted\":16") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_drained\":16") !=
        std::string::npos);
  CHECK(trace.find("\"loading_screen_ingress_producer_owner_mismatches\":1") !=
        std::string::npos);
  CHECK(trace.find("\"sequence\":1") < trace.find("\"sequence\":16"));
}

void TestLoadingScreenPrebindShutdownDiscardsAndSeals() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-loading-prebind-shutdown",
                                         "media-loading-prebind-shutdown",
                                         "loading-prebind-shutdown-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8753;
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenHideObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Accepted);

  hooks.BeginShutdown();
  CHECK(hooks
            .SubmitLoadingScreenForTesting(LoadingScreenShowObservation(),
                                            kOwner)
            .status == thps8::loading_screen::AdmissionStatus::Closed);
  const auto counters = hooks.LoadingScreenPrebindCountersForTesting();
  CHECK(counters.observed == 2);
  CHECK(counters.retained == 2);
  CHECK(counters.replayed == 0);
  CHECK(counters.shutdown_discards == 2);
  CHECK(counters.lost == 2);
  CHECK(counters.pending == 0);
  CHECK(!counters.integrity);
}

void TestLevelLaunchPrebindOwnerDrainAndTerminalSnapshotAreDiagnosticOnly() {
  Fixture fixture{&Original, &Predicate};
  LevelLaunchTraceFixture launch_trace;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr,
      {.context = &launch_trace,
       .boundary_drained = &CaptureLevelLaunchBoundary,
       .terminal = &CaptureLevelLaunchTerminal});
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8761;

  CHECK(hooks.SubmitLevelLaunchForTesting(LevelLaunchObservation(), kOwner)
            .status == thps8::level_launch::AdmissionStatus::Accepted);
  auto prebind = hooks.LevelLaunchSnapshotForTesting();
  CHECK(!prebind.ingress_bound);
  CHECK(prebind.prebind.observed == 1);
  CHECK(prebind.prebind.pending == 1);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(launch_trace.boundary_callbacks == 1);
  CHECK(launch_trace.evidence.size() == 1);
  CHECK(launch_trace.provenance[0] ==
        thps8::hooks::LevelLaunchDrainProvenance::BoundaryOwner);
  CHECK(launch_trace.evidence[0].usable);
  CHECK(launch_trace.evidence[0].producer_owner_match);
  const auto title_before = hooks.CurrentSnapshot();

  CHECK(hooks.SubmitLevelLaunchForTesting(LevelLaunchObservation(), kOwner)
            .status == thps8::level_launch::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(launch_trace.boundary_callbacks == 2);
  CHECK(launch_trace.evidence.size() == 2);
  CHECK(launch_trace.provenance[1] ==
        thps8::hooks::LevelLaunchDrainProvenance::TerminalOwnerDrain);
  CHECK(launch_trace.terminal_callbacks == 1);
  CHECK(launch_trace.terminal.ingress_bound);
  CHECK(launch_trace.terminal.ingress_closed);
  CHECK(launch_trace.terminal.pending == 0);
  CHECK(launch_trace.terminal.ingress.accepted == 2);
  CHECK(launch_trace.terminal.ingress.drained == 2);
  CHECK(launch_trace.terminal.prebind.observed == 1);
  CHECK(launch_trace.terminal.prebind.replayed == 1);
  CHECK(launch_trace.terminal.prebind.integrity);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        title_before->snapshot_generation);
  CHECK(hooks.SubmitLevelLaunchForTesting(LevelLaunchObservation(), kOwner)
            .status == thps8::level_launch::AdmissionStatus::Closed);
}

void TestLevelLaunchFollowupPrebindDrainAndTerminalAreOrderedDiagnosticOnly() {
  Fixture fixture{&Original, &Predicate};
  LevelLaunchFollowupTraceFixture followup_trace;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, {},
      {.context = &followup_trace,
       .boundary_drained = &CaptureLevelLaunchFollowupBoundary,
       .terminal = &CaptureLevelLaunchFollowupTerminal});
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8762;

  CHECK(hooks.SubmitLevelLaunchFollowupForTesting(
                  LevelLaunchFollowupObservation(1), kOwner)
            .status ==
        thps8::level_launch_followup::AdmissionStatus::Accepted);
  const auto prebind = hooks.LevelLaunchFollowupSnapshotForTesting();
  CHECK(!prebind.ingress_bound);
  CHECK(prebind.prebind.pending == 1);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(followup_trace.boundary_callbacks == 1);
  CHECK(followup_trace.evidence.size() == 1);
  CHECK(followup_trace.evidence[0].sequence == 1);
  CHECK(followup_trace.evidence[0].usable);
  CHECK(followup_trace.provenance[0] ==
        thps8::hooks::LevelLaunchDrainProvenance::BoundaryOwner);
  const auto title_before = hooks.CurrentSnapshot();

  CHECK(hooks.SubmitLevelLaunchFollowupForTesting(
                  LevelLaunchFollowupObservation(2), kOwner)
            .status ==
        thps8::level_launch_followup::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(followup_trace.boundary_callbacks == 2);
  CHECK(followup_trace.evidence.size() == 2);
  CHECK(followup_trace.evidence[1].sequence == 2);
  CHECK(followup_trace.provenance[1] ==
        thps8::hooks::LevelLaunchDrainProvenance::TerminalOwnerDrain);
  CHECK(followup_trace.terminal_callbacks == 1);
  CHECK(followup_trace.terminal.ingress_bound);
  CHECK(followup_trace.terminal.ingress_closed);
  CHECK(followup_trace.terminal.pending == 0);
  CHECK(followup_trace.terminal.ingress.accepted == 2);
  CHECK(followup_trace.terminal.ingress.drained == 2);
  CHECK(followup_trace.terminal.prebind.replayed == 1);
  CHECK(followup_trace.terminal.prebind.integrity);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        title_before->snapshot_generation);
  hooks.BeginShutdown();
  CHECK(followup_trace.terminal_callbacks == 1);
  CHECK(hooks.SubmitLevelLaunchFollowupForTesting(
                  LevelLaunchFollowupObservation(3), kOwner)
            .status == thps8::level_launch_followup::AdmissionStatus::Closed);
}

void TestLevelLaunchCorePrebindDrainAndTerminalAreOrderedDiagnosticOnly() {
  Fixture fixture{&Original, &Predicate};
  LevelLaunchCoreTraceFixture core_trace;
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture, std::nullopt, nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, {}, {},
      {.context = &core_trace,
       .boundary_drained = &CaptureLevelLaunchCoreBoundary,
       .terminal = &CaptureLevelLaunchCoreTerminal});
  core_trace.hooks = &hooks;
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8763;
  using Caller = thps8::level_launch_core::CallerClass;

  CHECK(hooks.SubmitLevelLaunchCoreForTesting({Caller::Unnamed}, kOwner)
            .status == thps8::level_launch_core::AdmissionStatus::Accepted);
  CHECK(!hooks.LevelLaunchCoreSnapshotForTesting().ingress_bound);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(core_trace.callback_lock_was_free);
  CHECK(core_trace.boundary_callbacks == 1);
  CHECK(core_trace.evidence.size() == 1);
  CHECK(core_trace.evidence[0].sequence == 1);
  CHECK(core_trace.evidence[0].usable);
  CHECK(core_trace.provenance[0] ==
        thps8::hooks::LevelLaunchDrainProvenance::BoundaryOwner);
  const auto title_before = hooks.CurrentSnapshot();

  CHECK(hooks.SubmitLevelLaunchCoreForTesting({Caller::LaunchGame}, kOwner)
            .status == thps8::level_launch_core::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  CHECK(core_trace.boundary_callbacks == 2);
  CHECK(core_trace.evidence.size() == 2);
  CHECK(core_trace.evidence[1].sequence == 2);
  CHECK(core_trace.provenance[1] ==
        thps8::hooks::LevelLaunchDrainProvenance::TerminalOwnerDrain);
  CHECK(core_trace.terminal_callbacks == 1);
  CHECK(core_trace.terminal.ingress_bound);
  CHECK(core_trace.terminal.ingress_closed);
  CHECK(core_trace.terminal.pending == 0);
  CHECK(core_trace.terminal.ingress.accepted == 2);
  CHECK(core_trace.terminal.ingress.drained == 2);
  CHECK(core_trace.terminal.prebind.replayed == 1);
  CHECK(core_trace.terminal.prebind.integrity);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        title_before->snapshot_generation);
  hooks.BeginShutdown();
  CHECK(core_trace.terminal_callbacks == 1);
  CHECK(hooks.SubmitLevelLaunchCoreForTesting({Caller::Retry}, kOwner).status ==
        thps8::level_launch_core::AdmissionStatus::Closed);
}

void TestCameraAssignmentIngressIsOwnerBoundAndDiagnosticOnly() {
  using Kind = thps8::camera_assignment::CandidateKind;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-camera-assignment",
                                         "media-camera-assignment",
                                         "camera-assignment-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8760;
  constexpr std::uintptr_t kForeignOwner = 0x8770;

  CHECK(hooks
            .SubmitCameraAssignmentForTesting(
                CameraAssignmentObservation(Kind::CandidateAttach), kOwner)
            .status == thps8::camera_assignment::AdmissionStatus::QueueFull);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto before = hooks.CurrentSnapshot();
  for (const auto kind : {Kind::CandidateAttach, Kind::CandidateDetach,
                          Kind::CandidateReplace, Kind::CandidateUnchanged,
                          Kind::Unavailable, Kind::CandidateUnchanged}) {
    CHECK(hooks
              .SubmitCameraAssignmentForTesting(
                  CameraAssignmentObservation(kind), kOwner)
              .status == thps8::camera_assignment::AdmissionStatus::Accepted);
  }

  // A foreign visit executes the retail boundary but cannot consume retained
  // evidence. The proven guest identity may later migrate across host threads.
  hooks.OnFrameBoundaryForTesting(context, base, kForeignOwner);
  std::thread migrated([&] {
    PPCContext migrated_context{};
    std::uint8_t migrated_base[1]{};
    hooks.OnFrameBoundaryForTesting(migrated_context, migrated_base, kOwner);
  });
  migrated.join();

  const auto after = hooks.CurrentSnapshot();
  CHECK(after->snapshot_generation == before->snapshot_generation);
  CHECK(after->phase == before->phase);
  auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"camera_assignment_observation_records\":6") !=
        std::string::npos);
  CHECK(trace.find("\"camera_assignment_ingress_accepted\":6") !=
        std::string::npos);
  CHECK(trace.find("\"camera_assignment_ingress_drained\":6") !=
        std::string::npos);
  CHECK(trace.find("\"camera_assignment_unbound_owner_rejections\":1") !=
        std::string::npos);
  for (const auto kind :
       {"candidate_attach", "candidate_detach", "candidate_replace",
        "candidate_unchanged", "unavailable"}) {
    CHECK(trace.find(kind) != std::string::npos);
  }

  CHECK(hooks
            .SubmitCameraAssignmentForTesting(
                CameraAssignmentObservation(Kind::CandidateReplace), kOwner)
            .status == thps8::camera_assignment::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  trace = hooks.SerializeTrace();
  CHECK(trace.find("\"camera_assignment_ingress_pending\":1") !=
        std::string::npos);
}

struct HeldProducer {
  std::latch entered{1};
  std::latch release{1};
};

struct HeldCameraProducer {
  TitleStateHooks *hooks = nullptr;
  std::uintptr_t owner = 0;
  std::uint32_t viewport = 0;
  std::latch entered{1};
  std::latch release{1};
};

struct HeldBoundary {
  std::atomic<bool> hold{false};
  std::latch entered{1};
  std::latch release{1};
};

HeldBoundary *held_boundary = nullptr;

void BlockingOriginal(PPCContext &, std::uint8_t *) {
  if (!held_boundary || !held_boundary->hold.load(std::memory_order_acquire)) {
    return;
  }
  held_boundary->entered.count_down();
  held_boundary->release.wait();
}

void HoldProducer(void *opaque) {
  auto &held = *static_cast<HeldProducer *>(opaque);
  held.entered.count_down();
  held.release.wait();
}

void SubmitAndHoldCameraProducer(void *opaque) {
  auto &held = *static_cast<HeldCameraProducer *>(opaque);
  CHECK(held.hooks
            ->SubmitCameraContinuityForTesting(
                CameraCreateObservation(), held.viewport, {}, {true, 0}, 0,
                held.owner)
            .status == thps8::camera_continuity::AdmitStatus::Accepted);
  held.entered.count_down();
  held.release.wait();
}

std::size_t CountOccurrences(std::string_view text, std::string_view needle) {
  std::size_t count = 0;
  for (std::size_t position = 0;
       (position = text.find(needle, position)) != std::string_view::npos;
       position += needle.size()) {
    ++count;
  }
  return count;
}

void TestShutdownWaitsForProducersAndTerminalIsImmutable() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-quiescence", "media-quiescence",
                                         "quiescence-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8500;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  HeldProducer held;
  std::thread producer(
      [&] { CHECK(hooks.RunProducerForTesting(&HoldProducer, &held)); });
  held.entered.wait();

  std::atomic<bool> first_returned = false;
  std::atomic<bool> second_returned = false;
  std::thread first_shutdown([&] {
    hooks.BeginShutdown();
    first_returned.store(true, std::memory_order_release);
  });
  // This is a deterministic observation of the seal, not a timing delay.
  while (hooks.RunProducerForTesting(nullptr, nullptr)) {
    std::this_thread::yield();
  }
  std::thread second_shutdown([&] {
    hooks.BeginShutdown();
    second_returned.store(true, std::memory_order_release);
  });
  CHECK(!first_returned.load(std::memory_order_acquire));
  CHECK(!second_returned.load(std::memory_order_acquire));

  held.release.count_down();
  producer.join();
  first_shutdown.join();
  second_shutdown.join();
  CHECK(first_returned.load(std::memory_order_acquire));
  CHECK(second_returned.load(std::memory_order_acquire));

  CHECK(hooks.SubmitPauseSetterForTesting(PauseObservation()).status ==
        thps8::pause::AdmissionStatus::Closed);
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kOwner).status ==
        thps8::movie::AdmissionStatus::Closed);
  hooks.GuestThreadExitedForTesting(kOwner);
  const auto terminal = hooks.SerializeTrace();
  hooks.GuestThreadExitedForTesting(kOwner);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.SerializeTrace() == terminal);
  CHECK(CountOccurrences(terminal, "\"record\":\"guest_thread_exit\"") == 1);
  CHECK(terminal.find("\"pause_ingress_rejected_closed\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"movie_ingress_rejected_closed\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"producer_cutoff\":\"producer_gate_seal\"") !=
        std::string::npos);
}

void TestConcurrentShutdownHasOneWinnerAndDrainsAdmittedProducerOnce() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v35-shutdown",
                                         "media-v35-shutdown",
                                         "v35-shutdown-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8510;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  HeldCameraProducer held{&hooks, kOwner, 0x1250};
  std::thread producer([&] {
    CHECK(hooks.RunProducerForTesting(&SubmitAndHoldCameraProducer, &held));
  });
  held.entered.wait();

  std::array<std::thread, 8> shutdown_threads;
  std::array<std::atomic<bool>, 8> returned{};
  for (std::size_t index = 0; index < shutdown_threads.size(); ++index) {
    shutdown_threads[index] = std::thread([&, index] {
      hooks.BeginShutdown();
      returned[index].store(true, std::memory_order_release);
    });
  }
  while (hooks.RunProducerForTesting(nullptr, nullptr))
    std::this_thread::yield();
  for (const auto &value : returned)
    CHECK(!value.load(std::memory_order_acquire));

  held.release.count_down();
  producer.join();
  for (auto &thread : shutdown_threads)
    thread.join();
  for (const auto &value : returned)
    CHECK(value.load(std::memory_order_acquire));

  CHECK(hooks.CameraContinuityPendingForTesting() == 0);
  const auto counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  const auto trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(
            trace, "\"provenance\":\"terminal_ingress_drain\"") == 1);
  CHECK(trace.find("\"camera_lifecycle_ingress_pending\":0") !=
        std::string::npos);
}

void TestConcurrentTerminalPublicationIsExactlyOnceAndReentrant() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v35-publish",
                                         "media-v35-publish",
                                         "v35-publish-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x8518);
  fixture.trace_reentry_owner = &hooks;
  const auto sink_count_before = fixture.trace_snapshots.size();
  std::array<std::thread, 8> publishers;
  for (auto &publisher : publishers)
    publisher = std::thread([&] { hooks.PublishShutdownTerminal(); });
  for (auto &publisher : publishers)
    publisher.join();
  fixture.trace_reentry_owner = nullptr;

  Check(fixture.trace_snapshots.size() == sink_count_before + 1,
        "concurrent publication emits exactly one sink snapshot");
  CHECK(fixture.trace_reentries == 1);
  const auto trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(
            trace,
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
        1);
  CHECK(trace.find("\"record\":\"guest_thread_exit\"") ==
        std::string::npos);
  CHECK(trace.find("\"private_owner\":") == std::string::npos);
  CHECK(trace.find("\"owner_token\":") == std::string::npos);
}

void TestDestructorPublishesOnceAndExplicitPublicationIsIdempotent() {
  Fixture destructor_fixture{&Original, &Predicate};
  std::size_t sink_count_before_destructor = 0;
  {
    TitleStateHooks hooks(
        Ops(destructor_fixture), &CallPredicate, &destructor_fixture,
        thps8::hooks::trace::TraceIdentity{"build-v35-destructor",
                                           "media-v35-destructor",
                                           "v35-destructor-fixture"},
        &CaptureTrace, &destructor_fixture, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0x8519);
    sink_count_before_destructor = destructor_fixture.trace_snapshots.size();
  }
  Check(destructor_fixture.trace_snapshots.size() ==
            sink_count_before_destructor + 1,
        "destructor-only publication emits exactly one sink snapshot");
  CHECK(CountOccurrences(
            destructor_fixture.trace_snapshots.back(),
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
        1);
  CHECK(destructor_fixture.trace_snapshots.back().find(
            "\"record\":\"guest_thread_exit\"") == std::string::npos);

  Fixture shutdown_first_destructor_fixture{&Original, &Predicate};
  std::size_t shutdown_first_destructor_baseline = 0;
  {
    TitleStateHooks hooks(
        Ops(shutdown_first_destructor_fixture), &CallPredicate,
        &shutdown_first_destructor_fixture,
        thps8::hooks::trace::TraceIdentity{
            "build-v35-shutdown-first-destructor",
            "media-v35-shutdown-first-destructor",
            "v35-shutdown-first-destructor-fixture"},
        &CaptureTrace, &shutdown_first_destructor_fixture, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0x851B);
    hooks.BeginShutdown();
    shutdown_first_destructor_baseline =
        shutdown_first_destructor_fixture.trace_snapshots.size();
  }
  Check(shutdown_first_destructor_fixture.trace_snapshots.size() ==
            shutdown_first_destructor_baseline + 1,
        "destructor publishes once after an independently completed shutdown");
  const auto &shutdown_first_destructor =
      shutdown_first_destructor_fixture.trace_snapshots.back();
  CHECK(shutdown_first_destructor.find("\"branch\":\"shutdown_first\"") !=
        std::string::npos);
  CHECK(shutdown_first_destructor.find("\"invalid_transitions\":0") !=
        std::string::npos);
  CHECK(shutdown_first_destructor.find(
            "\"observation_equation_valid\":true") != std::string::npos);
  CHECK(shutdown_first_destructor.find(
            "\"uniqueness_equation_valid\":true") != std::string::npos);
  CHECK(shutdown_first_destructor.find("\"branch_partition_valid\":true") !=
        std::string::npos);
  CHECK(shutdown_first_destructor.find("\"branch_complete\":true") !=
        std::string::npos);
  CHECK(shutdown_first_destructor.find("\"terminal_gate_valid\":true") !=
        std::string::npos);

  Fixture explicit_fixture{&Original, &Predicate};
  std::size_t sink_count_after_explicit = 0;
  {
    TitleStateHooks hooks(
        Ops(explicit_fixture), &CallPredicate, &explicit_fixture,
        thps8::hooks::trace::TraceIdentity{"build-v35-explicit",
                                           "media-v35-explicit",
                                           "v35-explicit-fixture"},
        &CaptureTrace, &explicit_fixture, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0x851A);
    const auto sink_count_before_explicit =
        explicit_fixture.trace_snapshots.size();
    hooks.BeginShutdown();
    hooks.PublishShutdownTerminal();
    Check(explicit_fixture.trace_snapshots.size() ==
              sink_count_before_explicit + 1,
          "explicit publication emits exactly one sink snapshot");
    sink_count_after_explicit = explicit_fixture.trace_snapshots.size();
    const auto explicit_terminal = hooks.SerializeTrace();
    CHECK(explicit_terminal.find("\"branch\":\"shutdown_first\"") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"invalid_transitions\":0") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"observation_equation_valid\":true") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"uniqueness_equation_valid\":true") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"branch_partition_valid\":true") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"branch_complete\":true") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"terminal_snapshot_ready\":true") !=
          std::string::npos);
    CHECK(explicit_terminal.find("\"terminal_gate_valid\":true") !=
          std::string::npos);
  }
  Check(explicit_fixture.trace_snapshots.size() == sink_count_after_explicit,
        "destructor does not republish explicit terminal snapshot");
}

void TestOwnerExitAndDirectPublicationRaceEmitsOneTerminal() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v35-exit-race",
                                         "media-v35-exit-race",
                                         "v35-exit-race-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8520;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto sink_count_before_race = fixture.trace_snapshots.size();

  std::latch start{1};
  std::thread owner_exit([&] {
    start.wait();
    hooks.GuestThreadExitedForTesting(kOwner);
  });
  std::thread direct([&] {
    start.wait();
    hooks.PublishShutdownTerminal();
  });
  start.count_down();
  owner_exit.join();
  direct.join();

  Check(fixture.trace_snapshots.size() == sink_count_before_race + 1,
        "owner-exit/direct-publication race emits exactly one sink snapshot");
  const auto trace = hooks.SerializeTrace();
  CHECK(CountOccurrences(
            trace,
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
        1);
  CHECK(CountOccurrences(trace, "\"record\":\"guest_thread_exit\"") <= 1);
  CHECK((trace.find("\"branch\":\"explicit_publication\"") !=
             std::string::npos ||
         trace.find("\"branch\":\"guest_owner_exit\"") !=
             std::string::npos));
  CHECK(trace.find("\"invalid_transitions\":0") != std::string::npos);
  CHECK(trace.find("\"observation_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"uniqueness_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"branch_partition_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"branch_complete\":true") != std::string::npos);
  CHECK(trace.find("\"terminal_snapshot_ready\":true") !=
        std::string::npos);
  CHECK(trace.find("\"terminal_gate_valid\":true") != std::string::npos);
  CHECK(trace.find("\"private_owner\":") == std::string::npos);
  CHECK(trace.find("\"owner_token\":") == std::string::npos);
}

void TestClosingLeasedBoundaryLeavesCancellationToShutdownWinner() {
  Fixture fixture{&BlockingOriginal, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8600;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  thps8::guest::CommandSubmission queued;
  queued.command = thps8::guest::QueryPredicate{};
  queued.revision = 1;
  queued.target = {thps8::guest::GuestPhase::MainPostRetailBoundary,
                   thps8::guest::GuestThread::MainXThread};
  CHECK(hooks.Enqueue(std::move(queued)).status ==
        thps8::guest::AdmissionStatus::Accepted);

  HeldBoundary held;
  held_boundary = &held;
  held.hold.store(true, std::memory_order_release);
  std::thread boundary([&] {
    PPCContext held_context{};
    std::uint8_t held_base[1]{};
    hooks.OnFrameBoundaryForTesting(held_context, held_base, kOwner);
  });
  held.entered.wait();

  std::atomic<bool> shutdown_returned = false;
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_returned.store(true, std::memory_order_release);
  });
  while (hooks.RunProducerForTesting(nullptr, nullptr)) {
    std::this_thread::yield();
  }
  CHECK(!shutdown_returned.load(std::memory_order_acquire));
  held.release.count_down();
  boundary.join();
  shutdown.join();
  held_boundary = nullptr;

  const auto completions = hooks.TakeCompletions();
  Check(completions.size() == 1, "closing boundary cancellation count");
  CHECK(completions[0].status == thps8::guest::CompletionStatus::Cancelled);
}

void TestOwnerExitSnapshotsPendingMovieIngress() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-movie-exit", "media-movie-exit",
                                         "movie-exit-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0x8400;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.SubmitMovieUpdaterForTesting(MovieObservation(), kOwner).status ==
        thps8::movie::AdmissionStatus::Accepted);
  hooks.GuestThreadExitedForTesting(kOwner);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"movie_ingress_accepted\":1") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_drained\":0") != std::string::npos);
  CHECK(trace.find("\"movie_ingress_pending\":1") != std::string::npos);
  CHECK(trace.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestCameraContinuityOwnerDrainAndShutdownAccounting() {
  Fixture fixture{&Original, &Predicate};
  std::size_t sink_count_after_publication = 0;
  {
    TitleStateHooks hooks(
        Ops(fixture), &CallPredicate, &fixture,
        thps8::hooks::trace::TraceIdentity{"build-camera-lifecycle",
                                           "media-camera-lifecycle",
                                           "camera-lifecycle-fixture"},
        &CaptureTrace, &fixture, true, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    constexpr std::uintptr_t kOwner = 0x8A00;
    constexpr std::uint32_t kViewport = 0x1200;

    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    const auto calls_before_shutdown = fixture.calls.size();
    CHECK(hooks
              .SubmitCameraContinuityForTesting(
                  CameraCreateObservation(), kViewport, {}, {true, 0}, 0,
                  kOwner)
              .status == thps8::camera_continuity::AdmitStatus::Accepted);
    CHECK(hooks
              .SubmitCameraContinuityForTesting(
                  CameraAssignmentComposite(), kViewport, {true, 0},
                  {true, 0x5000}, 0x5000, kOwner)
              .status == thps8::camera_continuity::AdmitStatus::Accepted);
    CHECK(hooks.CameraContinuityPendingForTesting() == 2);

    // Direct shutdown drains already-admitted evidence without inventing a
    // boundary or executing either the retail original or guest predicate.
    hooks.BeginShutdown();
    CHECK(fixture.calls.size() == calls_before_shutdown);
    const auto counters = hooks.CameraContinuityCountersForTesting();
    CHECK(counters.accepted == 2);
    CHECK(counters.drained == 2);
    CHECK(hooks.CameraContinuityPendingForTesting() == 0);
    const auto drained = hooks.SerializeTrace();
    CHECK(drained.find("\"record\":\"camera_lifecycle\"") !=
          std::string::npos);
    CHECK(drained.find("\"kind\":\"create\"") != std::string::npos);
    CHECK(drained.find("\"kind\":\"assignment\"") != std::string::npos);
    CHECK(CountOccurrences(
              drained, "\"provenance\":\"terminal_ingress_drain\"") == 2);
    CHECK(drained.find("\"camera_lifecycle_ingress_accepted\":2") !=
          std::string::npos);
    CHECK(drained.find("\"camera_lifecycle_ingress_drained\":2") !=
          std::string::npos);
    CHECK(drained.find("\"camera_lifecycle_ingress_pending\":0") !=
          std::string::npos);
    CHECK(drained.find("\"camera_lifecycle_evidence_complete\":true") !=
          std::string::npos);

    hooks.PublishShutdownTerminal();
    const auto terminal = hooks.SerializeTrace();
    sink_count_after_publication = fixture.trace_snapshots.size();
    hooks.PublishShutdownTerminal();
    hooks.GuestThreadExitedForTesting(kOwner);
    CHECK(fixture.trace_snapshots.size() == sink_count_after_publication);
    CHECK(hooks.SerializeTrace() == terminal);
    CHECK(hooks
              .SubmitCameraContinuityForTesting(
                  CameraAssignmentComposite(), kViewport, {true, 0x5000},
                  {true, 0x6000}, 0x6000, kOwner)
              .status == thps8::camera_continuity::AdmitStatus::Closed);
  }
  CHECK(fixture.trace_snapshots.size() == sink_count_after_publication);
}

void TestCameraRegistryProducerIngressIsOwnerBoundAndFailClosed() {
  using Caller = thps8::camera_registry_producer::Caller;
  using Disposition =
      thps8::camera_continuity::RegistryProducerDisposition;

  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-camera-registry-producer",
                                         "media-camera-registry-producer",
                                         "camera-registry-producer-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8A80;
  constexpr std::uint32_t kPrivateOwner = 0x1400;
  const auto available = static_cast<std::size_t>(Disposition::Available);

  // A linked observation before the first proven boundary is retained in the
  // bounded private FIFO rather than being misclassified as unbound loss.
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(), kPrivateOwner, kOwner);
  auto counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.unbound_owner_rejections == 0);
  CHECK(counters.prebind_buffer.observed == 1);
  CHECK(counters.prebind_buffer.retained == 1);
  CHECK(counters.prebind_buffer.pending == 1);
  CHECK(counters.prebind_buffer.drained == 0);
  CHECK(counters.prebind_buffer.integrity);
  CHECK(counters.registry_producer_correlation.registry_observations == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  // Owner binding drains the FIFO exactly once before later live ingress.
  counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.prebind_buffer.drained == 1);
  CHECK(counters.prebind_buffer.pending == 0);
  CHECK(counters.registry_producer_correlation.registry_observations == 1);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[0][available] ==
        1);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.prebind_buffer.drained == 1);
  CHECK(counters.registry_producer_correlation.registry_observations == 1);

  // Once bound, the same producer reaches the shared ingress and is retained
  // only in pointer-free aggregate counters.
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(), kPrivateOwner, kOwner);
  counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.registry_producer_correlation.registry_observations == 2);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[0][available] ==
        2);
  CHECK(counters.registry_producer_correlation
            .distinct_registry_owners_by_caller[0] == 1);
  CHECK(counters.registry_producer_correlation.complete);
  CHECK(hooks.SerializeTrace().find(
            "\"camera_lifecycle_evidence_complete\":false") !=
        std::string::npos);

  // Wrong producer identity is classified ahead of payload shape and poisons
  // correlation rather than allowing an apparently valid owner into it.
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(), kPrivateOwner, kOwner + 1);
  counters = hooks.CameraContinuityCountersForTesting();
  const auto producer_mismatch =
      static_cast<std::size_t>(Disposition::ProducerMismatch);
  CHECK(counters.registry_producer_correlation.registry_observations == 3);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[0]
                                                               [producer_mismatch] ==
        1);
  CHECK(!counters.registry_producer_correlation.complete);
  CHECK(counters.registry_producer_correlation.invalidations == 1);
  CHECK(counters.registry_producer_correlation
            .distinct_registry_owners_by_caller[0] == 1);

  // Unknown and malformed observations remain separately auditable even
  // after the correlation cohort has failed closed.
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(Caller::Unknown), kPrivateOwner,
      kOwner);
  auto missing_descriptor = CameraRegistryProducerObservation(Caller::Config);
  missing_descriptor.descriptor_present = false;
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      missing_descriptor, kPrivateOwner, kOwner);
  counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.registry_producer_correlation.registry_observations == 5);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[4]
                [static_cast<std::size_t>(Disposition::UnknownCaller)] == 1);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[3]
                [static_cast<std::size_t>(Disposition::DescriptorMissing)] ==
        1);
  CHECK(counters.registry_producer_correlation.invalidations == 1);
}

void TestCameraRegistryPrebindFifoReplaysInOrderAndFailsWrongProducerClosed() {
  using Caller = thps8::camera_registry_producer::Caller;
  using Disposition =
      thps8::camera_continuity::RegistryProducerDisposition;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-camera-prebind-order",
                                         "media-camera-prebind-order",
                                         "camera-prebind-order-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8AC0;
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(Caller::CanonicalCreate), 0x1500,
      kOwner);
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(Caller::SetupPrimary), 0x1501,
      kOwner + 1);
  auto counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.prebind_buffer.observed == 2);
  CHECK(counters.prebind_buffer.retained == 2);
  CHECK(counters.prebind_buffer.pending == 2);
  CHECK(counters.registry_producer_correlation.registry_observations == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  counters = hooks.CameraContinuityCountersForTesting();
  const auto available = static_cast<std::size_t>(Disposition::Available);
  const auto mismatch =
      static_cast<std::size_t>(Disposition::ProducerMismatch);
  CHECK(counters.prebind_buffer.drained == 2);
  CHECK(counters.prebind_buffer.pending == 0);
  CHECK(counters.registry_producer_correlation.registry_observations == 2);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[0][available] ==
        1);
  CHECK(counters.registry_producer_correlation
            .registry_observations_by_caller_and_disposition[1][mismatch] ==
        1);
  CHECK(counters.registry_producer_correlation.invalidations == 1);
  CHECK(!counters.registry_producer_correlation.complete);

  // Re-entering the boundary cannot replay the wiped FIFO again.
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.prebind_buffer.drained == 2);
  CHECK(counters.registry_producer_correlation.registry_observations == 2);
}

void TestCameraRegistryPrebindOverflowAndShutdownFailClosed() {
  constexpr std::uintptr_t kOwner = 0x8AE0;
  {
    Fixture overflow_fixture{&Original, &Predicate};
    TitleStateHooks overflow_hooks(
        Ops(overflow_fixture), &CallPredicate, &overflow_fixture,
        thps8::hooks::trace::TraceIdentity{"build-camera-prebind-overflow",
                                           "media-camera-prebind-overflow",
                                           "camera-prebind-overflow-fixture"},
        &CaptureTrace, &overflow_fixture, true, &ReadPause);
    CHECK(overflow_hooks.Install() == InstallStatus::Installed);
    for (std::uint32_t index = 0; index < 17; ++index) {
      TitleStateHooks::ObserveLinkedCameraRegistryProducer(
          CameraRegistryProducerObservation(), 0x1600 + index, kOwner);
    }
    auto counters = overflow_hooks.CameraContinuityCountersForTesting();
    CHECK(counters.prebind_buffer.observed == 17);
    CHECK(counters.prebind_buffer.retained == 16);
    CHECK(counters.prebind_buffer.pending == 16);
    CHECK(counters.prebind_buffer.lost == 1);
    CHECK(counters.prebind_buffer.overflow == 1);
    CHECK(!counters.prebind_buffer.integrity);

    PPCContext context{};
    std::uint8_t base[1]{};
    overflow_hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    counters = overflow_hooks.CameraContinuityCountersForTesting();
    CHECK(counters.prebind_buffer.drained == 16);
    CHECK(counters.prebind_buffer.pending == 0);
    CHECK(counters.registry_producer_correlation.registry_observations == 16);
    CHECK(counters.registry_producer_correlation.invalidations == 1);
    CHECK(!counters.registry_producer_correlation.complete);
  }

  Fixture shutdown_fixture{&Original, &Predicate};
  TitleStateHooks shutdown_hooks(
      Ops(shutdown_fixture), &CallPredicate, &shutdown_fixture,
      thps8::hooks::trace::TraceIdentity{"build-camera-prebind-shutdown",
                                         "media-camera-prebind-shutdown",
                                         "camera-prebind-shutdown-fixture"},
      &CaptureTrace, &shutdown_fixture, true, &ReadPause);
  CHECK(shutdown_hooks.Install() == InstallStatus::Installed);
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(), 0x1700, kOwner);
  TitleStateHooks::ObserveLinkedCameraRegistryProducer(
      CameraRegistryProducerObservation(), 0x1701, kOwner);
  shutdown_hooks.BeginShutdown();
  const auto counters = shutdown_hooks.CameraContinuityCountersForTesting();
  CHECK(counters.prebind_buffer.observed == 2);
  CHECK(counters.prebind_buffer.retained == 2);
  CHECK(counters.prebind_buffer.drained == 0);
  CHECK(counters.prebind_buffer.lost == 2);
  CHECK(counters.prebind_buffer.pending == 0);
  CHECK(!counters.prebind_buffer.integrity);
  CHECK(counters.registry_producer_correlation.registry_observations == 0);
  CHECK(shutdown_hooks.SerializeTrace().find("0x1700") == std::string::npos);
  CHECK(shutdown_hooks.SerializeTrace().find("0x1701") == std::string::npos);
}

void TestCameraAssignmentCorrelationLossIsAuditable() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-camera-correlation",
                                         "media-camera-correlation",
                                         "camera-correlation-fixture"},
      &CaptureTrace, &fixture, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8B00;
  constexpr std::uint32_t kViewport = 0x1300;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  for (std::size_t index = 0;
       index < thps8::camera_assignment::AssignmentIngress::kCapacity;
       ++index) {
    CHECK(hooks.SubmitCameraAssignmentForTesting(
                   CameraAssignmentObservation(
                       thps8::camera_assignment::CandidateKind::CandidateAttach),
                   kOwner)
              .status ==
          thps8::camera_assignment::AdmissionStatus::Accepted);
  }
  TitleStateHooks::ObserveLinkedCameraContinuity(
      CameraAssignmentComposite(), kViewport, {true, 0}, {true, 0x5000},
      0x5000, kOwner);
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"camera_assignment_correlation_losses\":1") !=
        std::string::npos);
  CHECK(trace.find("\"camera_lifecycle_correlation_losses\":1") !=
        std::string::npos);
  CHECK(trace.find("\"camera_lifecycle_evidence_clean\":false") !=
        std::string::npos);
  CHECK(trace.find("\"camera_assignment_evidence_complete\":false") !=
        std::string::npos);
  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"camera_assignment_correlation_losses\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_lifecycle_correlation_losses\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"shutdown_clean\":false") != std::string::npos);
}

void TestCollectorLeaseSpansShutdownAndSealsAdmission() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-collector-shutdown",
                                         "media-collector-shutdown",
                                         "collector-shutdown-fixture"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8B00;
  constexpr std::uint32_t kPrivateOwner = 0xCAFEBABE;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  auto lease = TitleStateHooks::AcquireLinkedCameraCollectorProducer();
  CHECK(lease);

  std::atomic<bool> shutdown_started{false};
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    shutdown_started.store(true, std::memory_order_release);
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (!shutdown_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  for (;;) {
    // A failed acquisition observes the seal without touching ingress state.
    auto after_seal = TitleStateHooks::AcquireLinkedCameraCollectorProducer();
    if (!after_seal)
      break;
    std::this_thread::yield();
  }
  CHECK(!TitleStateHooks::AcquireLinkedCameraCollectorProducer());
  CHECK(!shutdown_finished.load(std::memory_order_acquire));

  // The producer was admitted before SealAndWait linearized. Its complete
  // post-retail batch must commit while shutdown waits, then be included in
  // the exact terminal drain rather than rejected or left pending.
  const std::array removals{CompleteCollectorRemoval(kPrivateOwner)};
  TitleStateHooks::ObserveLinkedCameraCollector(
      lease, CompleteCollectorSweep(), removals, kOwner);
  lease = {};
  shutdown.join();
  CHECK(shutdown_finished.load(std::memory_order_acquire));
  CHECK(!TitleStateHooks::AcquireLinkedCameraCollectorProducer());

  const auto counters = hooks.CameraContinuityCountersForTesting();
  CHECK(counters.batch_accepted == 1);
  CHECK(counters.records_accepted == 2);
  CHECK(counters.drained == 2);
  CHECK(hooks.CameraContinuityPendingForTesting() == 0);
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"record\":\"camera_collector_clean_sweep_shape\"") !=
        std::string::npos);
  CHECK(terminal.find("\"record\":\"camera_collector_physical_removal\"") !=
        std::string::npos);
  CHECK(CountOccurrences(
            terminal, "\"provenance\":\"terminal_ingress_drain\"") == 2);
  CHECK(terminal.find("\"camera_collector_observations\":2") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_ingress_batches_accepted\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_ingress_records_accepted\":2") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_ingress_records_drained\":2") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_ingress_pending\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_ingress_equation_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_batch_order_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"camera_collector_evidence_complete\":true") !=
        std::string::npos);
  CHECK(terminal.find("cafebabe") == std::string::npos);
}

void TestDispatcherWrapperAccountingIsClassedBalancedAndSealed() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-wrapper", "media-wrapper",
                                         "evidence-wrapper"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x8800);

  auto expected = TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
      thps8::camera_collector::kCollectorDerivedDestructorLr);
  auto other_inner_lr =
      TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(0x8234AE28);
  auto other = TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
      0x81234567);
  CHECK(expected && other_inner_lr && other);
  expected.RetailReturned();
  expected.RetailReturned();
  other_inner_lr.RetailReturned();
  other.RetailReturned();
  expected = {};
  other_inner_lr = {};
  other = {};

  const auto engaged = hooks.SerializeTrace();
  CHECK(engaged.find("\"dispatcher_wrapper_engagement_observed\":true") !=
        std::string::npos);
  CHECK(engaged.find("\"dispatcher_wrapper_entries\":3") !=
        std::string::npos);
  CHECK(engaged.find("\"dispatcher_wrapper_returns\":3") !=
        std::string::npos);
  CHECK(engaged.find(
            "\"dispatcher_wrapper_expected_collector_entries\":1") !=
        std::string::npos);
  CHECK(engaged.find("\"dispatcher_wrapper_known_direct_entries\":0") !=
        std::string::npos);
  CHECK(engaged.find("\"dispatcher_wrapper_other_entries\":2") !=
        std::string::npos);
  CHECK(engaged.find("81234567") == std::string::npos);

  hooks.BeginShutdown();
  CHECK(!TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
      thps8::camera_collector::kCollectorDerivedDestructorLr));
  const auto sealed = hooks.SerializeTrace();
  CHECK(sealed.find("\"dispatcher_wrapper_entries\":3") !=
        std::string::npos);
  CHECK(sealed.find("\"dispatcher_wrapper_returns\":3") !=
        std::string::npos);
}

void TestLevelLaunchV55BranchSharesV51LeaseAndDrainsAtOwnerBoundary() {
  namespace branch = thps8::level_launch_v55_branch;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v55", "media-v55",
                                         "evidence-v55"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);

  auto lease = TitleStateHooks::AcquireLinkedLevelLaunchProducer();
  CHECK(lease);
  branch::Capture capture;
  auto before = capture.SnapshotCounters();
  auto before_depth = capture.ActiveDepth();
  auto scope = capture.OpenScope(reinterpret_cast<void *>(0x1000),
                                 reinterpret_cast<std::uint8_t *>(0x2000),
                                 0x5155);
  TitleStateHooks::AccumulateLinkedLevelLaunchV55BranchCapture(
      lease, before, capture.SnapshotCounters(), before_depth,
      capture.ActiveDepth());
  before = capture.SnapshotCounters();
  before_depth = capture.ActiveDepth();
  capture.ObserveReturn(reinterpret_cast<void *>(0x1000),
                        reinterpret_cast<std::uint8_t *>(0x2000),
                        branch::kEarlyPredicateLr, 0x100000001ull);
  TitleStateHooks::AccumulateLinkedLevelLaunchV55BranchCapture(
      lease, before, capture.SnapshotCounters(), before_depth,
      capture.ActiveDepth());
  before = capture.SnapshotCounters();
  before_depth = capture.ActiveDepth();
  CHECK(scope.CloseNormal(
      &lease, [](void *context, branch::Observation observation,
                 branch::ProducerToken producer) noexcept {
        auto &producer_lease =
            *static_cast<TitleStateHooks::LevelLaunchProducerLease *>(context);
        return TitleStateHooks::ObserveLinkedLevelLaunchV55Branch(
            producer_lease, observation, producer);
      }));
  TitleStateHooks::AccumulateLinkedLevelLaunchV55BranchCapture(
      lease, before, capture.SnapshotCounters(), before_depth,
      capture.ActiveDepth());

  auto snapshot = hooks.LevelLaunchV55BranchSnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.capture.scopes_admitted == 1);
  CHECK(snapshot.capture.scopes_closed_normal == 1);
  CHECK(snapshot.capture_active_depth == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x5155);
  snapshot = hooks.LevelLaunchV55BranchSnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.ingress.drained == 1);
  CHECK(snapshot.ingress.pending == 0);
  lease = {};
  hooks.PublishShutdownTerminal();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"record\":\"level_launch_predicate_shape\"") !=
        std::string::npos);
  CHECK(trace.find("\"level_launch_predicate_shape_capture_active_depth\":0") !=
        std::string::npos);
}

void TestDispatcherWrapperTransactionSpansShutdown() {
  TitleStateHooks hooks({}, nullptr, nullptr);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  auto transaction =
      TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(0x8234AE28);
  CHECK(transaction);

  std::atomic<bool> shutdown_started{false};
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    shutdown_started.store(true, std::memory_order_release);
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (!shutdown_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  while (TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
      0x8234AE28))
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  transaction.RetailReturned();
  transaction = {};
  shutdown.join();
  CHECK(shutdown_finished.load(std::memory_order_acquire));
}

void TestLevelLaunchProducerLeaseSpansShutdown() {
  TitleStateHooks hooks({}, nullptr, nullptr);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedLevelLaunchProducer();
  CHECK(lease);
  CHECK(lease.CaptureCounters() != nullptr);

  std::atomic<bool> shutdown_started{false};
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    shutdown_started.store(true, std::memory_order_release);
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (!shutdown_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  while (TitleStateHooks::AcquireLinkedLevelLaunchProducer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  CHECK(shutdown_finished.load(std::memory_order_acquire));
  CHECK(!TitleStateHooks::AcquireLinkedLevelLaunchProducer());
}

void TestLevelLaunchFollowupProducerLeaseSpansShutdown() {
  TitleStateHooks hooks({}, nullptr, nullptr);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedLevelLaunchFollowupProducer();
  CHECK(lease);
  CHECK(lease.CaptureCounters() != nullptr);
  std::atomic<bool> shutdown_started{false};
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    shutdown_started.store(true, std::memory_order_release);
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (!shutdown_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  while (TitleStateHooks::AcquireLinkedLevelLaunchFollowupProducer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  CHECK(shutdown_finished.load(std::memory_order_acquire));
  CHECK(!TitleStateHooks::AcquireLinkedLevelLaunchFollowupProducer());
}

void TestLevelLaunchCoreProducerLeaseSpansShutdown() {
  TitleStateHooks hooks({}, nullptr, nullptr);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedLevelLaunchCoreProducer();
  CHECK(lease);
  CHECK(lease.CaptureCounters() != nullptr);
  std::atomic<bool> shutdown_started{false};
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    shutdown_started.store(true, std::memory_order_release);
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (!shutdown_started.load(std::memory_order_acquire))
    std::this_thread::yield();
  while (TitleStateHooks::AcquireLinkedLevelLaunchCoreProducer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  CHECK(shutdown_finished.load(std::memory_order_acquire));
  CHECK(!TitleStateHooks::AcquireLinkedLevelLaunchCoreProducer());
}

void TestManagerSlotTransferV56LeasePrebindDrainAndShutdown() {
  namespace transfer = thps8::manager_slot_transfer_v56;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedManagerSlotTransferV56Producer();
  CHECK(lease);
  transfer::CaptureCounters capture{};
  capture.calls = 1;
  capture.original_attempts = 1;
  capture.original_returns = 1;
  capture.known_callers = 1;
  capture.pre_coherent = 1;
  capture.post_coherent = 1;
  capture.records_published = 1;
  TitleStateHooks::AccumulateLinkedManagerSlotTransferV56Capture(lease,
                                                                 capture);
  CHECK(TitleStateHooks::ObserveLinkedManagerSlotTransferV56(
      lease,
      {.caller = transfer::CallerClass::CallerA,
       .manager = transfer::ManagerClass::Usable,
       .post_current_to_proposed = transfer::Relation::Equal,
       .pre_state = transfer::ReadState::Stable,
       .post_state = transfer::ReadState::Stable},
      0x5656));
  auto snapshot = hooks.ManagerSlotTransferV56SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.capture.calls == 1);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x5656);
  snapshot = hooks.ManagerSlotTransferV56SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.ingress.drained == 1);
  CHECK(snapshot.ingress.pending == 0);

  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (TitleStateHooks::AcquireLinkedManagerSlotTransferV56Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  snapshot = hooks.ManagerSlotTransferV56SnapshotForTesting();
  CHECK(snapshot.ingress.closed);
  CHECK(snapshot.ingress.pending == 0);
  CHECK(snapshot.prebind.closed);
  CHECK(!TitleStateHooks::AcquireLinkedManagerSlotTransferV56Producer());
}

void TestRestartLevelV57LeasePrebindDrainAndShutdown() {
  namespace restart = thps8::restart_level_v57;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedRestartLevelV57Producer();
  CHECK(lease);
  restart::CaptureCounters before{};
  restart::CaptureCounters after{};
  after.outer_calls = 1;
  after.outer_qualified = 1;
  after.scopes_requested = 1;
  after.scopes_admitted = 1;
  after.scopes_closed_normal = 1;
  after.consumer_calls = 1;
  after.consumer_observed = 1;
  after.outer_original_attempts = 1;
  after.outer_original_returns = 1;
  after.consumer_original_attempts = 1;
  after.consumer_original_returns = 1;
  after.records_published = 1;
  TitleStateHooks::AccumulateLinkedRestartLevelV57Capture(
      lease, before, after, 0, 0);
  CHECK(TitleStateHooks::ObserveLinkedRestartLevelV57(
      lease, {.consumer = restart::ConsumerShape::Observed}, 0x5757));
  auto snapshot = hooks.RestartLevelV57SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.capture.outer_calls == 1);
  CHECK(snapshot.capture.consumer_observed == 1);
  CHECK(snapshot.capture_active_depth == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x5757);
  snapshot = hooks.RestartLevelV57SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.ingress.drained == 1);
  CHECK(snapshot.ingress.pending == 0);
  CHECK(snapshot.ingress.admission_integrity);
  CHECK(snapshot.ingress.retention_integrity);

  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (TitleStateHooks::AcquireLinkedRestartLevelV57Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  snapshot = hooks.RestartLevelV57SnapshotForTesting();
  CHECK(snapshot.ingress.closed);
  CHECK(snapshot.ingress.pending == 0);
  CHECK(snapshot.prebind.closed);
  CHECK(snapshot.capture.outer_original_inflight == 0);
  CHECK(snapshot.capture.consumer_original_inflight == 0);
  CHECK(!TitleStateHooks::AcquireLinkedRestartLevelV57Producer());
}

void TestDispatchWindowV73LeaseOwnerPrebindAndShutdown() {
  namespace v73 = thps8::dispatch_window_v73;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedDispatchWindowV73Producer();
  CHECK(lease);
  v73::CaptureCounters before{}, after{};
  after.scopes_requested=1; after.scopes_admitted=1;
  after.scopes_closed_normal=1; after.dispatch_calls=2;
  after.target_key_matches=1; after.target_returned=1;
  after.later_key_matches=1; after.later_returned=1;
  after.outer_original_attempts=1; after.outer_original_returns=1;
  after.dispatch_original_attempts=2; after.dispatch_original_returns=2;
  after.records_published=1;
  TitleStateHooks::AccumulateLinkedDispatchWindowV73Capture(
      lease,before,after,0,0);
  v73::Observation observation{v73::DispatchState::Returned,
      v73::DispatchState::Returned,v73::RelativeOrder::TargetBeforeLater,
      v73::WindowState::Normal,v73::PoisonReason::None};
  CHECK(TitleStateHooks::ObserveLinkedDispatchWindowV73(
      lease,observation,0x7373));
  auto snapshot=hooks.DispatchWindowV73SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending==1);
  CHECK(snapshot.capture.records_published==1);

  PPCContext context{}; std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context,base,0x7373);
  snapshot=hooks.DispatchWindowV73SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.prebind.replayed==1);
  CHECK(snapshot.ingress.drained==1);
  CHECK(snapshot.ingress.pending==0);
  hooks.OnFrameBoundaryForTesting(context,base,0x7374);
  CHECK(hooks.DispatchWindowV73SnapshotForTesting().ingress.drained==1);
  v73::CaptureCounters saturated{};
  saturated.records_published=std::numeric_limits<std::uint64_t>::max();
  TitleStateHooks::AccumulateLinkedDispatchWindowV73Capture(
      lease,{},saturated,0,0);
  snapshot=hooks.DispatchWindowV73SnapshotForTesting();
  CHECK(snapshot.capture.records_published==
        std::numeric_limits<std::uint64_t>::max());
  CHECK(snapshot.capture.arithmetic_faults>0);
  TitleStateHooks::AccumulateLinkedDispatchWindowV73Capture(
      lease,after,before,1,0);
  CHECK(hooks.DispatchWindowV73SnapshotForTesting().capture.arithmetic_faults>0);

  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&]{hooks.BeginShutdown();shutdown_finished.store(true,std::memory_order_release);});
  while(TitleStateHooks::AcquireLinkedDispatchWindowV73Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease={}; shutdown.join();
  snapshot=hooks.DispatchWindowV73SnapshotForTesting();
  CHECK(snapshot.ingress.closed);
  CHECK(snapshot.ingress.pending==0);
  CHECK(snapshot.prebind.closed);
  CHECK(snapshot.capture_active_depth==0);
  CHECK(!TitleStateHooks::AcquireLinkedDispatchWindowV73Producer());
}

void TestNotifyBailDoneV58LeasePrebindDrainAndShutdown() {
  namespace bail = thps8::notify_bail_done_v58;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedNotifyBailDoneV58Producer();
  CHECK(lease);
  bail::CaptureCounters before{};
  bail::CaptureCounters after{};
  after.calls = 1;
  after.expected_direct = 1;
  after.input_r3_nonzero = 1;
  after.script_nonzero = 1;
  after.original_attempts = 1;
  after.original_returns = 1;
  after.return_exact_one = 1;
  after.records_published = 1;
  TitleStateHooks::AccumulateLinkedNotifyBailDoneV58Capture(lease, before,
                                                            after);
  CHECK(TitleStateHooks::ObserveLinkedNotifyBailDoneV58(
      lease,
      {.caller = bail::CallerClass::ExpectedDirect,
       .input_r3 = bail::InputR3Class::Nonzero,
       .script = bail::ScriptClass::Nonzero,
       .normal_return = bail::ReturnClass::ExactOne},
      0x5858));
  auto snapshot = hooks.NotifyBailDoneV58SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.capture.calls == 1);
  CHECK(snapshot.capture.original_returns == 1);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0x5858);
  snapshot = hooks.NotifyBailDoneV58SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.ingress.drained == 1);
  CHECK(snapshot.ingress.pending == 0);
  CHECK(snapshot.ingress.admission_integrity);
  CHECK(snapshot.ingress.retention_integrity);

  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (TitleStateHooks::AcquireLinkedNotifyBailDoneV58Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  snapshot = hooks.NotifyBailDoneV58SnapshotForTesting();
  CHECK(snapshot.ingress.closed);
  CHECK(snapshot.ingress.pending == 0);
  CHECK(snapshot.prebind.closed);
  CHECK(snapshot.capture.original_inflight == 0);
  CHECK(!TitleStateHooks::AcquireLinkedNotifyBailDoneV58Producer());
}

void TestViewportRegistryV59PrebindRemovalCensorAndShutdownGate() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  namespace tuple = thps8::viewport_registry_generation_tuple_v67;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v59", "media-v59",
                                         "evidence-v59"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x5959;
  constexpr std::uint32_t kNodeA = 0x1000;
  constexpr std::uint32_t kOwnerA = 0x2000;
  constexpr std::uint32_t kNodeB = 0x3000;
  constexpr std::uint32_t kOwnerB = 0x4000;

  auto insertion = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(insertion);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      insertion, ViewportRegistryV59Observation(),
      {.node = kNodeA,
       .owner = kOwnerA,
       .descriptor_tuple = {0, 0x1010, 0x1414},
       .tuple_status = tuple::ProducerTupleStatus::Complete},
      kOwner);
  auto snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.bridge.prebind_attempts == 1);
  insertion = {};

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.ingress.admitted == 1);
  CHECK(snapshot.ingress.events_drained == 1);

  auto collector = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(collector);
  auto complete_removal = CompleteViewportRegistryV59Removal(kNodeA, kOwnerA);
  complete_removal.descriptor_tuple = {0, 0x1010, 0x1414};
  complete_removal.tuple_status = tuple::CollectorTupleStatus::Complete;
  const std::array removal{complete_removal};
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      collector, removal, kOwner);
  collector = {};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.ingress.removed == 1);
  CHECK(snapshot.ingress.active == 0);
  CHECK(snapshot.ingress.events_drained == 2);
  CHECK(snapshot.bridge.collector_batches == 1);
  CHECK(snapshot.bridge.collector_candidates == 1);
  CHECK(snapshot.bridge.unbound_nonempty_collector_batches == 0);
  CHECK(snapshot.generation_tuple_census.insertion_complete == 1);
  CHECK(snapshot.generation_tuple_census.removal_complete == 1);
  CHECK(snapshot.generation_tuple_census.removal_equality_masks[7] == 1);

  auto censored = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(censored);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      censored, ViewportRegistryV59Observation(), {kNodeB, kOwnerB}, kOwner);
  censored = {};

  auto held = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(held);
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  held = {};
  shutdown.join();

  snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.ingress.closed);
  CHECK(snapshot.ingress.active == 0);
  CHECK(snapshot.ingress.terminal_censored == 1);
  CHECK(snapshot.ingress.events_pending == 0);
  CHECK(snapshot.ingress.events_drained == 4);
  CHECK(snapshot.ingress.clean);
  CHECK(snapshot.prebind.closed);
  CHECK(snapshot.prebind.clean);
  CHECK(snapshot.bridge.observations == 2);
  CHECK(snapshot.bridge.usable_insertions == 2);
  CHECK(snapshot.bridge.transport_accepts == 2);
  CHECK(!TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer());
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"viewport_registry_v59_terminal_seen\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_evidence_complete\":true") !=
        std::string::npos);
  CHECK(trace.find("1000") == std::string::npos);
  CHECK(trace.find("2000") == std::string::npos);
}

void TestViewportRegistryV59RejectsWrongProducerAndCollectorBatchAtomically() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x595A;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  auto producer = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(producer);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      producer, ViewportRegistryV59Observation(false), {}, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      producer, ViewportRegistryV59Observation(), {0x1100, 0x2100},
      kOwner + 1);
  producer = {};
  auto snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.bridge.observations == 2);
  CHECK(snapshot.bridge.unusable_observations == 1);
  CHECK(snapshot.bridge.direct_ingress_attempts == 1);
  CHECK(snapshot.bridge.transport_accepts == 1);
  CHECK(snapshot.ingress.submitted_insertions == 1);
  CHECK(snapshot.ingress.rejected_insertions == 1);
  CHECK(snapshot.ingress.insertion_producer_mismatches == 1);
  CHECK(!snapshot.ingress.clean);

  // Establish one valid active pair, then submit a two-item collector batch
  // containing one unknown pair. The ingress preflight must reject the entire
  // batch: the valid first item cannot be partially removed.
  auto valid = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(valid);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      valid, ViewportRegistryV59Observation(), {0x1200, 0x2200}, kOwner);
  valid = {};
  auto collector = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(collector);
  const std::array removals{
      CompleteViewportRegistryV59Removal(0x1200, 0x2200),
      CompleteViewportRegistryV59Removal(0x1300, 0x2300)};
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      collector, removals, kOwner);
  collector = {};
  snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.bridge.collector_batches == 1);
  CHECK(snapshot.bridge.collector_candidates == 2);
  CHECK(snapshot.ingress.submitted_removals == 2);
  CHECK(snapshot.ingress.rejected_removals == 2);
  CHECK(snapshot.ingress.removed == 0);
  CHECK(snapshot.ingress.active == 1);
  CHECK(snapshot.ingress.unmatched_removals == 1);
}

void TestViewportRegistryV59PreboundaryCollectorFailsClosedWithoutRetention() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v59-early",
                                         "media-v59-early",
                                         "evidence-v59-early"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x595B;
  auto collector = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(collector);
  const std::array removal{
      CompleteViewportRegistryV59Removal(0x1400, 0x2400)};
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      collector, removal, kOwner);
  collector = {};
  auto snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.bridge.collector_batches == 1);
  CHECK(snapshot.bridge.collector_candidates == 1);
  CHECK(snapshot.bridge.unbound_nonempty_collector_batches == 1);
  CHECK(snapshot.ingress.removal_batches == 0);
  CHECK(snapshot.ingress.submitted_removals == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.BeginShutdown();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"viewport_registry_v59_engaged\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_bridge_equation_valid\":false") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v62_bridge_bound_valid\":false") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_evidence_complete\":false") !=
        std::string::npos);
  CHECK(trace.find("1400") == std::string::npos);
  CHECK(trace.find("2400") == std::string::npos);
}

void TestViewportRegistryV59EmptyCollectorNeutralUntilBoundAndThenReconciles() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v59-empty",
                                         "media-v59-empty",
                                         "evidence-v59-empty"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x595D;
  const std::span<const thps8::camera_collector::PrivateRemovalEnvelope> empty;

  auto early = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(early);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      early, empty, kOwner);
  early = {};
  auto snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.bridge.collector_batches == 0);
  CHECK(snapshot.bridge.collector_candidates == 0);
  CHECK(snapshot.bridge.unbound_nonempty_collector_batches == 0);
  CHECK(snapshot.ingress.removal_batches == 0);
  CHECK(snapshot.ingress.submitted_removals == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  auto bound = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(bound);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      bound, empty, kOwner);
  bound = {};
  snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.bridge.collector_batches == 1);
  CHECK(snapshot.bridge.collector_candidates == 0);
  CHECK(snapshot.ingress.removal_batches == 1);
  CHECK(snapshot.ingress.submitted_removals == 0);
  CHECK(snapshot.ingress.equations);
  CHECK(snapshot.ingress.clean);

  hooks.BeginShutdown();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"viewport_registry_v59_engaged\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_bridge_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_ingress_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_evidence_complete\":false") !=
        std::string::npos);
}

void TestViewportRegistryV59EarlyEmptyCollectorRemainsTerminallyAbsent() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v59-empty-absence",
                                         "media-v59-empty-absence",
                                         "evidence-v59-empty-absence"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x595E;
  const std::span<const thps8::camera_collector::PrivateRemovalEnvelope> empty;
  auto lease = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(lease);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      lease, empty, kOwner);
  lease = {};
  auto snapshot = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(snapshot.bridge.collector_batches == 0);
  CHECK(snapshot.bridge.collector_candidates == 0);
  CHECK(snapshot.bridge.unbound_nonempty_collector_batches == 0);
  CHECK(snapshot.ingress.equations);
  CHECK(snapshot.ingress.clean);
  CHECK(snapshot.prebind.equations);
  CHECK(snapshot.prebind.clean);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.BeginShutdown();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"viewport_registry_v59_engaged\":false") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_bridge_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v62_bridge_bound_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_ingress_equation_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v59_evidence_complete\":false") !=
        std::string::npos);
}

void TestViewportRegistryV59SharedLeaseSpansBothLegacyFanoutsAndShutdown() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x595C;
  constexpr std::uint32_t kNode = 0x1500;
  constexpr std::uint32_t kPrivateOwner = 0x2500;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  // A default composite lease is a strict no-diagnostics path. These helpers
  // must not consult the global owner or reacquire the gate behind the outer
  // wrapper's back.
  TitleStateHooks::ViewportRegistryMembershipV59ProducerLease unavailable;
  const std::array unavailable_removals{
      CompleteViewportRegistryV59Removal(kNode, kPrivateOwner)};
  TitleStateHooks::ObserveLinkedCameraRegistryProducerWithV59Lease(
      unavailable, CameraRegistryProducerObservation(), kPrivateOwner, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      unavailable, ViewportRegistryV59Observation(), {kNode, kPrivateOwner},
      kOwner);
  TitleStateHooks::ObserveLinkedCameraCollectorWithV59Lease(
      unavailable, CompleteCollectorSweep(), unavailable_removals, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      unavailable, unavailable_removals, kOwner);
  CHECK(hooks.CameraContinuityCountersForTesting()
            .registry_producer_correlation.registry_observations == 0);
  CHECK(hooks.CameraContinuityCountersForTesting().batch_accepted == 0);
  CHECK(hooks.ViewportRegistryMembershipV59SnapshotForTesting()
            .bridge.observations == 0);
  CHECK(hooks.ViewportRegistryMembershipV59SnapshotForTesting()
            .bridge.collector_batches == 0);

  auto shared = TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(shared);
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer())
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));

  // The gate is now sealed. Legacy publication remains independent of V59
  // usability, and all three calls must still commit through the one lease
  // admitted before the seal rather than attempting a nested reacquisition.
  TitleStateHooks::ObserveLinkedCameraRegistryProducerWithV59Lease(
      shared, CameraRegistryProducerObservation(), kPrivateOwner, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      shared, ViewportRegistryV59Observation(false), {}, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
      shared, ViewportRegistryV59Observation(), {kNode, kPrivateOwner}, kOwner);

  const std::array removals{
      CompleteViewportRegistryV59Removal(kNode, kPrivateOwner)};
  TitleStateHooks::ObserveLinkedCameraCollectorWithV59Lease(
      shared, CompleteCollectorSweep(), removals, kOwner);
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      shared, removals, kOwner);
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  shared = {};
  shutdown.join();

  const auto camera = hooks.CameraContinuityCountersForTesting();
  CHECK(camera.registry_producer_correlation.registry_observations == 1);
  CHECK(camera.batch_accepted == 1);
  CHECK(camera.records_accepted == 2);
  const auto membership = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(membership.bridge.observations == 2);
  CHECK(membership.bridge.usable_insertions == 1);
  CHECK(membership.bridge.unusable_observations == 1);
  CHECK(membership.bridge.collector_batches == 1);
  CHECK(membership.bridge.collector_candidates == 1);
  CHECK(membership.ingress.removed == 1);
  CHECK(membership.ingress.active == 0);
  CHECK(membership.ingress.closed);
  CHECK(!TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer());
}

void TestCollectorBatchIsAtomicOrderedPrivateAndTraced() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-collector", "media-collector",
                                         "evidence-collector"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x8C00;
  constexpr std::uint32_t kPrivateOwner = 0xDEADBEEF;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const std::array removals{CompleteCollectorRemoval(kPrivateOwner)};
  const auto admission = hooks.SubmitCameraCollectorForTesting(
      CompleteCollectorSweep(), removals, kOwner);
  CHECK(admission.status == thps8::camera_continuity::AdmitStatus::Accepted);
  CHECK(hooks.CameraContinuityPendingForTesting() == 2);

  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  CHECK(hooks.CameraContinuityPendingForTesting() == 0);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"record\":\"camera_collector_clean_sweep_shape\"") !=
        std::string::npos);
  CHECK(trace.find("\"record\":\"camera_collector_physical_removal\"") !=
        std::string::npos);
  CHECK(trace.find("\"camera_collector_observations\":2") !=
        std::string::npos);
  CHECK(trace.find("deadbeef") == std::string::npos);
}

void TestMainHandoffPrebindsWithoutAuthorityAndDrainsAtNextExactOwner() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-owner",
                                         "media-handoff-owner",
                                         "handoff-owner-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  auto evidence = MainHandoffEvidence();
  CHECK(hooks.SubmitMainHandoffForTesting(evidence).status ==
        thps8::main_handoff::AdmissionStatus::Accepted);
  auto counters = hooks.MainHandoffCountersForTesting();
  CHECK(!counters.owner_bound);
  CHECK(counters.pending == 1);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA100, false);
  counters = hooks.MainHandoffCountersForTesting();
  CHECK(!counters.owner_bound);
  CHECK(counters.drained == 0);
  CHECK(counters.pending == 1);

  constexpr std::uintptr_t kOwner = 0xA200;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner, true);
  counters = hooks.MainHandoffCountersForTesting();
  CHECK(counters.owner_bound);
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  CHECK(counters.pending == 0);
  CHECK(counters.AdmissionEquationValid());
  CHECK(counters.QueueEquationValid());
  const auto live = hooks.SerializeTrace();
  CHECK(live.find("\"record\":\"main_handoff_span_run\"") ==
        std::string::npos);
  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"record\":\"main_handoff_span_run\"") !=
        std::string::npos);
  CHECK(terminal.find("a100") == std::string::npos);
  CHECK(terminal.find("a200") == std::string::npos);
}

void TestMainHandoffShutdownTerminalDrainAndPostSealRejection() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-terminal",
                                         "media-handoff-terminal",
                                         "handoff-terminal-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  constexpr std::uintptr_t kOwner = 0xA300;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner, true);
  constexpr std::uintptr_t kThread = 0xA301;
  constexpr std::uintptr_t kRing = 0xA302;
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureCoordinatorEnter(kThread);
  thps8::main_handoff::CaptureDf50Enter(kThread, kRing);
  thps8::main_handoff::CaptureDf50Return(kThread, kRing);
  const auto completed =
      thps8::main_handoff::CaptureCoordinatorReturn(kThread);
  CHECK(completed.completed);
  const auto disposition =
      TitleStateHooks::ObserveLinkedMainHandoffCompleted(completed.evidence);
  CHECK(disposition == thps8::main_handoff::ReportDisposition::Accepted);
  thps8::main_handoff::CompleteCaptureReport(disposition);
  hooks.BeginShutdown();
  const auto counters = hooks.MainHandoffCountersForTesting();
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  CHECK(counters.pending == 0);
  CHECK(counters.closed);
  CHECK(counters.AdmissionEquationValid());
  CHECK(counters.QueueEquationValid());
  CHECK(hooks.SubmitMainHandoffForTesting(MainHandoffEvidence()).status ==
        thps8::main_handoff::AdmissionStatus::Closed);
  CHECK(hooks.MainHandoffCountersForTesting().rejected_closed == 0);
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"provenance\":\"terminal_ingress_drain\"") !=
        std::string::npos);
  CHECK(trace.find("\"main_handoff_capture_counter_delta_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"main_handoff_terminal_gate_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"capture_cutoff_censored\":0") !=
        std::string::npos);
  CHECK(trace.find("\"capture_cutoff_active_coordinators\":0") !=
        std::string::npos);
  CHECK(trace.find("\"main_handoff_capture_cutoff_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("a300") == std::string::npos);
  CHECK(trace.find("a301") == std::string::npos);
  CHECK(trace.find("a302") == std::string::npos);
}

void TestMainHandoffCaptureFaultDeltaFailsTerminalGateIdempotently() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-fault-delta",
                                         "media-handoff-fault-delta",
                                         "handoff-fault-delta-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA380, true);

  // These are process-static, lock-free capture faults inside this owner's
  // baseline window. They never carry a raw identity into retained evidence.
  (void)thps8::main_handoff::CaptureCoordinatorReturn(0xA381);
  thps8::main_handoff::CaptureCoordinatorEnter(0xA382);
  thps8::main_handoff::CaptureCoordinatorEnter(0xA382);
  (void)thps8::main_handoff::CaptureCoordinatorReturn(0xA382);
  const auto nested_completion =
      thps8::main_handoff::CaptureCoordinatorReturn(0xA382);
  CHECK(nested_completion.completed);
  const auto nested_disposition =
      TitleStateHooks::ObserveLinkedMainHandoffCompleted(
          nested_completion.evidence);
  CHECK(nested_disposition ==
        thps8::main_handoff::ReportDisposition::Rejected);
  thps8::main_handoff::CompleteCaptureReport(nested_disposition);
  thps8::main_handoff::CaptureDf50Enter(0xA383, 0xA384);

  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"capture_delta_nested_entries\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_orphan_coordinator_returns\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_orphan_df50_entries\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_terminal_gate_valid\":false") !=
        std::string::npos);
  CHECK(terminal.find("a381") == std::string::npos);
  CHECK(terminal.find("a382") == std::string::npos);
  CHECK(terminal.find("a383") == std::string::npos);
  CHECK(terminal.find("a384") == std::string::npos);
  hooks.BeginShutdown();
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestMainHandoffShutdownWithoutOwnerCensorsPendingEvidence() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-censored",
                                         "media-handoff-censored",
                                         "handoff-censored-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  CHECK(hooks.SubmitMainHandoffForTesting(MainHandoffEvidence()).status ==
        thps8::main_handoff::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  const auto counters = hooks.MainHandoffCountersForTesting();
  CHECK(!counters.owner_bound);
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 0);
  CHECK(counters.pending == 1);
  CHECK(counters.closed);
  CHECK(counters.QueueEquationValid());
}

struct HeldMainHandoffProducer {
  TitleStateHooks *hooks = nullptr;
  std::latch entered{1};
  std::latch release{1};
};

void HoldMainHandoffProducer(void *opaque) {
  auto &held = *static_cast<HeldMainHandoffProducer *>(opaque);
  CHECK(held.hooks->SubmitMainHandoffForTesting(MainHandoffEvidence()).status ==
        thps8::main_handoff::AdmissionStatus::Accepted);
  held.entered.count_down();
  held.release.wait();
}

void TestMainHandoffProducerLeaseLinearizesShutdown() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture, std::nullopt,
                        nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA400, true);
  HeldMainHandoffProducer held{.hooks = &hooks};
  std::thread producer([&] {
    CHECK(hooks.RunProducerForTesting(&HoldMainHandoffProducer, &held));
  });
  held.entered.wait();
  std::atomic<bool> shutdown_finished{false};
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_finished.store(true, std::memory_order_release);
  });
  while (hooks.RunProducerForTesting(nullptr, nullptr))
    std::this_thread::yield();
  CHECK(!shutdown_finished.load(std::memory_order_acquire));
  held.release.count_down();
  producer.join();
  shutdown.join();
  const auto counters = hooks.MainHandoffCountersForTesting();
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  CHECK(counters.pending == 0);
}

void TestMainHandoffReturnAfterEpochSealCompletesRejectedReport() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-sealed-report",
                                         "media-handoff-sealed-report",
                                         "handoff-sealed-report-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA500, true);

  HeldMainHandoffProducer held{.hooks = &hooks};
  constexpr std::uintptr_t kThread = 0xA501;
  constexpr std::uintptr_t kRing = 0xA502;
  thps8::main_handoff::CaptureCoordinatorEnter(kThread);
  thps8::main_handoff::CaptureDf50Enter(kThread, kRing);
  thps8::main_handoff::CaptureDf50Return(kThread, kRing);
  std::thread producer([&] {
    CHECK(hooks.RunProducerForTesting(&HoldMainHandoffProducer, &held));
  });
  held.entered.wait();
  std::thread shutdown([&] { hooks.BeginShutdown(); });
  while (hooks.RunProducerForTesting(nullptr, nullptr))
    std::this_thread::yield();

  const auto completed =
      thps8::main_handoff::CaptureCoordinatorReturn(kThread);
  CHECK(completed.completed);
  const auto disposition =
      TitleStateHooks::ObserveLinkedMainHandoffCompleted(completed.evidence);
  CHECK(disposition == thps8::main_handoff::ReportDisposition::Rejected);
  thps8::main_handoff::CompleteCaptureReport(disposition);

  held.release.count_down();
  producer.join();
  shutdown.join();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"capture_delta_report_inflight\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_report_accepted\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_report_rejected\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_report_unavailable\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_capture_report_equation_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_terminal_gate_valid\":false") !=
        std::string::npos);
  CHECK(terminal.find("a501") == std::string::npos);
  CHECK(terminal.find("a502") == std::string::npos);
}

void TestMainHandoffEpochSealDoesNotWaitForActiveCoordinator() {
  Fixture fixture{&Original, &Predicate};
  std::uint64_t sealed_generation = 0;
  {
    TitleStateHooks hooks(
        Ops(fixture), &CallPredicate, &fixture,
        thps8::hooks::trace::TraceIdentity{"build-handoff-active-seal",
                                           "media-handoff-active-seal",
                                           "handoff-active-seal-fixture"},
        nullptr, nullptr, false, &ReadPause);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    hooks.OnFrameBoundaryForTesting(context, base, 0xA600, true);

    constexpr std::uintptr_t kThread = 0xA601;
    constexpr std::uintptr_t kRing = 0xA602;
    thps8::main_handoff::CaptureAckEnter(
        thps8::main_handoff::AckCaller::Expected, kThread);
    thps8::main_handoff::CaptureAckReturn(
        thps8::main_handoff::AckCaller::Expected, kThread);
    thps8::main_handoff::CaptureCoordinatorEnter(kThread);
    thps8::main_handoff::CaptureDf50Enter(kThread, kRing);
    hooks.BeginShutdown();
    const auto terminal = hooks.SerializeTrace();
    CHECK(terminal.find("\"capture_epoch_sealed\":true") !=
          std::string::npos);
    CHECK(terminal.find("\"capture_active_coordinators\":1") !=
          std::string::npos);
    CHECK(terminal.find("\"capture_active_writers\":0") !=
          std::string::npos);
    CHECK(terminal.find("\"capture_cutoff_censored\":1") !=
          std::string::npos);
    CHECK(terminal.find("\"capture_cutoff_active_coordinators\":1") !=
          std::string::npos);
    CHECK(terminal.find(
              "\"main_handoff_capture_cutoff_cardinality_valid\":true") !=
          std::string::npos);
    CHECK(terminal.find(
              "\"main_handoff_capture_cutoff_partition_valid\":true") !=
          std::string::npos);
    CHECK(terminal.find(
              "\"main_handoff_capture_cutoff_report_exclusion_valid\":true") !=
          std::string::npos);
    CHECK(terminal.find("\"main_handoff_capture_cutoff_valid\":true") !=
          std::string::npos);
    CHECK(terminal.find("\"main_handoff_terminal_gate_valid\":true") !=
          std::string::npos);

    const auto sealed = thps8::main_handoff::SnapshotCaptureCounters();
    sealed_generation = sealed.generation;
    thps8::main_handoff::CaptureCoordinatorEnter(0xA603);
    thps8::main_handoff::CaptureDf50Enter(0xA603, 0xA604);
    thps8::main_handoff::CaptureDf50Return(0xA603, 0xA604);
    thps8::main_handoff::CaptureProducerPublished(
        thps8::main_handoff::ProducerCaller::PathA, 0xA603, 0xA604);
    const auto after_post_seal =
        thps8::main_handoff::SnapshotCaptureCounters();
    CHECK(after_post_seal.coordinator_entries == sealed.coordinator_entries);
    CHECK(after_post_seal.producer_publications ==
          sealed.producer_publications);

    thps8::main_handoff::CaptureDf50Return(kThread, kRing);
    const auto completed =
        thps8::main_handoff::CaptureCoordinatorReturn(kThread);
    CHECK(completed.completed);
    const auto disposition =
        TitleStateHooks::ObserveLinkedMainHandoffCompleted(completed.evidence);
    CHECK(disposition == thps8::main_handoff::ReportDisposition::Rejected);
    thps8::main_handoff::CompleteCaptureReport(disposition);
    CHECK(hooks.SerializeTrace() == terminal);
  }

  Fixture next_fixture{&Original, &Predicate};
  TitleStateHooks next(Ops(next_fixture), &CallPredicate, &next_fixture);
  CHECK(next.Install() == InstallStatus::Installed);
  const auto reopened = thps8::main_handoff::SnapshotCaptureCounters();
  CHECK(reopened.epoch_open);
  CHECK(reopened.generation > sealed_generation);
  CHECK(reopened.active_coordinators == 0);
  CHECK(reopened.active_writers == 0);
  CHECK(reopened.report_inflight == 0);
}

void TestMainHandoffPreDf50CoordinatorIsCutoffCensoredWithoutWait() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-handoff-pre-df50-cutoff",
                                         "media-handoff-pre-df50-cutoff",
                                         "handoff-pre-df50-cutoff-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA700, true);
  constexpr std::uintptr_t kThread = 0xA701;
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureCoordinatorEnter(kThread);

  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"capture_cutoff_censored\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_cutoff_active_coordinators\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_active_writers\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_report_inflight\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_capture_cutoff_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_terminal_gate_valid\":true") !=
        std::string::npos);

  const auto completed =
      thps8::main_handoff::CaptureCoordinatorReturn(kThread);
  CHECK(completed.completed);
  const auto disposition =
      TitleStateHooks::ObserveLinkedMainHandoffCompleted(completed.evidence);
  CHECK(disposition == thps8::main_handoff::ReportDisposition::Rejected);
  thps8::main_handoff::CompleteCaptureReport(disposition);
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestMainTailTaskVisitPairsAfterHandoffOnExactOwnerBoundary() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-task-visit-pair",
                                         "media-task-visit-pair",
                                         "task-visit-pair-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kThread = 0xA802;
  constexpr std::uintptr_t kRing = 0xA803;
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureCoordinatorEnter(kThread);
  thps8::main_handoff::CaptureDf50Enter(kThread, kRing);
  thps8::main_handoff::CaptureDf50Return(kThread, kRing);
  const auto completed =
      thps8::main_handoff::CaptureCoordinatorReturn(kThread);
  CHECK(completed.completed);
  CHECK(completed.evidence.usable);
  CHECK(completed.evidence.ack_attached);
  CHECK(completed.evidence.ack_before_coordinator);
  const auto disposition =
      TitleStateHooks::ObserveLinkedMainHandoffCompleted(completed.evidence);
  CHECK(disposition == thps8::main_handoff::ReportDisposition::Accepted);
  thps8::main_handoff::CompleteCaptureReport(disposition);
  CHECK(TitleStateHooks::ObserveLinkedMainTailTaskVisitCompleted(
            MainTailTaskVisitEvidence(7)) ==
        thps8::main_tail_task_visit::ReportDisposition::Accepted);

  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA800, false);
  CHECK(hooks.MainTailTaskVisitCountersForTesting().pending == 1);
  constexpr std::uintptr_t kOwner = 0xA801;
  hooks.OnFrameBoundaryForTesting(context, base, kOwner, true);
  const auto counters = hooks.MainTailTaskVisitCountersForTesting();
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  CHECK(counters.pending == 0);
  CHECK(counters.SubmissionEquationValid());
  CHECK(counters.QueueEquationValid());
  const auto live = hooks.SerializeTrace();
  CHECK(live.find("\"record\":\"main_tail_task_visit_run\"") ==
        std::string::npos);
  CHECK(live.find("a800") == std::string::npos);
  CHECK(live.find("a801") == std::string::npos);
  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"record\":\"main_tail_task_visit_run\"") !=
        std::string::npos);
  CHECK(terminal.find("\"same_boundary_handoff_paired\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"opaque_entries\":1") != std::string::npos);
  CHECK(terminal.find("\"opaque_returns\":1") != std::string::npos);
  CHECK(terminal.find("\"opaque_balance_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"task_opaque_order_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("\"pairing_faults\":0") != std::string::npos);
}

void TestMainTailTaskVisitTerminalDrainAndPostSealRejection() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-task-visit-terminal",
                                         "media-task-visit-terminal",
                                         "task-visit-terminal-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xA900, true);
  CHECK(hooks
            .SubmitMainTailTaskVisitForTesting(MainTailTaskVisitEvidence(9))
            .status ==
        thps8::main_tail_task_visit::AdmissionStatus::Accepted);
  hooks.BeginShutdown();
  const auto counters = hooks.MainTailTaskVisitCountersForTesting();
  CHECK(counters.accepted == 1);
  CHECK(counters.drained == 1);
  CHECK(counters.pending == 0);
  CHECK(counters.closed);
  CHECK(hooks
            .SubmitMainTailTaskVisitForTesting(MainTailTaskVisitEvidence(10))
            .status == thps8::main_tail_task_visit::AdmissionStatus::Closed);
  CHECK(TitleStateHooks::ObserveLinkedMainTailTaskVisitCompleted(
            MainTailTaskVisitEvidence(11)) ==
        thps8::main_tail_task_visit::ReportDisposition::Rejected);
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"provenance\":\"terminal_ingress_drain\"") !=
        std::string::npos);
  CHECK(terminal.find("\"record\":\"main_tail_task_visit_terminal_summary\"") !=
        std::string::npos);
  CHECK(terminal.find("\"terminal_censored\":true") !=
        std::string::npos);
  CHECK(terminal.find("a900") == std::string::npos);
  hooks.BeginShutdown();
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestCombinedTailOpaqueActiveCutoffIsCensoredAndImmutable() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-tail-opaque-cutoff",
                                         "media-tail-opaque-cutoff",
                                         "tail-opaque-cutoff-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xAA00, true);
  constexpr std::uintptr_t kThread = 0xAA01;
  thps8::main_tail_task_visit::BeginInterval(kThread);
  thps8::main_tail_task_visit::TaskEnter(
      thps8::main_tail_task_visit::TaskCaller::ExpectedMainTail, kThread);
  thps8::main_tail_task_visit::TaskReturn(
      thps8::main_tail_task_visit::TaskCaller::ExpectedMainTail, kThread);
  thps8::main_tail_task_visit::OpaqueScanEnter(
      thps8::main_tail_task_visit::OpaqueCaller::ExpectedMainTail, kThread);

  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"cutoff_opaque_active\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"cutoff_between_task_opaque\":0") !=
        std::string::npos);
  CHECK(terminal.find("\"main_tail_task_visit_cutoff_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("aa00") == std::string::npos);
  CHECK(terminal.find("aa01") == std::string::npos);

  thps8::main_tail_task_visit::OpaqueScanReturn(
      thps8::main_tail_task_visit::OpaqueCaller::ExpectedMainTail, kThread);
  const auto completed =
      thps8::main_tail_task_visit::CloseIntervalAtBoundary(kThread);
  CHECK(completed.completed);
  const auto disposition =
      TitleStateHooks::ObserveLinkedMainTailTaskVisitCompleted(
          completed.evidence);
  CHECK(disposition ==
        thps8::main_tail_task_visit::ReportDisposition::Rejected);
  thps8::main_tail_task_visit::CompleteCaptureReport(disposition);
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestMainHandoffAcknowledgementFaultsFailClosedAndAreAccounted() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-ack-faults",
                                         "media-ack-faults",
                                         "ack-faults-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xAB00, true);
  const auto baseline = thps8::main_handoff::SnapshotCaptureCounters();
  constexpr std::uintptr_t kThread = 0xAB01;
  constexpr std::uintptr_t kOtherThread = 0xAB02;
  constexpr std::uintptr_t kRing = 0xAB03;

  const auto complete = [&](bool expect_attached) {
    thps8::main_handoff::CaptureCoordinatorEnter(kThread);
    thps8::main_handoff::CaptureDf50Enter(kThread, kRing);
    thps8::main_handoff::CaptureDf50Return(kThread, kRing);
    const auto result =
        thps8::main_handoff::CaptureCoordinatorReturn(kThread);
    CHECK(result.completed);
    CHECK(result.evidence.ack_attached == expect_attached);
    CHECK(!result.evidence.usable);
    const auto disposition =
        TitleStateHooks::ObserveLinkedMainHandoffCompleted(result.evidence);
    CHECK(disposition == thps8::main_handoff::ReportDisposition::Rejected);
    thps8::main_handoff::CompleteCaptureReport(disposition);
  };

  // A coordinator without a preceding acknowledgement remains observable but
  // cannot become usable handoff evidence.
  complete(false);

  // Unknown callers and a cross-thread return both attach structurally while
  // preserving the exact reason that the relationship must fail closed.
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Unknown, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Unknown, kThread);
  complete(true);

  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kOtherThread);
  complete(true);

  // Orphan returns and nested acknowledgement entry are capture faults, never
  // synthetic acknowledgements for a later coordinator.
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  complete(true);

  const auto delta = thps8::main_handoff::DeltaCaptureCounters(
      thps8::main_handoff::SnapshotCaptureCounters(), baseline);
  CHECK(delta.delta_valid);
  CHECK(delta.coordinator_without_ack == 1);
  CHECK(delta.ack_unknown == 1);
  CHECK(delta.ack_cross_thread == 1);
  CHECK(delta.orphan_ack_returns == 1);
  CHECK(delta.ack_reentries == 1);
  CHECK(delta.report_rejected == 4);
  CHECK(delta.AckEntryEquationValid());
  CHECK(delta.AckPendingEquationValid());
  CHECK(delta.AckCoordinatorEquationValid());
  hooks.BeginShutdown();
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"capture_delta_coordinator_without_ack\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_ack_unknown\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_orphan_ack_returns\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_ack_reentries\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_delta_ack_cross_thread\":1") !=
        std::string::npos);
  CHECK(terminal.find(
            "\"main_handoff_capture_counter_anomaly_free\":false") !=
        std::string::npos);
  CHECK(terminal.find("ab01") == std::string::npos);
  CHECK(terminal.find("ab02") == std::string::npos);
  CHECK(terminal.find("ab03") == std::string::npos);
  CHECK(terminal.find("ab00") == std::string::npos);
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestActiveAcknowledgementCutoffRejectsLateReturnAndFreezesTerminal() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-ack-cutoff",
                                         "media-ack-cutoff",
                                         "ack-cutoff-fixture"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, 0xAC00, true);
  constexpr std::uintptr_t kThread = 0xAC01;
  thps8::main_handoff::CaptureAckEnter(
      thps8::main_handoff::AckCaller::Expected, kThread);
  hooks.BeginShutdown();
  const auto sealed = thps8::main_handoff::SnapshotCaptureCounters();
  CHECK(!sealed.epoch_open);
  CHECK(sealed.active_acknowledgements == 1);
  const auto terminal = hooks.SerializeTrace();
  CHECK(terminal.find("\"capture_active_acknowledgements\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_cutoff_censored\":1") !=
        std::string::npos);
  CHECK(terminal.find("\"capture_ack_cutoff_state\":\"ack_active\"") !=
        std::string::npos);
  CHECK(terminal.find("\"main_handoff_capture_cutoff_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find(
            "\"main_handoff_capture_ack_entry_equation_valid\":true") !=
        std::string::npos);
  CHECK(terminal.find("ac01") == std::string::npos);
  CHECK(terminal.find("ac00") == std::string::npos);

  thps8::main_handoff::CaptureAckReturn(
      thps8::main_handoff::AckCaller::Expected, kThread);
  const auto after_late_return =
      thps8::main_handoff::SnapshotCaptureCounters();
  CHECK(after_late_return.active_acknowledgements ==
        sealed.active_acknowledgements);
  CHECK(after_late_return.ack_returns == sealed.ack_returns);
  CHECK(hooks.SerializeTrace() == terminal);
}

void TestFrontendWitnessIngressIsLeaseBoundAndOwnerDrained() {
  using namespace thps8::frontend_readiness;
  constexpr std::uintptr_t kOwner = 0x4800;
  constexpr std::uintptr_t kOther = 0x4801;

  TitleStateHooks hooks({}, nullptr, nullptr, std::nullopt, nullptr, nullptr,
                        false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&BlockingFrontendWitnessOriginal) ==
        InstallStatus::Installed);

  // An admitted natural-call producer before the first proven boundary cannot
  // create or select an ingress owner.
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(false),
                                                   kOwner);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(true),
                                                   kOther);
  }
  auto snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(!snapshot.ingress_bound);
  CHECK(snapshot.prebind.observed == 2);
  CHECK(snapshot.prebind.retained == 1);
  CHECK(snapshot.prebind.overflow == 1);
  CHECK(snapshot.prebind.pending == 1);
  CHECK(snapshot.prebind.observation_partition_valid);
  CHECK(snapshot.prebind.retention_balance_valid);
  CHECK(snapshot.counters.submissions == 0);

  PPCContext context{};
  std::uint8_t base[1]{};
  std::latch original_entered(1);
  std::latch original_release(1);
  frontend_witness_original_entered = &original_entered;
  frontend_witness_original_release = &original_release;
  std::thread binding_boundary(
      [&] { hooks.OnFrameBoundaryForTesting(context, base, kOwner); });
  original_entered.wait();
  // Owner binding replays the retained candidate under the ingress mutex
  // before retail begins. A live observation cannot overtake it while retail
  // is blocked; capacity one rejects the later item explicitly.
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(true),
                                                   kOther);
  }
  original_release.count_down();
  binding_boundary.join();
  frontend_witness_original_entered = nullptr;
  frontend_witness_original_release = nullptr;
  snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(snapshot.ingress_bound);
  CHECK(snapshot.prebind.replayed == 1);
  CHECK(snapshot.prebind.pending == 0);
  CHECK(snapshot.prebind.retention_balance_valid);
  CHECK(snapshot.counters.drain_calls == 1);
  CHECK(snapshot.counters.drained == 1);
  CHECK(snapshot.counters.full_losses == 1);
  CHECK(snapshot.winner.has_value());
  CHECK(!snapshot.winner->evidence.value);
  CHECK(snapshot.winner->sequence == 1);

  // The producer token is correlation evidence only. Same, other, and zero
  // producers are all admitted and classed when the exact boundary owner
  // consumes them.
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(true),
                                                   kOwner);
  }
  auto wrong = hooks.DrainFrontendWitnessForTesting(kOther);
  CHECK(wrong.status == DrainStatus::WrongBoundaryOwner);
  CHECK(!wrong.witness);
  snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(snapshot.counters.pending == 1);
  CHECK(snapshot.counters.wrong_owner_drains == 1);

  // Host-worker migration does not change the logical guest-owner token.
  std::thread migrated([&] {
    PPCContext migrated_context{};
    std::uint8_t migrated_base[1]{};
    hooks.OnFrameBoundaryForTesting(migrated_context, migrated_base, kOwner);
  });
  migrated.join();
  snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(snapshot.winner.has_value());
  CHECK(!snapshot.winner->evidence.value);
  CHECK(snapshot.winner->producer_class == ProducerClass::SameOwner);
  CHECK(snapshot.counters.producer_same == 2);

  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(false),
                                                   kOther);
  }
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(true), 0);
  }
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  snapshot = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(snapshot.counters.accepted == 4);
  CHECK(snapshot.counters.drained == 4);
  CHECK(snapshot.counters.producer_same == 2);
  CHECK(snapshot.counters.producer_other == 1);
  CHECK(snapshot.counters.producer_zero == 1);
  CHECK(snapshot.counters.submission_partition_valid);
  CHECK(snapshot.counters.retention_balance_valid);
  CHECK(snapshot.counters.producer_partition_valid);
  // Witness traffic never claims a title phase or touches the frontend cache.
  CHECK(hooks.CurrentSnapshot()->phase == thps8::state::TitlePhase::Unknown);
  CHECK(!hooks.CachedInFrontend().has_value());
  CHECK(hooks.TakeCompletions().empty());
}

void TestFrontendWitnessShutdownBeforeOwnerCensorsPrebindExactly() {
  using namespace thps8::frontend_readiness;
  TitleStateHooks hooks({}, nullptr, nullptr, std::nullopt, nullptr, nullptr,
                        false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  {
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    TitleStateHooks::ObserveLinkedFrontendWitness(lease,
                                                   FrontendWitness(true),
                                                   0x4820);
  }
  hooks.BeginShutdown();
  const auto terminal = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(terminal.terminal);
  CHECK(!terminal.ingress_bound);
  CHECK(terminal.prebind.observed == 1);
  CHECK(terminal.prebind.retained == 1);
  CHECK(terminal.prebind.replayed == 0);
  CHECK(terminal.prebind.shutdown_censored == 1);
  CHECK(terminal.prebind.pending == 0);
  CHECK(terminal.prebind.observation_partition_valid);
  CHECK(terminal.prebind.retention_balance_valid);
  CHECK(terminal.counters.submissions == 0);
}

void TestFrontendWitnessCaptureIsPerHooksOwnerAndTerminallyFrozen() {
  using namespace thps8::frontend_readiness;
  for (std::size_t generation = 0; generation < 2; ++generation) {
    HookFrontendCaptureFixture fixture;
    TitleStateHooks hooks({}, nullptr, nullptr, std::nullopt, nullptr, nullptr,
                          false, &ReadPause);
    CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
    auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
    CHECK(lease);
    const CaptureOps ops{.read = &ReadHookFrontendCapture,
                         .original_context = &fixture,
                         .original = &CallHookFrontendCaptureOriginal,
                         .observation_context = &lease,
                         .observe = &ObserveHookFrontendCapture};
    CHECK(TitleStateHooks::CaptureLinkedFrontendWitness(
              lease, ops, nullptr, nullptr, kNaturalWitnessLinkRegister,
              0x2000, 0x4830 + generation) == 1);
    CHECK(fixture.originals == 1);
    auto live = hooks.FrontendWitnessSnapshotForTesting();
    CHECK(live.capture.phase == CapturePhase::Captured);
    CHECK(live.capture.counters.calls == 1);
    CHECK(live.capture.counters.capture_attempts == 1);
    CHECK(live.capture.counters.captured == 1);
    CHECK(live.capture.counters.originals == 1);
    CHECK(live.capture.counters.observations == 1);
    lease = {};
    hooks.BeginShutdown();
    const auto terminal = hooks.FrontendWitnessSnapshotForTesting();
    CHECK(terminal.capture.phase == CapturePhase::Captured);
    CHECK(terminal.capture.counters.calls == 1);

    // A stale wrapper without a producer lease remains retail-transparent and
    // cannot mutate the frozen per-owner capture epoch.
    TitleStateHooks::FrontendWitnessProducerLease unavailable;
    CaptureOps fallback_ops = ops;
    fallback_ops.observation_context = &unavailable;
    CHECK(TitleStateHooks::CaptureLinkedFrontendWitness(
              unavailable, fallback_ops, nullptr, nullptr,
              kNaturalWitnessLinkRegister, 0x2000, 0x4999) == 1);
    CHECK(fixture.originals == 2);
    const auto frozen = hooks.FrontendWitnessSnapshotForTesting();
    CHECK(frozen.capture.counters.calls == terminal.capture.counters.calls);
    CHECK(frozen.capture.counters.originals ==
          terminal.capture.counters.originals);
    CHECK(frozen.prebind.observed == terminal.prebind.observed);
  }
}

void TestFrontendWitnessTraceComposesCapturePrebindAndOwnerDrain() {
  using namespace thps8::frontend_readiness;
  constexpr std::uintptr_t kOwner = 0x4840;
  HookFrontendCaptureFixture fixture;
  TitleStateHooks hooks(
      {}, nullptr, nullptr,
      thps8::hooks::trace::TraceIdentity{"build-witness-v48",
                                         "media-witness-v48",
                                         "fixture-witness-v48"},
      nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
  CHECK(lease);
  const CaptureOps ops{.read = &ReadHookFrontendCapture,
                       .original_context = &fixture,
                       .original = &CallHookFrontendCaptureOriginal,
                       .observation_context = &lease,
                       .observe = &ObserveHookFrontendCapture};
  CHECK(TitleStateHooks::CaptureLinkedFrontendWitness(
            lease, ops, nullptr, nullptr, kNaturalWitnessLinkRegister, 0x2000,
            kOwner) == 1);
  lease = {};
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.BeginShutdown();
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find(
            "\"record\":\"frontend_readiness_witness_delivery\"") !=
        std::string::npos);
  CHECK(trace.find("\"producer_relation\":\"same_owner\"") !=
        std::string::npos);
  CHECK(trace.find("\"prebind_replayed\":1") != std::string::npos);
  CHECK(trace.find("\"witness_gate_valid\":true") != std::string::npos);
  CHECK(trace.find("8214B330") == std::string::npos);
  CHECK(trace.find("82731994") == std::string::npos);
  CHECK(trace.find("18496") == std::string::npos);
}

void TestFrontendWitnessShutdownCensorsPendingAndSealsAvailability() {
  using namespace thps8::frontend_readiness;
  constexpr std::uintptr_t kOwner = 0x4810;

  TitleStateHooks hooks({}, nullptr, nullptr, std::nullopt, nullptr, nullptr,
                        false, &ReadPause);
  CHECK(hooks.InstallLinkedOverride(&Original) == InstallStatus::Installed);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  auto lease = TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
  CHECK(lease);
  TitleStateHooks::ObserveLinkedFrontendWitness(lease, FrontendWitness(true),
                                                 kOwner);
  CHECK(hooks.FrontendWitnessSnapshotForTesting().counters.pending == 1);

  std::atomic<bool> shutdown_returned = false;
  std::thread shutdown([&] {
    hooks.BeginShutdown();
    shutdown_returned.store(true, std::memory_order_release);
  });
  // Observe the gate seal without a timing assumption. The witness lease spans
  // the natural retail call and observation, so shutdown cannot close ingress
  // until that entire producer scope releases.
  while (TitleStateHooks::AcquireLinkedFrontendWitnessProducer())
    std::this_thread::yield();
  CHECK(!shutdown_returned.load(std::memory_order_acquire));
  lease = {};
  shutdown.join();
  CHECK(shutdown_returned.load(std::memory_order_acquire));
  const auto terminal = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(terminal.terminal);
  CHECK(terminal.ingress_bound);
  CHECK(terminal.counters.accepted == 1);
  CHECK(terminal.counters.drained == 0);
  CHECK(terminal.counters.pending == 0);
  CHECK(terminal.counters.shutdown_censored == 1);
  CHECK(terminal.counters.losses == 1);
  CHECK(terminal.counters.retention_balance_valid);
  CHECK(!TitleStateHooks::AcquireLinkedFrontendWitnessProducer());

  // A default or moved-from lease cannot mutate frozen terminal accounting.
  TitleStateHooks::FrontendWitnessProducerLease unavailable;
  TitleStateHooks::ObserveLinkedFrontendWitness(unavailable,
                                                 FrontendWitness(false), 0);
  const auto repeated = hooks.FrontendWitnessSnapshotForTesting();
  CHECK(repeated.counters.submissions == terminal.counters.submissions);
  CHECK(repeated.counters.shutdown_censored ==
        terminal.counters.shutdown_censored);
}

} // namespace

void TestAllocatorReuseV63HappyFlowClosesWithExactReuse() {
  namespace tuple = thps8::viewport_registry_generation_tuple_v67;
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v63", "media-v63", "evidence-v63"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kProducer = 0x6363;
  constexpr std::uint32_t kOwner = 0x6300;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kProducer);

  auto lease = TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(lease);
  thps8::producer_allocator_capture_v63::ScopeSnapshot capture{
      .state = thps8::producer_allocator_capture_v63::State::Complete,
      .allocation = kOwner,
      .counters = {.calls = 5, .complete = 1, .foreign = 4}};
  TitleStateHooks::ObserveLinkedAllocatorReuseV63Producer(
      lease, capture, ViewportRegistryV59Observation(),
      {.node = 0x6200,
       .owner = kOwner,
       .descriptor_tuple = {0, 0x6310, 0x6314},
       .tuple_status = tuple::ProducerTupleStatus::Complete},
      kProducer);
  auto removal = CompleteViewportRegistryV59Removal(0x6200, kOwner);
  removal.descriptor_tuple = {0, 0x6310, 0x6314};
  removal.tuple_status = tuple::CollectorTupleStatus::Complete;
  removal.object_free_status = thps8::camera_collector::ObjectFreeStatus::Complete;
  removal.object_free_complete = true;
  const std::array removals{removal};
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      lease, removals, kProducer);
  TitleStateHooks::ObserveLinkedAllocatorReuseV63Collector(
      lease, removals, kProducer);
  TitleStateHooks::ObserveLinkedAllocatorReuseV63Producer(
      lease, capture, ViewportRegistryV59Observation(),
      {.node = 0x6201,
       .owner = kOwner,
       .descriptor_tuple = {0, 0x6310, 0x6414},
       .tuple_status = tuple::ProducerTupleStatus::Complete},
      kProducer);
  auto second_removal = CompleteViewportRegistryV59Removal(0x6201, kOwner);
  second_removal.descriptor_tuple = {0, 0x6310, 0x6414};
  second_removal.tuple_status = tuple::CollectorTupleStatus::Complete;
  second_removal.object_free_status =
      thps8::camera_collector::ObjectFreeStatus::Complete;
  second_removal.object_free_complete = true;
  const std::array second_removals{second_removal};
  TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
      lease, second_removals, kProducer);
  TitleStateHooks::ObserveLinkedAllocatorReuseV63Collector(
      lease, second_removals, kProducer);
  lease = {};
  hooks.BeginShutdown();

  const auto snapshot = hooks.AllocatorReuseV63SnapshotForTesting();
  CHECK(snapshot.bound);
  CHECK(snapshot.sidecar.closed);
  CHECK(snapshot.sidecar.free_observations == 2);
  CHECK(snapshot.sidecar.allocation_observations == 2);
  CHECK(snapshot.sidecar.reuse_correlations == 1);
  CHECK(snapshot.sidecar.outstanding_tombstones == 1);
  CHECK(snapshot.sidecar.frees_closed_fresh == 1);
  CHECK(snapshot.sidecar.frees_closed_reused == 1);
  CHECK(snapshot.sidecar.reuse_from_fresh == 1);
  CHECK(snapshot.sidecar.tombstones_from_reused == 1);
  CHECK(snapshot.sidecar.orphan_frees == 0);
  CHECK(snapshot.sidecar.equations);
  CHECK(!snapshot.sidecar.clean);
  CHECK(snapshot.sidecar.lineage_equations);
  CHECK(snapshot.sidecar.lineage_clean);
  CHECK(snapshot.bridge.producer_scopes == 2);
  CHECK(snapshot.bridge.producer_capture.calls == 10);
  CHECK(snapshot.bridge.producer_capture.complete == 2);
  CHECK(snapshot.bridge.producer_capture.foreign == 8);
  CHECK(snapshot.bridge.collector_candidates == 2);
  CHECK(snapshot.bridge.collector_complete == 2);
  CHECK(snapshot.bridge.collector_status[2] == 2);
  const auto membership = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  CHECK(membership.ingress.admitted == 2);
  CHECK(membership.ingress.first_use_admitted == 1);
  CHECK(membership.ingress.exact_pair_reuse_admitted == 0);
  CHECK(membership.ingress.allocator_owner_restart_admitted == 1);
  CHECK(membership.ingress.removed == 2);
  CHECK(membership.ingress.rejected_insertions == 0);
  CHECK(membership.ingress.rejected_removals == 0);
  CHECK(membership.ingress.equations);
  CHECK(membership.ingress.clean);
  CHECK(membership.generation_tuple_census.insertion_complete == 2);
  CHECK(membership.generation_tuple_census.insertion_zero_masks[1] == 2);
  CHECK(membership.generation_tuple_census.removal_complete == 2);
  CHECK(membership.generation_tuple_census.removal_equality_masks[7] == 2);
  CHECK(membership.generation_tuple_census.removal_zero_masks[1] == 2);
  CHECK(membership.generation_tuple_census
            .allocator_owner_restart_equality_masks[3] == 1);
  CHECK(membership.generation_tuple_census.closed);
  CHECK(membership.generation_tuple_census.equations);
  CHECK(membership.generation_tuple_census.clean);
  CHECK(!TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer());
  const auto trace = hooks.SerializeTrace();
  CHECK(trace.find("\"viewport_registry_v66_allocator_owner_restart_admitted\":1") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v66_allocator_owner_restart_policy_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"viewport_registry_v66_allocator_authority_bound_valid\":true") !=
        std::string::npos);
  CHECK(trace.find("\"allocator_reuse_v63_diagnostic_clean\":false") != std::string::npos);
  CHECK(trace.find("\"allocator_reuse_v63_evidence_clean\":false") != std::string::npos);
  CHECK(trace.find("\"allocator_lineage_v65_diagnostic_clean\":true") != std::string::npos);
  CHECK(trace.find("\"allocator_lineage_v65_evidence_clean\":false") != std::string::npos);
}

void TestV59SubmissionWithoutAllocatorScopeDoesNotInventV63Rejection() {
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(
      Ops(fixture), &CallPredicate, &fixture,
      thps8::hooks::trace::TraceIdentity{"build-v66-noscope", "media", "evidence"},
      nullptr, nullptr, true, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kProducer = 0x6660;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kProducer);
  auto lease = TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer();
  CHECK(lease);
  TitleStateHooks::ObserveLinkedAllocatorReuseV63Producer(
      lease, {}, ViewportRegistryV59Observation(),
      {.node = 0x6610, .owner = 0x6620}, kProducer, false);
  const auto membership = hooks.ViewportRegistryMembershipV59SnapshotForTesting();
  const auto allocator = hooks.AllocatorReuseV63SnapshotForTesting();
  CHECK(membership.ingress.admitted == 1);
  CHECK(membership.generation_tuple_census.insertion_incomplete == 1);
  CHECK(membership.generation_tuple_census.equations);
  CHECK(allocator.bridge.producer_scopes == 0);
  CHECK(allocator.bridge.producer_scope_rejected == 0);
  CHECK(allocator.sidecar.allocation_observations == 0);
  lease = {};
  hooks.BeginShutdown();
}

struct SettingsMenuFixture {
  thps::SettingsMenuView view{7, 1, 3, true, false};
  std::optional<thps8::display::ObservedOutput> observed_output;
  std::vector<std::string> output_labels;
  bool observed_output_throws = false;
  bool output_label_fails = false;
  std::size_t begins = 0;
  std::size_t toggles = 0;
  std::size_t window_cycles = 0;
  std::size_t monitor_cycles = 0;
  std::size_t fullscreen_cycles = 0;
  std::size_t output_fit_cycles = 0;
  std::size_t cancels = 0;
  std::size_t backs = 0;
  std::size_t resolves = 0;
  std::size_t restart_resolves = 0;
  std::size_t review_backs = 0;
  std::size_t apply_recoveries = 0;
  bool mutate_context = false;
  bool persistent_dirty = false;
  bool fail_apply = false;
  bool apply_requires_restart = false;
  std::optional<bool> retail_rumble = false;
  bool rumble_mismatch = false;
  bool rumble_call_throws = false;
  bool rumble_restore_target_throws = false;
  bool rumble_record_throws = false;
  bool rumble_record_rejects = false;
  bool rumble_record_omits_view = false;
  std::size_t rumble_calls = 0;
  std::size_t rumble_records = 0;
  std::optional<float> host_output_gain = 1.0f;
  bool output_gain_mismatch = false;
  bool output_gain_restore_target_throws = false;
  bool output_gain_record_throws = false;
  bool output_gain_record_rejects = false;
  bool output_gain_record_omits_view = false;
  std::size_t output_gain_calls = 0;
  std::size_t output_gain_records = 0;
  std::optional<bool> retail_subtitles = true;
  bool subtitles_in_network_game = false;
  bool subtitles_mismatch = false;
  std::size_t subtitles_calls = 0;
  std::size_t subtitles_records = 0;
  std::vector<thps8::hooks::SubtitlesCallKind> subtitles_call_kinds;
  std::optional<bool> retail_trick_string = true;
  bool trick_string_mismatch = false;
  bool trick_string_network_game = false;
  std::size_t trick_string_calls = 0;
  std::size_t trick_string_records = 0;
  std::vector<thps8::hooks::TrickStringCallKind> trick_string_call_kinds;
  std::optional<int> retail_brightness = 5;
  bool brightness_mismatch = false;
  thps8::hooks::BrightnessCallStatus brightness_status =
      thps8::hooks::BrightnessCallStatus::Verified;
  std::size_t brightness_calls = 0;
  std::size_t brightness_records = 0;
  std::vector<thps8::hooks::BrightnessCallKind> brightness_call_kinds;
  bool open_profiles_available = true;
  std::size_t open_profiles_availability_calls = 0;
  bool open_profiles_accept = true;
  std::size_t open_profiles_calls = 0;
  std::optional<std::uint32_t> fail_presentation;
  std::vector<std::uint32_t> presentations;
  std::vector<thps::DisplayOption> displays{{-1, "Game default"},
                                            {0, "Display 1"},
                                            {1, "Display 2"}};
  std::vector<thps::settings_transaction::DirtyNavigationChoice> choices;
};

thps::SettingsMenuActionResult RequestSettingsBack(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.backs;
  if (!fixture.view.dirty)
    return {true, std::nullopt, {}, thps::SettingsMenuActionStatus::Navigate};
  ++fixture.view.view_revision;
  fixture.view.phase = thps::SettingsMenuPhase::AwaitingBackChoice;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Prompt};
}

thps::SettingsMenuActionResult ResolveSettingsBack(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    thps::settings_transaction::DirtyNavigationChoice choice) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      fixture.view.phase != thps::SettingsMenuPhase::AwaitingBackChoice)
    return {};
  ++fixture.resolves;
  fixture.choices.push_back(choice);
  if (choice == thps::settings_transaction::DirtyNavigationChoice::ContinueEditing) {
    ++fixture.view.view_revision;
    fixture.view.phase = thps::SettingsMenuPhase::Editing;
    return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  }
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Apply &&
      fixture.fail_apply) {
    ++fixture.view.view_revision;
    fixture.view.phase = thps::SettingsMenuPhase::AwaitingApplyRecovery;
    fixture.view.apply_recovery = thps::ApplyRecoveryKind::SaveFailed;
    thps::settings_transaction::ApplyResult apply;
    apply.status = thps::settings_transaction::ApplyStatus::CommitFailed;
    return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Prompt,
            std::move(apply), std::nullopt,
            thps::ApplyRecoveryKind::SaveFailed};
  }
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Apply &&
      fixture.apply_requires_restart) {
    ++fixture.view.view_revision;
    fixture.view.dirty = false;
    fixture.view.restart_required = true;
    fixture.view.phase = thps::SettingsMenuPhase::AwaitingRestartChoice;
    return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Prompt};
  }
  return {true, std::nullopt, {}, thps::SettingsMenuActionStatus::Navigate};
}

thps::SettingsMenuActionResult ResolveSettingsRestart(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    thps::RestartChoice choice) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      fixture.view.phase != thps::SettingsMenuPhase::AwaitingRestartChoice)
    return {};
  ++fixture.restart_resolves;
  if (choice == thps::RestartChoice::Review) {
    ++fixture.view.view_revision;
    fixture.view.phase = thps::SettingsMenuPhase::ReviewingRestart;
    return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  }
  if (choice == thps::RestartChoice::Later)
    return {true, std::nullopt, {}, thps::SettingsMenuActionStatus::Navigate};
  ++fixture.view.view_revision;
  return {true, fixture.view,
          {{{}, "restart is unavailable; settings remain saved"}},
          thps::SettingsMenuActionStatus::RestartUnavailable};
}

thps::SettingsMenuActionResult ReviewSettingsRestartBack(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      fixture.view.phase != thps::SettingsMenuPhase::ReviewingRestart)
    return {};
  ++fixture.review_backs;
  ++fixture.view.view_revision;
  fixture.view.phase = thps::SettingsMenuPhase::AwaitingRestartChoice;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
}

thps::SettingsMenuActionResult ResolveSettingsApplyRecovery(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      fixture.view.phase != thps::SettingsMenuPhase::AwaitingApplyRecovery)
    return {};
  ++fixture.apply_recoveries;
  ++fixture.view.view_revision;
  fixture.view.phase = thps::SettingsMenuPhase::Editing;
  fixture.view.apply_recovery.reset();
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
}

std::optional<thps::SettingsMenuView> BeginSettingsMenu(void *opaque) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  ++fixture.begins;
  return fixture.view;
}

thps::SettingsMenuActionResult ToggleSettingsMenu(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision) {
    return {false, fixture.view, {}};
  }
  ++fixture.toggles;
  ++fixture.view.view_revision;
  fixture.view.performance_enabled = !fixture.view.performance_enabled;
  fixture.view.dirty = true;
  return {true, fixture.view, {}};
}

thps::SettingsMenuActionResult CycleSettingsWindowSize(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.window_cycles;
  ++fixture.view.view_revision;
  if (fixture.view.window_size)
    fixture.view.window_size.reset();
  else
    fixture.view.window_size = "720p";
  fixture.view.dirty = true;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult CycleSettingsMonitor(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.monitor_cycles;
  ++fixture.view.view_revision;
  if (fixture.view.monitor)
    fixture.view.monitor.reset();
  else
    fixture.view.monitor = 1;
  fixture.view.dirty = true;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult CycleSettingsFullscreen(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.fullscreen_cycles;
  ++fixture.view.view_revision;
  if (fixture.view.fullscreen)
    fixture.view.fullscreen.reset();
  else
    fixture.view.fullscreen = true;
  fixture.view.dirty = true;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult CycleSettingsOutputFit(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.output_fit_cycles;
  ++fixture.view.view_revision;
  fixture.view.output_fit = fixture.view.output_fit == "preserve_aspect"
                                ? "stretch"
                                : "preserve_aspect";
  fixture.view.dirty = true;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::vector<thps::DisplayOption> SettingsDisplayCatalog(void *opaque) {
  return static_cast<SettingsMenuFixture *>(opaque)->displays;
}

thps::SettingsMenuActionResult AttachSettingsRumble(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  fixture.view.rumble_baseline = observed;
  fixture.view.rumble_preview = observed;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult RecordSettingsRumble(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.rumble_record_throws)
    throw std::runtime_error("rumble record fault");
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  if (fixture.rumble_record_rejects)
    return {false, fixture.view, {}};
  ++fixture.rumble_records;
  fixture.view.rumble_preview = observed;
  fixture.view.dirty =
      fixture.persistent_dirty ||
      fixture.view.rumble_baseline != fixture.view.rumble_preview ||
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview;
  ++fixture.view.view_revision;
  if (fixture.rumble_record_omits_view)
    return {true, std::nullopt, {}, thps::SettingsMenuActionStatus::Updated};
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::optional<bool> SettingsRumbleRestoreTarget(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.rumble_restore_target_throws)
    throw std::runtime_error("rumble restore target fault");
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      !fixture.view.rumble_baseline || !fixture.view.rumble_preview ||
      fixture.view.rumble_baseline == fixture.view.rumble_preview)
    return std::nullopt;
  return fixture.view.rumble_baseline;
}

thps::SettingsMenuActionResult ResolveSettingsBackWithRumble(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    thps::settings_transaction::DirtyNavigationChoice choice,
    bool restore_confirmed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Discard &&
      fixture.view.rumble_baseline != fixture.view.rumble_preview &&
      !restore_confirmed)
    return {false, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  return ResolveSettingsBack(opaque, session_id, view_revision, choice);
}

bool CancelSettingsMenuWithRumble(void *opaque, bool restore_confirmed,
                                  bool session_terminating) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.view.rumble_baseline != fixture.view.rumble_preview &&
      !restore_confirmed && !session_terminating)
    return false;
  ++fixture.cancels;
  return true;
}

thps::SettingsMenuActionResult ResolveSettingsBackWithPreviews(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    thps::settings_transaction::DirtyNavigationChoice choice,
    bool rumble_restore_confirmed, bool output_gain_restore_confirmed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Discard &&
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview &&
      !output_gain_restore_confirmed)
    return {false, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  return ResolveSettingsBackWithRumble(
      opaque, session_id, view_revision, choice, rumble_restore_confirmed);
}

bool CancelSettingsMenuWithPreviews(void *opaque, bool rumble_confirmed,
                                    bool output_gain_confirmed,
                                    bool session_terminating) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.view.output_gain_baseline != fixture.view.output_gain_preview &&
      !output_gain_confirmed && !session_terminating)
    return false;
  return CancelSettingsMenuWithRumble(opaque, rumble_confirmed,
                                      session_terminating);
}

std::optional<bool> CallSettingsRumble(
    void *opaque, std::optional<bool> desired,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete())
    return std::nullopt;
  ++fixture.rumble_calls;
  if (fixture.mutate_context) {
    auto &context = *static_cast<PPCContext *>(frame.parent_context);
    context.r3.u64 = 1;
    context.r4.u64 = 2;
    context.lr = 3;
  }
  if (fixture.rumble_call_throws)
    throw std::runtime_error("rumble call fault");
  if (!fixture.retail_rumble)
    return std::nullopt;
  if (desired && !fixture.rumble_mismatch)
    fixture.retail_rumble = desired;
  return fixture.retail_rumble;
}

SettingsMenuFixture *controller_preferences_fixture = nullptr;
std::size_t controller_preferences_serializer_calls = 0;
std::size_t controller_preferences_load_calls = 0;
std::optional<bool> serialized_rumble;
std::uint64_t serializer_entry_r3 = 0;
std::uint64_t serializer_entry_r4 = 0;
std::uint32_t serializer_entry_lr = 0;
std::latch *controller_preferences_load_entered = nullptr;
std::latch *controller_preferences_load_release = nullptr;

void ObserveControllerPreferencesSerializer(PPCContext &context,
                                            std::uint8_t *) {
  ++controller_preferences_serializer_calls;
  if (controller_preferences_fixture)
    serialized_rumble = controller_preferences_fixture->retail_rumble;
  serializer_entry_r3 = context.r3.u64;
  serializer_entry_r4 = context.r4.u64;
  serializer_entry_lr = context.lr;
  context.r3.u64 = 0xABCDEFu;
}

void ThrowingControllerPreferencesSerializer(PPCContext &context,
                                              std::uint8_t *) {
  ++controller_preferences_serializer_calls;
  context.r3.u64 = 0x5A7Eu;
  throw std::runtime_error("controller preferences serializer fault");
}

void ApplyAuthoritativeControllerPreferencesLoad(PPCContext &context,
                                                 std::uint8_t *) {
  ++controller_preferences_load_calls;
  if (controller_preferences_fixture)
    controller_preferences_fixture->retail_rumble = true;
  context.r3.u64 = 0x123456u;
}

void ThrowingControllerPreferencesLoad(PPCContext &context, std::uint8_t *) {
  ++controller_preferences_load_calls;
  context.r3.u64 = 0xBADu;
  throw std::runtime_error("controller preferences load fault");
}

void BlockingControllerPreferencesLoad(PPCContext &context, std::uint8_t *) {
  ++controller_preferences_load_calls;
  if (controller_preferences_load_entered &&
      controller_preferences_load_release) {
    controller_preferences_load_entered->count_down();
    controller_preferences_load_release->wait();
  }
  context.r3.u64 = 0xB10Cu;
}

void ResetControllerPreferencesBoundaryFixture(SettingsMenuFixture *menu) {
  controller_preferences_fixture = menu;
  controller_preferences_serializer_calls = 0;
  controller_preferences_load_calls = 0;
  serialized_rumble.reset();
  serializer_entry_r3 = 0;
  serializer_entry_r4 = 0;
  serializer_entry_lr = 0;
}

thps::SettingsMenuActionResult AttachSettingsOutputGain(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    double observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  fixture.view.output_gain_baseline = observed;
  fixture.view.output_gain_preview = observed;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult RecordSettingsOutputGain(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    double observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.output_gain_record_throws)
    throw std::runtime_error("output gain record fault");
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  if (fixture.output_gain_record_rejects)
    return {false, fixture.view, {}};
  ++fixture.output_gain_records;
  fixture.view.output_gain_preview = observed;
  fixture.view.dirty =
      fixture.persistent_dirty ||
      fixture.view.rumble_baseline != fixture.view.rumble_preview ||
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview;
  ++fixture.view.view_revision;
  if (fixture.output_gain_record_omits_view)
    return {true, std::nullopt, {}, thps::SettingsMenuActionStatus::Updated};
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::optional<double> SettingsOutputGainRestoreTarget(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.output_gain_restore_target_throws)
    throw std::runtime_error("output gain restore target fault");
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      !fixture.view.output_gain_baseline || !fixture.view.output_gain_preview ||
      fixture.view.output_gain_baseline == fixture.view.output_gain_preview)
    return std::nullopt;
  return fixture.view.output_gain_baseline;
}

std::optional<float> CallSettingsOutputGain(
    void *opaque, std::optional<float> desired,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete())
    return std::nullopt;
  ++fixture.output_gain_calls;
  if (!fixture.host_output_gain)
    return std::nullopt;
  if (desired && !fixture.output_gain_mismatch)
    fixture.host_output_gain = desired;
  if (fixture.mutate_context) {
    auto &context = *static_cast<PPCContext *>(frame.parent_context);
    context.r3.u64 = 9;
    context.lr = 10;
  }
  return fixture.host_output_gain;
}

thps::SettingsMenuActionResult AttachSettingsSubtitles(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  fixture.view.subtitles_baseline = observed;
  fixture.view.subtitles_preview = observed;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult RecordSettingsSubtitles(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.subtitles_records;
  fixture.view.subtitles_preview = observed;
  fixture.view.dirty = fixture.persistent_dirty ||
      fixture.view.rumble_baseline != fixture.view.rumble_preview ||
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview ||
      fixture.view.subtitles_baseline != fixture.view.subtitles_preview ||
      fixture.view.trick_string_baseline != fixture.view.trick_string_preview;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::optional<bool> SettingsSubtitlesRestoreTarget(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      !fixture.view.subtitles_baseline || !fixture.view.subtitles_preview ||
      fixture.view.subtitles_baseline == fixture.view.subtitles_preview)
    return std::nullopt;
  return fixture.view.subtitles_baseline;
}

thps::SettingsMenuActionResult ResolveSettingsBackWithAllPreviews(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    thps::settings_transaction::DirtyNavigationChoice choice,
    bool rumble_confirmed, bool output_gain_confirmed,
    bool subtitles_confirmed, bool trick_string_confirmed,
    bool brightness_confirmed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Discard &&
      fixture.view.subtitles_baseline != fixture.view.subtitles_preview &&
      !subtitles_confirmed)
    return {false, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Discard &&
      fixture.view.trick_string_baseline !=
          fixture.view.trick_string_preview &&
      !trick_string_confirmed)
    return {false, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  if (choice == thps::settings_transaction::DirtyNavigationChoice::Discard &&
      (fixture.view.brightness_baseline != fixture.view.brightness_preview ||
       fixture.view.brightness_restore_required) &&
      !brightness_confirmed)
    return {false, fixture.view, {}, thps::SettingsMenuActionStatus::Stay};
  return ResolveSettingsBackWithPreviews(
      opaque, session_id, view_revision, choice, rumble_confirmed,
      output_gain_confirmed);
}

bool CancelSettingsMenuWithAllPreviews(
    void *opaque, bool rumble_confirmed, bool output_gain_confirmed,
    bool subtitles_confirmed, bool trick_string_confirmed,
    bool brightness_confirmed,
    bool session_terminating) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (fixture.view.subtitles_baseline != fixture.view.subtitles_preview &&
      !subtitles_confirmed && !session_terminating)
    return false;
  if (fixture.view.trick_string_baseline !=
          fixture.view.trick_string_preview &&
      !trick_string_confirmed && !session_terminating)
    return false;
  if ((fixture.view.brightness_baseline != fixture.view.brightness_preview ||
       fixture.view.brightness_restore_required) &&
      !brightness_confirmed && !session_terminating)
    return false;
  return CancelSettingsMenuWithPreviews(
      opaque, rumble_confirmed, output_gain_confirmed, session_terminating);
}

std::optional<bool> CallSettingsSubtitles(
    void *opaque, thps8::hooks::GuestSubtitlesRequest request,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete())
    return std::nullopt;
  ++fixture.subtitles_calls;
  fixture.subtitles_call_kinds.push_back(request.kind);
  if (request.kind != thps8::hooks::SubtitlesCallKind::RollbackExactBaseline &&
      fixture.subtitles_in_network_game)
    return std::nullopt;
  if (!fixture.retail_subtitles)
    return std::nullopt;
  if (request.desired && !fixture.subtitles_mismatch)
    fixture.retail_subtitles = request.desired;
  return fixture.retail_subtitles;
}

thps::SettingsMenuActionResult AttachSettingsTrickString(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  fixture.view.trick_string_baseline = observed;
  fixture.view.trick_string_preview = observed;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult RecordSettingsTrickString(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    bool observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  ++fixture.trick_string_records;
  fixture.view.trick_string_preview = observed;
  fixture.view.dirty = fixture.persistent_dirty ||
      fixture.view.rumble_baseline != fixture.view.rumble_preview ||
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview ||
      fixture.view.subtitles_baseline != fixture.view.subtitles_preview ||
      fixture.view.trick_string_baseline != fixture.view.trick_string_preview;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::optional<bool> SettingsTrickStringRestoreTarget(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      !fixture.view.trick_string_baseline ||
      !fixture.view.trick_string_preview ||
      fixture.view.trick_string_baseline == fixture.view.trick_string_preview)
    return std::nullopt;
  return fixture.view.trick_string_baseline;
}

std::optional<bool> CallSettingsTrickString(
    void *opaque, thps8::hooks::GuestTrickStringRequest request,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete())
    return std::nullopt;
  const bool valid =
      (request.kind == thps8::hooks::TrickStringCallKind::Read &&
       !request.desired && !request.exact_baseline) ||
      (request.kind == thps8::hooks::TrickStringCallKind::UserWrite &&
       request.desired && !request.exact_baseline) ||
      (request.kind ==
           thps8::hooks::TrickStringCallKind::RollbackExactBaseline &&
       request.desired && request.exact_baseline &&
       request.desired == request.exact_baseline);
  if (!valid)
    return std::nullopt;
  ++fixture.trick_string_calls;
  fixture.trick_string_call_kinds.push_back(request.kind);
  if (!fixture.retail_trick_string)
    return std::nullopt;
  if (request.desired && !fixture.trick_string_mismatch)
    fixture.retail_trick_string = request.desired;
  return fixture.retail_trick_string;
}

thps::SettingsMenuActionResult AttachSettingsBrightness(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    int observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision || observed < 0 ||
      observed > 10)
    return {};
  fixture.view.brightness_baseline = observed;
  fixture.view.brightness_preview = observed;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult RecordSettingsBrightness(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    int observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision || observed < 0 ||
      observed > 10)
    return {};
  ++fixture.brightness_records;
  fixture.view.brightness_preview = observed;
  if (fixture.view.brightness_baseline == observed)
    fixture.view.brightness_restore_required = false;
  fixture.view.dirty = fixture.persistent_dirty ||
      fixture.view.rumble_baseline != fixture.view.rumble_preview ||
      fixture.view.output_gain_baseline != fixture.view.output_gain_preview ||
      fixture.view.subtitles_baseline != fixture.view.subtitles_preview ||
      fixture.view.trick_string_baseline != fixture.view.trick_string_preview ||
      fixture.view.brightness_baseline != fixture.view.brightness_preview;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

thps::SettingsMenuActionResult MarkSettingsBrightnessRestoreRequired(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision,
    std::optional<int> observed) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision)
    return {};
  if (observed)
    fixture.view.brightness_preview = observed;
  fixture.view.brightness_restore_required = true;
  fixture.view.dirty = true;
  ++fixture.view.view_revision;
  return {true, fixture.view, {}, thps::SettingsMenuActionStatus::Updated};
}

std::optional<int> SettingsBrightnessRestoreTarget(
    void *opaque, std::uint64_t session_id, std::uint64_t view_revision) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (session_id != fixture.view.session_id ||
      view_revision != fixture.view.view_revision ||
      !fixture.view.brightness_baseline || !fixture.view.brightness_preview ||
      (fixture.view.brightness_baseline == fixture.view.brightness_preview &&
       !fixture.view.brightness_restore_required))
    return std::nullopt;
  return fixture.view.brightness_baseline;
}

thps8::hooks::GuestBrightnessResult CallSettingsBrightness(
    void *opaque, thps8::hooks::GuestBrightnessRequest request,
    const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete() || !thps8::hooks::IsValidBrightnessRequest(request))
    return {};
  ++fixture.brightness_calls;
  fixture.brightness_call_kinds.push_back(request.kind);
  if (!fixture.retail_brightness)
    return {};
  if (request.desired && !fixture.brightness_mismatch)
    fixture.retail_brightness = request.desired;
  return {fixture.brightness_status, fixture.retail_brightness};
}

bool CancelSettingsMenu(void *opaque) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  ++fixture.cancels;
  return true;
}

bool SettingsOpenProfilesAvailable(void *opaque) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  ++fixture.open_profiles_availability_calls;
  return fixture.open_profiles_available;
}

bool OpenSettingsProfiles(void *opaque) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  ++fixture.open_profiles_calls;
  return fixture.open_profiles_accept;
}

bool PresentSettingsMenu(void *opaque, std::uint32_t script,
                         const thps8::guest::GuestExecutionFrame &frame) {
  auto &fixture = *static_cast<SettingsMenuFixture *>(opaque);
  if (!frame.Complete())
    return false;
  fixture.presentations.push_back(script);
  if (fixture.fail_presentation == script)
    return false;
  if (fixture.mutate_context) {
    auto &context = *static_cast<PPCContext *>(frame.parent_context);
    context.r3.u64 = 0xAAAAAAAAAAAAAAAAull;
    context.r4.u64 = 0xBBBBBBBBBBBBBBBBull;
    context.lr = 0xCCCCCCCCu;
  }
  return true;
}

void TestSettingsUiTreeIdentityGenerationAndInputContext() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2058;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto initial = hooks.CurrentSnapshot();
  CHECK(initial);
  const auto ui_index =
      static_cast<std::size_t>(thps8::state::StateDomain::UiTree);
  const auto history_generation = initial->history_generation;
  CHECK(!initial->domains[ui_index].identity);

  // Lifecycle identity is independent of the optional injected row. The
  // stock tree remains observable before seed registration enables extension.
  hooks.ObservePauseOptionsCreateForTesting(
      kOwner + 1, kOwner + 1, context, base);
  CHECK(!hooks.CurrentSnapshot()->domains[ui_index].identity);
  hooks.ObservePauseOptionsCreateForTesting(
      kOwner, kOwner, context, base);
  auto snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].identity->value ==
            thps8::input::kPauseOptionsState);
  CHECK(hooks.SettingsMenuSnapshotForTesting().pause_options_create_calls == 0);
  const auto pre_extension_generation =
      snapshot->domains[ui_index].generation;
  hooks.ObservePauseOptionsDestroyForTesting(
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(!snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].generation ==
            pre_extension_generation + 1);
  CHECK(hooks.SettingsMenuSnapshotForTesting().pause_options_destroy_calls ==
        0);

  hooks.SetPauseOptionsExtensionEnabledForTesting(true);
  hooks.ObservePauseOptionsCreateForTesting(
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].identity->value ==
            thps8::input::kPauseOptionsState);
  const auto pause_generation = snapshot->domains[ui_index].generation;
  hooks.ObservePauseOptionsCreateForTesting(
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].generation == pause_generation + 1);

  const auto begins_before_about = menu.begins;
  const auto presentations_before_about = menu.presentations.size();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAboutMenuCreateScript,
      kOwner + 1, kOwner + 1, context, base);
  CHECK(hooks.CurrentSnapshot()->domains[ui_index].generation ==
        pause_generation + 1);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAboutMenuCreateScript,
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].identity->value ==
            thps8::input::kAboutMenuState);
  CHECK(snapshot->domains[ui_index].generation == pause_generation + 2);
  CHECK(menu.begins == begins_before_about &&
        menu.presentations.size() == presentations_before_about);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAboutMenuCreateScript,
      kOwner, kOwner, context, base, true);
  CHECK(hooks.CurrentSnapshot()->domains[ui_index].generation ==
        pause_generation + 2);

  hooks.ObservePauseOptionsDestroyForTesting(
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].identity->value ==
            thps8::input::kAboutMenuState);
  CHECK(snapshot->domains[ui_index].generation == pause_generation + 2);
  const auto about_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kAboutMenuDestroyScript, kOwner);
  CHECK(about_destroy);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, about_destroy);
  snapshot = hooks.CurrentSnapshot();
  CHECK(!snapshot->domains[ui_index].identity);
  CHECK(snapshot->domains[ui_index].generation == pause_generation + 3);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].identity->value ==
            thps8::input::kSettingsMenuState);
  const auto first_settings_generation =
      snapshot->domains[ui_index].generation;
  CHECK(first_settings_generation == pause_generation + 4);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->domains[ui_index].generation ==
        first_settings_generation + 1);
  CHECK(snapshot->history_generation == history_generation);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(hooks.CurrentSnapshot()->domains[ui_index].generation ==
        first_settings_generation + 2);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::input::kPadBackEvent, thps8::input::kSettingsAnchor,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 0);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::input::kPadRightEvent, thps8::input::kPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 1);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAboutMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(hooks.CurrentSnapshot()->domains[ui_index].generation ==
        first_settings_generation + 3);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::input::kPadLeftEvent, thps8::input::kPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 1);
  CHECK(hooks.CurrentSnapshot()->history_generation == history_generation);
  hooks.BeginShutdown();
}

void TestAuthoredUiTreeDestroyOwnsOnlyItsPublishedIdentity() {
  static_assert(!std::is_aggregate_v<
                thps8::hooks::UiTreeDestroyAdmissionToken>);
  static_assert(!std::is_default_constructible_v<
                thps8::hooks::UiTreeDestroyAdmissionToken>);
  for (const auto& lifecycle : thps8::input::kTrackedUiTreeStates) {
    const bool authored =
        lifecycle.state_qbkey != thps8::input::kPauseOptionsState;
    CHECK(thps8::hooks::IsAuthoredSettingsStateDestroyScript(
              lifecycle.destroy_script_qbkey) == authored);
    CHECK(thps8::hooks::IsAuthoredSettingsStateLifecycleScript(
              lifecycle.destroy_script_qbkey) == authored);
    CHECK(thps8::hooks::IsAuthoredSettingsStateLifecycleScript(
              lifecycle.create_script_qbkey) == authored);
  }
  CHECK(!thps8::hooks::IsAuthoredSettingsStateLifecycleScript(0xDEADBEEFu));
  CHECK(!thps8::hooks::IsAuthoredSettingsStateLifecycleScript(
      thps8::hooks::kSettingsMenuTogglePerformanceScript));

  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2059;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.r4.u64 = 0x5555666677778888ull;
  context.lr = 0x99AABBCCu;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  const auto ui_index =
      static_cast<std::size_t>(thps8::state::StateDomain::UiTree);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  // The destroy enters at generation N. Retail re-enters the same Settings
  // create before the outer destroy returns, advancing to N+1; the N token
  // must not erase that successor instance.
  const auto reentrant_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kSettingsMenuDestroyScript, kOwner);
  CHECK(reentrant_destroy);
  const auto before_recreate = hooks.CurrentSnapshot();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, reentrant_destroy);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        before_recreate->snapshot_generation);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  const auto after_recreate = hooks.CurrentSnapshot();
  CHECK(after_recreate->domains[ui_index].generation ==
        before_recreate->domains[ui_index].generation + 1);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, reentrant_destroy);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation ==
        after_recreate->snapshot_generation);
  const auto before_destroy = hooks.CurrentSnapshot();
  CHECK(before_destroy->domains[ui_index].identity &&
        before_destroy->domains[ui_index].identity->value ==
            thps8::input::kSettingsMenuState);
  const auto begins_before_destroy = menu.begins;
  const auto presentations_before_destroy = menu.presentations.size();
  const auto ordinary_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kSettingsMenuDestroyScript, kOwner);
  CHECK(ordinary_destroy);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, ordinary_destroy);
  auto snapshot = hooks.CurrentSnapshot();
  CHECK(!snapshot->domains[ui_index].identity);
  CHECK(snapshot->domains[ui_index].generation ==
        before_destroy->domains[ui_index].generation + 1);
  for (std::size_t domain = 0; domain < thps8::state::kStateDomainCount;
       ++domain) {
    if (domain != ui_index) {
      CHECK(snapshot->domains[domain].generation ==
            before_destroy->domains[domain].generation);
    }
  }
  CHECK(snapshot->history_generation == before_destroy->history_generation);
  const auto menu_after_destroy = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu_after_destroy.view &&
        menu_after_destroy.view->session_id == menu.view.session_id &&
        menu_after_destroy.view->view_revision == menu.view.view_revision);
  CHECK(menu.begins == begins_before_destroy &&
        menu.presentations.size() == presentations_before_destroy &&
        menu.toggles == 0 && menu.backs == 0 && menu.cancels == 0);
  CHECK(context.r3.u64 == 0x1111222233334444ull &&
        context.r4.u64 == 0x5555666677778888ull &&
        context.lr == 0x99AABBCCu);

  const auto cleared_generation = snapshot->snapshot_generation;
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, ordinary_destroy);
  CHECK(hooks.CurrentSnapshot()->snapshot_generation == cleared_generation);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::input::kPadBackEvent, thps8::input::kSettingsAnchor,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 0);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::input::kPadBackEvent, thps8::input::kSettingsAnchor,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 1);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base);
  const auto delayed_graphics_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kGraphicsMenuDestroyScript, kOwner);
  CHECK(delayed_graphics_destroy);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAudioMenuCreateScript,
      kOwner, kOwner, context, base);
  const auto audio = hooks.CurrentSnapshot();
  CHECK(audio->domains[ui_index].identity &&
        audio->domains[ui_index].identity->value ==
            thps8::input::kAudioMenuState);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kGraphicsMenuDestroyScript,
      kOwner, kOwner, context, base, false, false,
      delayed_graphics_destroy);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->snapshot_generation == audio->snapshot_generation &&
        snapshot->domains[ui_index].identity ==
            audio->domains[ui_index].identity);
  const auto audio_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kAudioMenuDestroyScript, kOwner);
  CHECK(audio_destroy);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAudioMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, audio_destroy);
  snapshot = hooks.CurrentSnapshot();
  CHECK(!snapshot->domains[ui_index].identity &&
        snapshot->domains[ui_index].generation ==
            audio->domains[ui_index].generation + 1);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuCreateScript,
      kOwner, kOwner, context, base);
  const auto about = hooks.CurrentSnapshot();
  const auto about_begins = menu.begins;
  const auto about_presentations = menu.presentations.size();
  const auto about_destroy_token = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kAboutMenuDestroyScript, kOwner);
  CHECK(about_destroy_token);
  const auto assert_about_unchanged = [&]() {
    const auto current = hooks.CurrentSnapshot();
    CHECK(current->snapshot_generation == about->snapshot_generation);
    CHECK(current->domains[ui_index].identity ==
          about->domains[ui_index].identity);
  };
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner + 1, kOwner + 1, context, base, false, false,
      about_destroy_token);
  assert_about_unchanged();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      0, 0, context, base, false, false, about_destroy_token);
  assert_about_unchanged();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner + 1, context, base, false, false,
      about_destroy_token);
  assert_about_unchanged();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner, context, nullptr, false, false, about_destroy_token);
  assert_about_unchanged();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner, context, base, true, false, about_destroy_token);
  assert_about_unchanged();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kAboutMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, about_destroy_token);
  CHECK(!hooks.CurrentSnapshot()->domains[ui_index].identity);
  CHECK(menu.begins == about_begins &&
        menu.presentations.size() == about_presentations);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kDisplayMenuCreateScript,
      kOwner, kOwner, context, base);
  const auto shutdown_destroy = hooks.CaptureUiTreeDestroyForTesting(
      thps8::input::kDisplayMenuDestroyScript, kOwner);
  CHECK(shutdown_destroy);
  hooks.BeginShutdown();
  const auto shutdown = hooks.CurrentSnapshot();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::input::kDisplayMenuDestroyScript,
      kOwner, kOwner, context, base, false, false, shutdown_destroy);
  snapshot = hooks.CurrentSnapshot();
  CHECK(snapshot->snapshot_generation == shutdown->snapshot_generation &&
        snapshot->domains[ui_index].identity ==
            shutdown->domains[ui_index].identity &&
        snapshot->domains[ui_index].generation ==
            shutdown->domains[ui_index].generation);
}

void TestSettingsMenuBridgeIsOwnerBoundRetainedAndCanceled() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr,
       &ResolveSettingsApplyRecovery},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2060;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, 0x9999, 0x9999, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  CHECK(menu.presentations.empty());
  CHECK(hooks.SettingsMenuSnapshotForTesting().presentation_calls == 0);
  CHECK(hooks.SettingsMenuSnapshotForTesting().display_presentation_calls == 0);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x1C471FECu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base, false);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x1C471FECu, kOwner, kOwner, context, base, true);

  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.begins == 3);
  CHECK(menu.toggles == 1);
  CHECK(menu.presentations ==
        std::vector<std::uint32_t>({0x4E6A4945u}));
  CHECK(snapshot.begin_calls == 3);
  CHECK(snapshot.toggle_calls == 1);
  CHECK(snapshot.toggle_accepts == 1);
  CHECK(snapshot.presentation_calls == 1);
  CHECK(snapshot.owner_rejections == 1);
  CHECK(snapshot.recursive_rejections == 1);
  CHECK(snapshot.view && snapshot.view->session_id == 7 &&
        snapshot.view->view_revision == 2 && snapshot.view->dirty &&
        !snapshot.view->performance_enabled);

  hooks.CancelSettingsMenu();
  CHECK(menu.cancels == 1);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);
  hooks.BeginShutdown();
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  CHECK(menu.begins == 3);
  CHECK(menu.toggles == 1); // one draft edit; this bridge has no commit path.
}

void TestSettingsMenuEventBridgeRequiresExactEventAndTarget() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr,
      true, &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2070;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  CHECK(menu.presentations.empty());
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base);
  context.r3.u64 = 0x1111111122222222ull;
  context.r4.u64 = 0x3333333344444444ull;
  context.lr = 0x55555555u;
  menu.mutate_context = true;

  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kSettingsMenuPerformanceRow ^ 1u,
      kOwner, kOwner, context, base);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadLeftEvent ^ 1u,
      thps8::hooks::kSettingsMenuPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 0);

  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kSettingsMenuPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(context.r3.u64 == 0x1111111122222222ull);
  CHECK(context.r4.u64 == 0x3333333344444444ull);
  CHECK(context.lr == 0x55555555u);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kSettingsMenuPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 2);
  CHECK(menu.presentations ==
        std::vector<std::uint32_t>({0x601199B6u, 0x4E6A4945u,
                                    0x601199B6u}));

  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kSettingsMenuPerformanceRow,
      0x9999, 0x9999, context, base);
  CHECK(menu.toggles == 2);
  CHECK(hooks.SettingsMenuSnapshotForTesting().owner_rejections == 1);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuAnchor,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 1);
  CHECK(hooks.SettingsMenuSnapshotForTesting().prompt_calls == 1);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuDialogVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(menu.resolves == 1);
  CHECK(menu.choices.back() ==
        thps::settings_transaction::DirtyNavigationChoice::ContinueEditing);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(hooks.SettingsMenuSnapshotForTesting().propagated_back_suppressions == 1);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kSettingsMenuDiscardButton,
      kOwner, kOwner, context, base);
  CHECK(menu.resolves == 2);
  CHECK(menu.choices.back() ==
        thps::settings_transaction::DirtyNavigationChoice::Discard);

  hooks.BeginShutdown();
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kSettingsMenuPerformanceRow,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 2);
  CHECK(hooks.SettingsMenuSnapshotForTesting().owner_rejections == 1);
}

void TestSettingsMenuBackRoutesExactGuestScriptsAndRetainsFailures() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr,
       &ResolveSettingsApplyRecovery},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2080;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  CHECK(menu.presentations.back() == 0xBE3D0F35u);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);

  menu.view = {8, 1, 4, true, true};
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  CHECK(menu.presentations.back() == 0xDA00181Cu);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x99621A2Fu, kOwner, kOwner, context, base);
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->phase == thps::SettingsMenuPhase::Editing);
  CHECK(snapshot.stay_calls == 1);

  // Closing the retail dialog propagates one Back into the Settings menu.
  // The bridge consumes that same-input event before admitting a later Back.
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  CHECK(hooks.SettingsMenuSnapshotForTesting().propagated_back_suppressions == 1);

  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  menu.fail_apply = true;
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->dirty &&
        snapshot.view->phase ==
            thps::SettingsMenuPhase::AwaitingApplyRecovery);
  CHECK(menu.presentations.back() ==
        thps8::hooks::kSaveFailedDialogScript);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kRevisionConflictContinueButton,
      kOwner, kOwner, context, base);
  CHECK(menu.apply_recoveries == 0);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kSaveFailedContinueButton,
      kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->dirty &&
        snapshot.view->phase == thps::SettingsMenuPhase::Editing);
  CHECK(menu.apply_recoveries == 1);
  CHECK(snapshot.stay_calls == 2);

  // Choosing CONTINUE EDITING with A must not consume the player's next
  // intentional Settings Back.
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->phase ==
        thps::SettingsMenuPhase::AwaitingBackChoice);
  CHECK(snapshot.propagated_back_suppressions == 1);

  // Fail once more, then model the dialog's pad Back. Only this input arms a
  // one-shot suppression for the Back propagated into the underlying page.
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  TitleStateHooks::ObserveLinkedSettingsMenuEventBeforeRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuDialogVerticalMenu, kOwner);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kApplyRecoveryContinueScript,
      kOwner, kOwner, context, base);
  TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuDialogVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(menu.apply_recoveries == 2);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  CHECK(hooks.SettingsMenuSnapshotForTesting().propagated_back_suppressions ==
        2);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  menu.fail_apply = false;
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.presentations.back() == 0xBE3D0F35u);

  menu.view = {9, 1, 5, false, true};
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(!snapshot.view);
  CHECK(snapshot.prompt_calls == 7);
  CHECK(snapshot.navigate_calls == 3);
  CHECK(snapshot.guest_route_calls == 10);
  CHECK(menu.presentations.back() == 0xBE3D0F35u);

  const auto resolves = menu.resolves;
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xDA00181Cu, kOwner, kOwner, context, base, true);
  CHECK(menu.resolves == resolves);
  CHECK(hooks.SettingsMenuSnapshotForTesting().recursive_rejections == 1);
  hooks.BeginShutdown();
}

void TestSettingsMenuGuestRouteFailuresRecoverUsableView() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2081;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  menu.view = {10, 1, 6, true, true};
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  menu.fail_presentation = 0xDA00181Cu;
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->dirty &&
        snapshot.view->phase == thps::SettingsMenuPhase::Editing);
  CHECK(snapshot.guest_route_failures == 1);
  CHECK(snapshot.route_recoveries == 1);
  CHECK(menu.choices.back() ==
        thps::settings_transaction::DirtyNavigationChoice::ContinueEditing);

  // A failed exit has already closed the prior session. Recovery begins a
  // fresh authority-backed view, represented by this fixture's next view.
  menu.view = {11, 1, 7, false, false};
  menu.fail_presentation.reset();
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  menu.fail_presentation = 0xBE3D0F35u;
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->session_id == 11 &&
        snapshot.view->phase == thps::SettingsMenuPhase::Editing);
  CHECK(snapshot.guest_route_failures == 2);
  CHECK(snapshot.route_recoveries == 2);
  CHECK(snapshot.route_recovery_failures == 0);
  hooks.BeginShutdown();
}

void TestSettingsMenuRestartFlowRoutesExactAuthoredScripts() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  menu.view = {12, 1, 8, true, true};
  menu.view.effective_performance_enabled = false;
  menu.apply_requires_restart = true;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, &ResolveSettingsRestart,
       &ReviewSettingsRestartBack},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2082;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->phase ==
                              thps::SettingsMenuPhase::AwaitingRestartChoice);
  CHECK(menu.presentations.back() == 0x3069A540u);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kRestartReviewButton,
      kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->phase ==
                              thps::SettingsMenuPhase::ReviewingRestart);
  CHECK(menu.presentations.back() == 0x9E043FBDu);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuDialogVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(menu.review_backs == 1);
  CHECK(hooks.SettingsMenuSnapshotForTesting().view->phase ==
        thps::SettingsMenuPhase::AwaitingRestartChoice);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kRestartNowButton,
      kOwner, kOwner, context, base);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->phase ==
                              thps::SettingsMenuPhase::AwaitingRestartChoice);
  CHECK(menu.restart_resolves == 2);
  CHECK(menu.presentations.back() == 0x07333EB3u);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kSettingsMenuDiscardButton,
      kOwner, kOwner, context, base);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.presentations.back() == 0xBE3D0F35u);
  hooks.BeginShutdown();
}

void TestSettingsMenuRestartPromptFailureFallsBackToLater() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  menu.view = {13, 1, 9, false, true};
  menu.view.effective_performance_enabled = true;
  menu.apply_requires_restart = true;
  menu.fail_presentation = 0x3069A540u;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, &ResolveSettingsRestart,
       &ReviewSettingsRestartBack},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2083;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x70492CA4u, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(!snapshot.view);
  CHECK(snapshot.guest_route_failures == 1);
  CHECK(snapshot.route_recoveries == 1);
  CHECK(menu.restart_resolves == 1);
  CHECK(menu.presentations ==
        std::vector<std::uint32_t>({0xDA00181Cu, 0x3069A540u,
                                    0xBE3D0F35u}));
  hooks.BeginShutdown();
}

void TestSettingsDisplayUsesObservedOutputWithoutChangingRequests() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  menu.view.window_size = "1080p";
  menu.view.effective_window_size = "720p";
  menu.view.display_startup_effective_known = true;
  menu.observed_output = thps8::display::ObservedOutput{71, {1001, 777}};
  SettingsMenuCallbacks callbacks{
      &menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
      &ResolveSettingsBack, &CancelSettingsMenu};
  callbacks.read_observed_output = [](void* opaque)
      -> std::optional<thps8::display::ObservedOutput> {
    const auto& fixture = *static_cast<SettingsMenuFixture*>(opaque);
    if (fixture.observed_output_throws) throw 1;
    return fixture.observed_output;
  };
  callbacks.present_observed_output = [](
      void* opaque, std::string_view label,
      const thps8::guest::GuestExecutionFrame& frame) {
    auto& fixture = *static_cast<SettingsMenuFixture*>(opaque);
    CHECK(frame.Complete());
    fixture.output_labels.emplace_back(label);
    auto* context = static_cast<PPCContext*>(frame.parent_context);
    context->r3.u64 = 0;
    return !fixture.output_label_fails;
  };
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      callbacks, &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2184;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  context.r3.u64 = 12345;
  const auto present = [&] {
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kDisplayMenuCreateScript,
        kOwner, kOwner, context, base);
  };
  present();
  CHECK(context.r3.u64 == 12345);
  CHECK(menu.output_labels.back() == "OUTPUT CHECK: 1001 X 777");
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.observed_output && snapshot.observed_output->generation == 71);
  CHECK(snapshot.view->window_size == "1080p");
  CHECK(snapshot.view->effective_window_size == "720p");
  CHECK(!snapshot.view->dirty);
  CHECK(std::find(menu.presentations.begin(), menu.presentations.end(),
                  0x04A785EBu) == menu.presentations.end());

  menu.observed_output = thps8::display::ObservedOutput{72, {1280, 800}};
  present();
  CHECK(menu.output_labels.back() == "OUTPUT CHECK: 1280 X 800");
  CHECK(snapshot.observed_output->extent.width == 1001);
  menu.observed_output.reset();
  present();
  CHECK(menu.output_labels.back() == "OUTPUT CHECK: UNAVAILABLE");
  CHECK(!hooks.SettingsMenuSnapshotForTesting().observed_output);
  menu.observed_output = thps8::display::ObservedOutput{73, {0, 800}};
  present();
  CHECK(menu.output_labels.back() == "OUTPUT CHECK: UNAVAILABLE");
  menu.observed_output_throws = true;
  present();
  CHECK(menu.output_labels.back() == "OUTPUT CHECK: UNAVAILABLE");
  menu.output_label_fails = true;
  present();
  CHECK(hooks.SettingsMenuSnapshotForTesting().display_presentation_failures == 1);
  const auto count = menu.output_labels.size();
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuCreateScript,
      kOwner + 1, kOwner + 1, context, base);
  CHECK(menu.output_labels.size() == count);
  hooks.BeginShutdown();
}

void TestSettingsDisplayBridgeRetainsDraftAndPresentsTruthfully() {
  CHECK(thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kDisplayMenuWindowSizeRow));
  CHECK(thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuMonitorRow));
  CHECK(thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuModeRow));
  CHECK(thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kDisplayMenuOutputFitRow));
  CHECK(!thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kDisplayMenuWindowSizeRow));
  CHECK(!thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kSettingsMenuPerformanceRow));
  CHECK(!thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuCurrentRunSizeRow));
  CHECK(!thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kDisplayMenuCurrentRunMonitorRow));
  CHECK(!thps8::hooks::IsDisplayMenuCycleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuCurrentRunModeRow));
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  menu.view.window_size = "1080p";
  menu.view.monitor = 1;
  menu.view.fullscreen = false;
  SettingsMenuCallbacks callbacks{
      &menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
      &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr, nullptr,
      &CycleSettingsWindowSize, &CycleSettingsMonitor,
      &CycleSettingsFullscreen, &SettingsDisplayCatalog};
  callbacks.cycle_output_fit = &CycleSettingsOutputFit;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      callbacks,
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2084;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      0x2CCA664Cu, kOwner, kOwner, context, base);
  context.r3.u64 = 0x1111111122222222ull;
  context.r4.u64 = 0x3333333344444444ull;
  context.lr = 0x55555555u;
  menu.mutate_context = true;
  hooks.ObserveSettingsMenuScriptForTesting(
      0xF560B7DDu, kOwner, kOwner, context, base);
  CHECK(context.r3.u64 == 0x1111111122222222ull);
  CHECK(context.r4.u64 == 0x3333333344444444ull);
  CHECK(context.lr == 0x55555555u);
  CHECK(menu.begins == 2);
  CHECK(menu.presentations == std::vector<std::uint32_t>(
      {0xC2B573FAu, 0xB15C8FF8u, 0xFF5CD26Eu, 0x10CD4077u,
       0x75D338D9u, 0x95052F50u, 0xD059F87Du, 0xCEDBFFFBu,
       thps8::hooks::kDisplayMenuTrickStringUnavailableScript,
       thps8::hooks::kDisplayMenuSubtitlesUnavailableScript,
       thps8::hooks::kDisplayMenuBrightnessUnavailableScript}));
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.view && snapshot.view->session_id == 7 &&
        snapshot.view->view_revision == 1);
  CHECK(snapshot.display_presentation_calls == 8);
  CHECK(snapshot.display_presentation_successes == 8);
  CHECK(snapshot.display_presentation_failures == 0);
  CHECK(snapshot.subtitles_presentations == 1 &&
        snapshot.subtitles_failures == 0);
  CHECK(snapshot.trick_string_presentations == 1 &&
        snapshot.trick_string_failures == 0);

  // Retail child-state Back must not become root RequestBack/commit/cancel.
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kDisplayMenuVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 0);
  CHECK(hooks.SettingsMenuSnapshotForTesting().view.has_value());
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuCurrentRunMonitorRow,
      kOwner, kOwner, context, base);
  CHECK(menu.window_cycles == 0 && menu.monitor_cycles == 0 &&
        menu.fullscreen_cycles == 0);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuWindowSizeRow,
      kOwner, kOwner, context, base);
  CHECK(menu.window_cycles == 1);
  CHECK(menu.view.view_revision == 2);
  CHECK(menu.presentations.size() == 22);
  CHECK(menu.presentations[11] == 0x6688FE58u);

  menu.view.display_startup_effective_known = true;
  menu.view.effective_window_size.reset();
  menu.view.effective_monitor.reset();
  menu.view.effective_fullscreen.reset();
  hooks.ObserveSettingsMenuScriptForTesting(
      0xF560B7DDu, kOwner, kOwner, context, base);
  CHECK(std::vector<std::uint32_t>(menu.presentations.end() - 7,
                                  menu.presentations.end() - 4) ==
        std::vector<std::uint32_t>(
            {0x3BAB9FC1u, 0xDB7D8848u, 0x9E215F65u}));

  menu.view.effective_window_size = "1280x800";
  menu.view.effective_monitor = 0;
  menu.view.effective_fullscreen = true;
  hooks.ObserveSettingsMenuScriptForTesting(
      0xF560B7DDu, kOwner, kOwner, context, base);
  CHECK(std::vector<std::uint32_t>(menu.presentations.end() - 7,
                                  menu.presentations.end() - 4) ==
        std::vector<std::uint32_t>(
            {0x0F0818C2u, 0x7A0932A2u, 0xEA8A46B2u}));

  menu.view.effective_window_size = "unsupported";
  menu.view.effective_monitor = 7;
  menu.view.effective_fullscreen = false;
  hooks.ObserveSettingsMenuScriptForTesting(
      0xF560B7DDu, kOwner, kOwner, context, base);
  CHECK(std::vector<std::uint32_t>(menu.presentations.end() - 7,
                                  menu.presentations.end() - 4) ==
        std::vector<std::uint32_t>(
            {0xEE5484D6u, 0x10044873u, 0x1AB09812u}));

  const auto cycle_count = menu.window_cycles;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuWindowSizeRow ^ 1u,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x6008670Eu, kOwner, kOwner, context, base, true);
  CHECK(menu.window_cycles == cycle_count);
  CHECK(hooks.SettingsMenuSnapshotForTesting().recursive_rejections == 1);

  menu.view.monitor = 7;
  menu.fail_presentation = 0xFF5CD26Eu;
  hooks.ObserveSettingsMenuScriptForTesting(
      0xF560B7DDu, kOwner, kOwner, context, base);
  CHECK(menu.presentations[menu.presentations.size() - 10] == 0x4D2729EAu);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.display_presentation_calls == 48);
  CHECK(snapshot.display_presentation_successes == 47);
  CHECK(snapshot.display_presentation_failures == 1);
  CHECK(snapshot.subtitles_presentations == 6 &&
        snapshot.subtitles_failures == 0);
  CHECK(snapshot.trick_string_presentations == 6 &&
        snapshot.trick_string_failures == 0);
  CHECK(snapshot.view && snapshot.view->monitor == 7);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xA036290Cu, kOwner, kOwner, context, base);
  CHECK(menu.output_fit_cycles == 1 && menu.view.output_fit == "stretch");
  hooks.ObserveSettingsMenuScriptForTesting(
      0xA036290Du, kOwner, kOwner, context, base);
  CHECK(menu.output_fit_cycles == 1);
  hooks.BeginShutdown();
}

void TestSettingsGraphicsBridgeRetainsSharedPerformanceDraft() {
  CHECK(thps8::hooks::kGraphicsMenuState == 0x856B8AF3u);
  CHECK(thps8::hooks::kGraphicsMenuCreateScript == 0xB12B94DAu);
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu},
      &PresentSettingsMenu, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2085;
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(menu.begins == 1);
  CHECK(menu.presentations == std::vector<std::uint32_t>(
      {thps8::hooks::kSettingsMenuPerformanceOnScript}));

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuTogglePerformanceScript,
      kOwner, kOwner, context, base);
  CHECK(menu.toggles == 1);
  CHECK(menu.view.view_revision == 2 && menu.view.dirty &&
        !menu.view.performance_enabled);

  // Re-entering the Graphics child must reuse the authority's shared draft,
  // not create a child-local transaction or restore the durable value.
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base);
  auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.begins == 2);
  CHECK(menu.presentations == std::vector<std::uint32_t>(
      {thps8::hooks::kSettingsMenuPerformanceOnScript,
       thps8::hooks::kSettingsMenuPerformanceOffScript,
       thps8::hooks::kSettingsMenuPerformanceOffScript}));
  CHECK(snapshot.view && snapshot.view->session_id == 7 &&
        snapshot.view->view_revision == 2 && snapshot.view->dirty &&
        !snapshot.view->performance_enabled);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      0x9999, 0x9999, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kGraphicsMenuCreateScript,
      kOwner, kOwner, context, base, true);
  snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(menu.begins == 2);
  CHECK(snapshot.begin_calls == 2);
  CHECK(snapshot.toggle_calls == 1 && snapshot.toggle_accepts == 1);
  CHECK(snapshot.presentation_calls == 3);
  CHECK(snapshot.owner_rejections == 1);
  CHECK(snapshot.recursive_rejections == 1);
  hooks.BeginShutdown();
}

void TestSettingsControlsRumbleUsesVerifiedLogicalSlotZeroPreview() {
  CHECK(thps8::hooks::IsControlsMenuRumbleInput(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kControlsMenuRumbleRow));
  CHECK(thps8::hooks::IsControlsMenuRumbleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kControlsMenuRumbleRow));
  CHECK(!thps8::hooks::IsControlsMenuRumbleInput(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kControlsMenuRumbleRow));
  CHECK(!thps8::hooks::IsControlsMenuRumbleInput(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kControlsMenuRumbleRow ^ 1u));
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr, nullptr,
       &CycleSettingsWindowSize, &CycleSettingsMonitor,
       &CycleSettingsFullscreen, &SettingsDisplayCatalog,
       &AttachSettingsRumble, &RecordSettingsRumble,
       &SettingsRumbleRestoreTarget, &ResolveSettingsBackWithRumble,
       &CancelSettingsMenuWithRumble},
      &PresentSettingsMenu, &menu, &CallSettingsRumble, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2086;
  PPCContext context{};
  context.r3.u64 = 0x1111111122222222ull;
  context.r4.u64 = 0x3333333344444444ull;
  context.lr = 0x55555555u;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  menu.mutate_context = true;

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kControlsMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(menu.rumble_calls == 1);
  CHECK(menu.view.rumble_baseline == false && menu.view.rumble_preview == false);
  CHECK(menu.presentations.back() == 0x6D1B98FCu);
  CHECK(context.r3.u64 == 0x1111111122222222ull);
  CHECK(context.r4.u64 == 0x3333333344444444ull);
  CHECK(context.lr == 0x55555555u);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kControlsMenuRumbleRow ^ 1u,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kControlsMenuToggleRumbleScript,
      kOwner, kOwner, context, base, true);
  CHECK(menu.rumble_calls == 1);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kControlsMenuRumbleRow,
      kOwner, kOwner, context, base);
  CHECK(menu.rumble_calls == 2 && menu.rumble_records == 1);
  CHECK(menu.retail_rumble == true && menu.view.rumble_preview == true);
  CHECK(menu.presentations.back() == 0xC8A79F41u);

  menu.rumble_mismatch = true;
  const auto revision = menu.view.view_revision;
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kControlsMenuToggleRumbleScript,
      kOwner, kOwner, context, base);
  CHECK(menu.rumble_records == 1 && menu.view.view_revision == revision);
  CHECK(menu.presentations.back() == 0x4F21EC44u);

  // Child Back remains retail navigation and cannot resolve the root draft.
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kControlsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  CHECK(menu.backs == 0 && hooks.SettingsMenuSnapshotForTesting().view);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  CHECK(menu.retail_rumble == true);
  CHECK(hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.presentations.back() == 0x4F21EC44u);

  menu.rumble_mismatch = false;
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  CHECK(menu.retail_rumble == false);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.rumble_reads == 1);
  CHECK(snapshot.rumble_writes == 4);
  CHECK(snapshot.rumble_verified_writes == 2);
  CHECK(snapshot.rumble_failures == 2);
  CHECK(snapshot.rumble_presentations == 4);
  hooks.BeginShutdown();
}

void TestCommittedRumbleIntentBridgesApplyToStockSaveOnly() {
  constexpr std::uintptr_t kOwner = 0x2087;
  const auto callbacks = [](SettingsMenuFixture *menu) {
    return thps8::hooks::SettingsMenuCallbacks{
        menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
        &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr, nullptr,
        &CycleSettingsWindowSize, &CycleSettingsMonitor,
        &CycleSettingsFullscreen, &SettingsDisplayCatalog,
        &AttachSettingsRumble, &RecordSettingsRumble,
        &SettingsRumbleRestoreTarget, &ResolveSettingsBackWithRumble,
        &CancelSettingsMenuWithRumble};
  };
  const auto prepare_dirty_rumble = [=](TitleStateHooks &hooks,
                                        PPCContext &context,
                                        std::uint8_t *base) {
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kControlsMenuCreateScript,
        kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuEventForTesting(
        thps8::hooks::kSettingsMenuPadRightEvent,
        thps8::hooks::kControlsMenuRumbleRow,
        kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuCreateScript,
        kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuEventForTesting(
        thps8::hooks::kSettingsMenuPadBackEvent,
        thps8::hooks::kSettingsMenuVerticalMenu,
        kOwner, kOwner, context, base);
  };

  // A successful Apply publishes the verified preview. Even if stock Options
  // subsequently restores its profile value, the serializer receives the
  // committed title value before its one and only retail invocation.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    CHECK(menu.retail_rumble == false);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u,
        kOwner, kOwner, context, base);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    menu.retail_rumble = true;
    menu.mutate_context = true;
    const auto rumble_calls_before_save = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    context.r3.u64 = 0x1111111122222222ull;
    context.r4.u64 = 0x3333333344444444ull;
    context.lr = 0x55555555u;
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_save + 1);
    CHECK(menu.retail_rumble == false && serialized_rumble == false);
    CHECK(controller_preferences_serializer_calls == 1);
    CHECK(serializer_entry_r3 == 0x1111111122222222ull);
    CHECK(serializer_entry_r4 == 0x3333333344444444ull);
    CHECK(serializer_entry_lr == 0x55555555u);
    CHECK(context.r3.u64 == 0xABCDEFu);
    auto bridge = hooks.SettingsMenuSnapshotForTesting();
    CHECK(bridge.rumble_save_reassert_attempts == 1);
    CHECK(bridge.rumble_save_reassert_verified == 1);
    CHECK(bridge.rumble_save_reassert_failures == 0);
    CHECK(bridge.rumble_save_reassert_status ==
          thps8::hooks::RumbleSaveReassertStatus::Verified);

    // Unavailable readback, mismatched readback, and a throwing adapter all
    // fail open to one retail serializer call, restore its input context, and
    // retain the committed intent so a later save can retry it.
    menu.retail_rumble.reset();
    auto rumble_calls_before_failure = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    context.r3.u64 = 0x101u;
    context.r4.u64 = 0x202u;
    context.lr = 0x303u;
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_failure + 1);
    CHECK(controller_preferences_serializer_calls == 1);
    CHECK(serializer_entry_r3 == 0x101u && serializer_entry_r4 == 0x202u &&
          serializer_entry_lr == 0x303u);
    CHECK(!serialized_rumble);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);
    bridge = hooks.SettingsMenuSnapshotForTesting();
    CHECK(bridge.rumble_save_reassert_attempts == 2);
    CHECK(bridge.rumble_save_reassert_failures == 1);
    CHECK(bridge.rumble_save_reassert_status ==
          thps8::hooks::RumbleSaveReassertStatus::Unavailable);

    menu.retail_rumble = true;
    menu.rumble_mismatch = true;
    rumble_calls_before_failure = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    context.r3.u64 = 0x404u;
    context.r4.u64 = 0x505u;
    context.lr = 0x606u;
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_failure + 1);
    CHECK(controller_preferences_serializer_calls == 1);
    CHECK(serializer_entry_r3 == 0x404u && serializer_entry_r4 == 0x505u &&
          serializer_entry_lr == 0x606u);
    CHECK(serialized_rumble == true);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);
    bridge = hooks.SettingsMenuSnapshotForTesting();
    CHECK(bridge.rumble_save_reassert_attempts == 3);
    CHECK(bridge.rumble_save_reassert_failures == 2);
    CHECK(bridge.rumble_save_reassert_status ==
          thps8::hooks::RumbleSaveReassertStatus::Mismatch);

    menu.rumble_mismatch = false;
    menu.rumble_call_throws = true;
    rumble_calls_before_failure = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    context.r3.u64 = 0x707u;
    context.r4.u64 = 0x808u;
    context.lr = 0x909u;
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_failure + 1);
    CHECK(controller_preferences_serializer_calls == 1);
    CHECK(serializer_entry_r3 == 0x707u && serializer_entry_r4 == 0x808u &&
          serializer_entry_lr == 0x909u);
    CHECK(serialized_rumble == true);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);
    bridge = hooks.SettingsMenuSnapshotForTesting();
    CHECK(bridge.rumble_save_reassert_attempts == 4);
    CHECK(bridge.rumble_save_reassert_verified == 1);
    CHECK(bridge.rumble_save_reassert_failures == 3);
    CHECK(bridge.rumble_save_reassert_status ==
          thps8::hooks::RumbleSaveReassertStatus::Fault);
    hooks.BeginShutdown();
  }

  // Discard restores the preview through the existing path and never creates
  // a committed intent for the later stock serializer.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0xD6958A37u,
        kOwner, kOwner, context, base);
    CHECK(!hooks.CommittedRumbleIntentForTesting());
    CHECK(menu.retail_rumble == true);
    const auto rumble_calls_before_save = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_save);
    CHECK(serialized_rumble == true);
    CHECK(controller_preferences_serializer_calls == 1);
    hooks.BeginShutdown();
  }

  // An accepted recovery prompt is still a failed Apply and cannot publish
  // its preview into the stock save path.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    menu.fail_apply = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u,
        kOwner, kOwner, context, base);
    CHECK(!hooks.CommittedRumbleIntentForTesting());
    menu.retail_rumble = true;
    const auto rumble_calls_before_save = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_save);
    CHECK(serialized_rumble == true);
    CHECK(controller_preferences_serializer_calls == 1);
    hooks.BeginShutdown();
  }

  // Loads before a successful save may replace the live retail value but must
  // not retire an un-serialized title-menu intent. A verified serializer and
  // normal retail return mark that exact generation serialized; only a later
  // normal authoritative load retires it.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u,
        kOwner, kOwner, context, base);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    // A faulting pre-save load propagates and leaves the intent intact.
    ResetControllerPreferencesBoundaryFixture(&menu);
    bool load_threw = false;
    try {
      TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
          &ThrowingControllerPreferencesLoad, context, base);
    } catch (const std::runtime_error &) {
      load_threw = true;
    }
    CHECK(load_threw && controller_preferences_load_calls == 1);
    CHECK(context.r3.u64 == 0xBADu);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    // A normal pre-save load is equally unable to retire the intent.
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
        &ApplyAuthoritativeControllerPreferencesLoad, context, base);
    CHECK(controller_preferences_load_calls == 1);
    CHECK(context.r3.u64 == 0x123456u);
    CHECK(menu.retail_rumble == true);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    // The following save reasserts and serializes the committed value.
    const auto rumble_calls_before_save = menu.rumble_calls;
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_save + 1);
    CHECK(menu.retail_rumble == false && serialized_rumble == false);
    CHECK(controller_preferences_serializer_calls == 1);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    // A throwing post-save load still cannot retire the serialized generation.
    ResetControllerPreferencesBoundaryFixture(&menu);
    load_threw = false;
    try {
      TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
          &ThrowingControllerPreferencesLoad, context, base);
    } catch (const std::runtime_error &) {
      load_threw = true;
    }
    CHECK(load_threw && controller_preferences_load_calls == 1);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    // A later normal authoritative load may now retire that same generation.
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
        &ApplyAuthoritativeControllerPreferencesLoad, context, base);
    CHECK(controller_preferences_load_calls == 1);
    CHECK(!hooks.CommittedRumbleIntentForTesting());
    const auto rumble_calls_after_retirement = menu.rumble_calls;
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(menu.rumble_calls == rumble_calls_after_retirement);
    CHECK(serialized_rumble == true);
    CHECK(controller_preferences_serializer_calls == 1);
    hooks.BeginShutdown();
  }

  // A throwing retail serializer cannot mark the verified reassertion as
  // serialized. Its exception propagates, and a subsequent authoritative load
  // still cannot retire the pending intent.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u, kOwner, kOwner, context, base);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    menu.retail_rumble = true;
    ResetControllerPreferencesBoundaryFixture(&menu);
    bool serializer_threw = false;
    try {
      TitleStateHooks::RunLinkedControllerPreferencesSerializer(
          &ThrowingControllerPreferencesSerializer, context, base);
    } catch (const std::runtime_error &) {
      serializer_threw = true;
    }
    CHECK(serializer_threw && controller_preferences_serializer_calls == 1);
    CHECK(context.r3.u64 == 0x5A7Eu);
    CHECK(menu.retail_rumble == false);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);

    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
        &ApplyAuthoritativeControllerPreferencesLoad, context, base);
    CHECK(controller_preferences_load_calls == 1);
    CHECK(hooks.CommittedRumbleIntentForTesting() == false);
    hooks.BeginShutdown();
  }

  // If another successful Apply publishes a newer generation while a load of
  // the previously serialized generation is in flight, post-load cleanup must
  // preserve the newer, un-serialized intent.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.retail_rumble = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    PPCContext context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(hooks, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u, kOwner, kOwner, context, base);
    ResetControllerPreferencesBoundaryFixture(&menu);
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, context, base);
    CHECK(serialized_rumble == false);

    menu.view = thps::SettingsMenuView{8, 1, 3, true, false};
    menu.retail_rumble = false;
    std::latch load_entered{1};
    std::latch load_release{1};
    controller_preferences_load_entered = &load_entered;
    controller_preferences_load_release = &load_release;
    ResetControllerPreferencesBoundaryFixture(&menu);
    PPCContext load_context{};
    std::thread load_thread([&] {
      TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
          &BlockingControllerPreferencesLoad, load_context, base);
    });
    load_entered.wait();
    PPCContext concurrent_apply_context{};
    prepare_dirty_rumble(hooks, concurrent_apply_context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x20095D99u,
        kOwner, kOwner, concurrent_apply_context, base);
    CHECK(hooks.CommittedRumbleIntentForTesting() == true);
    load_release.count_down();
    load_thread.join();
    controller_preferences_load_entered = nullptr;
    controller_preferences_load_release = nullptr;
    CHECK(controller_preferences_load_calls == 1);
    CHECK(load_context.r3.u64 == 0xB10Cu);
    CHECK(hooks.CommittedRumbleIntentForTesting() == true);
    hooks.BeginShutdown();
  }

  // Pinning the owner lease before retail prevents a load that began under an
  // old owner from returning later and clearing a replacement owner's Apply.
  {
    Fixture old_function_fixture{&Original, &Predicate};
    SettingsMenuFixture old_menu;
    old_menu.retail_rumble = true;
    auto old_hooks = std::make_unique<TitleStateHooks>(
        Ops(old_function_fixture), &CallPredicate, &old_function_fixture,
        std::nullopt, nullptr, nullptr, true, &ReadPause, nullptr, nullptr,
        nullptr, nullptr, nullptr, nullptr, nullptr,
        thps8::hooks::LevelLaunchTraceCallbacks{},
        thps8::hooks::LevelLaunchFollowupTraceCallbacks{},
        thps8::hooks::LevelLaunchCoreTraceCallbacks{}, nullptr, nullptr,
        callbacks(&old_menu), &PresentSettingsMenu, &old_menu,
        &CallSettingsRumble, &old_menu);
    CHECK(old_hooks->Install() == InstallStatus::Installed);
    PPCContext old_context{};
    std::uint8_t base[1]{};
    prepare_dirty_rumble(*old_hooks, old_context, base);
    old_hooks->ObserveSettingsMenuScriptForTesting(
        0x20095D99u, kOwner, kOwner, old_context, base);
    CHECK(old_hooks->CommittedRumbleIntentForTesting() == false);
    ResetControllerPreferencesBoundaryFixture(&old_menu);
    TitleStateHooks::RunLinkedControllerPreferencesSerializer(
        &ObserveControllerPreferencesSerializer, old_context, base);
    CHECK(serialized_rumble == false);

    std::latch load_entered{1};
    std::latch load_release{1};
    std::latch replacement_started{1};
    controller_preferences_load_entered = &load_entered;
    controller_preferences_load_release = &load_release;
    ResetControllerPreferencesBoundaryFixture(&old_menu);
    PPCContext load_context{};
    std::thread load_thread([&] {
      TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
          &BlockingControllerPreferencesLoad, load_context, base);
    });
    load_entered.wait();

    Fixture replacement_function_fixture{&Original, &Predicate};
    SettingsMenuFixture replacement_menu;
    replacement_menu.retail_rumble = false;
    std::unique_ptr<TitleStateHooks> replacement_hooks;
    std::atomic<bool> replacement_completed{false};
    std::thread replacement_thread([&] {
      replacement_started.count_down();
      old_hooks->BeginShutdown();
      old_hooks.reset();
      replacement_hooks = std::make_unique<TitleStateHooks>(
          Ops(replacement_function_fixture), &CallPredicate,
          &replacement_function_fixture, std::nullopt, nullptr, nullptr, true,
          &ReadPause, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
          nullptr, thps8::hooks::LevelLaunchTraceCallbacks{},
          thps8::hooks::LevelLaunchFollowupTraceCallbacks{},
          thps8::hooks::LevelLaunchCoreTraceCallbacks{}, nullptr, nullptr,
          callbacks(&replacement_menu), &PresentSettingsMenu,
          &replacement_menu, &CallSettingsRumble, &replacement_menu);
      CHECK(replacement_hooks->Install() == InstallStatus::Installed);
      PPCContext replacement_context{};
      prepare_dirty_rumble(*replacement_hooks, replacement_context, base);
      replacement_hooks->ObserveSettingsMenuScriptForTesting(
          0x20095D99u, kOwner, kOwner, replacement_context, base);
      replacement_completed.store(true, std::memory_order_release);
    });
    replacement_started.wait();
    while (old_hooks->RunProducerForTesting(nullptr, nullptr))
      std::this_thread::yield();
    CHECK(!replacement_completed.load(std::memory_order_acquire));
    load_release.count_down();
    load_thread.join();
    replacement_thread.join();
    controller_preferences_load_entered = nullptr;
    controller_preferences_load_release = nullptr;
    CHECK(replacement_completed.load(std::memory_order_acquire));
    CHECK(replacement_hooks->CommittedRumbleIntentForTesting() == true);
    replacement_hooks->BeginShutdown();
  }
  controller_preferences_fixture = nullptr;
}

void TestSettingsAudioOutputGainUsesVerifiedCurrentRunPreview() {
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kSettingsMenuCreateScript));
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kAboutMenuCreateScript));
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kDisplayMenuCreateScript));
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kGraphicsMenuCreateScript));
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kAudioMenuCreateScript));
  CHECK(thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kControlsMenuCreateScript));
  CHECK(!thps8::hooks::IsAuthoredSettingsStateCreateScript(
      thps8::hooks::kAudioMenuDecrementOutputGainScript));
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  menu.host_output_gain = 0.75f;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
      {&menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
       &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr, nullptr,
       &CycleSettingsWindowSize, &CycleSettingsMonitor,
       &CycleSettingsFullscreen, &SettingsDisplayCatalog,
       &AttachSettingsRumble, &RecordSettingsRumble,
       &SettingsRumbleRestoreTarget, &ResolveSettingsBackWithRumble,
       &CancelSettingsMenuWithRumble, &AttachSettingsOutputGain,
       &RecordSettingsOutputGain, &SettingsOutputGainRestoreTarget,
       &ResolveSettingsBackWithPreviews, &CancelSettingsMenuWithPreviews},
      &PresentSettingsMenu, &menu, &CallSettingsRumble, &menu,
      &CallSettingsOutputGain, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2200;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.lr = 0x55667788u;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);
  menu.mutate_context = true;

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAudioMenuCreateScript, kOwner, kOwner, context, base);
  CHECK(menu.output_gain_calls == 1);
  CHECK(menu.view.output_gain_baseline == 0.75 &&
        menu.view.output_gain_preview == 0.75);
  CHECK(menu.presentations.back() == 0x8B919EF3u);
  CHECK(context.r3.u64 == 0x1111222233334444ull &&
        context.lr == 0x55667788u);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadChooseEvent,
      thps8::hooks::kAudioMenuOutputVolumeRow,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kAudioMenuIncrementOutputGainScript,
      kOwner, kOwner, context, base);
  CHECK(menu.output_gain_calls == 1);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kAudioMenuOutputVolumeRow,
      kOwner, kOwner, context, base);
  CHECK(menu.output_gain_calls == 2 && menu.output_gain_records == 1);
  CHECK(menu.host_output_gain == 0.5f &&
        menu.view.output_gain_preview == 0.5);
  CHECK(menu.presentations.back() == 0xAB52E575u);

  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kAudioMenuOutputVolumeRow,
      kOwner, kOwner, context, base);
  CHECK(menu.host_output_gain == 1.0f && menu.output_gain_records == 2);
  CHECK(menu.presentations.back() == 0x01144F26u);

  menu.output_gain_mismatch = true;
  const auto revision = menu.view.view_revision;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kAudioMenuOutputVolumeRow,
      kOwner, kOwner, context, base);
  CHECK(menu.output_gain_records == 2 && menu.view.view_revision == revision);
  CHECK(menu.presentations.back() == 0x8486AB13u);

  menu.output_gain_mismatch = false;
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  CHECK(menu.host_output_gain == 0.75f);
  CHECK(!hooks.SettingsMenuSnapshotForTesting().view);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.output_gain_reads == 1);
  CHECK(snapshot.output_gain_writes == 4);
  CHECK(snapshot.output_gain_verified_writes == 3);
  CHECK(snapshot.output_gain_failures == 1);
  hooks.BeginShutdown();
}

void TestCurrentRunRestoreRecoveryIsPerDomain() {
  constexpr std::uintptr_t kOwner = 0x2210;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.lr = 0x55667788u;
  std::uint8_t base[1]{};
  const auto callbacks = [](SettingsMenuFixture *menu) {
    return thps8::hooks::SettingsMenuCallbacks{
        menu, &BeginSettingsMenu, &ToggleSettingsMenu, &RequestSettingsBack,
        &ResolveSettingsBack, &CancelSettingsMenu, nullptr, nullptr, nullptr,
        &CycleSettingsWindowSize, &CycleSettingsMonitor,
        &CycleSettingsFullscreen, &SettingsDisplayCatalog,
        &AttachSettingsRumble, &RecordSettingsRumble,
        &SettingsRumbleRestoreTarget, &ResolveSettingsBackWithRumble,
        &CancelSettingsMenuWithRumble, &AttachSettingsOutputGain,
        &RecordSettingsOutputGain, &SettingsOutputGainRestoreTarget,
        &ResolveSettingsBackWithPreviews, &CancelSettingsMenuWithPreviews};
  };
  const auto make_dirty = [](SettingsMenuFixture *menu) {
    menu->view.dirty = true;
    menu->view.rumble_baseline = false;
    menu->view.rumble_preview = true;
    menu->retail_rumble = true;
    menu->view.output_gain_baseline = 0.25;
    menu->view.output_gain_preview = 0.75;
    menu->host_output_gain = 0.75f;
  };

  // Explicit Discard restores rumble successfully but cannot verify output
  // gain. Only the failed Audio domain is relabelled, and Continue Editing
  // remains available from the retained dirty prompt.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    make_dirty(&menu);
    menu.output_gain_restore_target_throws = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu, &CallSettingsOutputGain, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuCreateScript,
        kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuEventForTesting(
        thps8::hooks::kSettingsMenuPadBackEvent,
        thps8::hooks::kSettingsMenuVerticalMenu,
        kOwner, kOwner, context, base);
    const auto before_discard = menu.presentations.size();
    hooks.ObserveSettingsMenuScriptForTesting(
        0xD6958A37u, kOwner, kOwner, context, base);
    CHECK(menu.presentations.size() == before_discard + 1);
    CHECK(menu.presentations.back() ==
          thps8::hooks::kAudioMenuOutputGainUnavailableScript);
    CHECK(std::find(menu.presentations.begin() + before_discard,
                    menu.presentations.end(),
                    thps8::hooks::kControlsMenuRumbleUnavailableScript) ==
          menu.presentations.end());
    auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(snapshot.view && snapshot.view->phase ==
          thps::SettingsMenuPhase::AwaitingBackChoice);
    CHECK(snapshot.view->dirty &&
          snapshot.view->rumble_baseline == snapshot.view->rumble_preview &&
          snapshot.view->output_gain_baseline !=
              snapshot.view->output_gain_preview);
    CHECK(snapshot.rumble_writes == 1 &&
          snapshot.rumble_verified_writes == 1 &&
          snapshot.rumble_failures == 0 &&
          snapshot.rumble_presentations == 0);
    CHECK(snapshot.output_gain_writes == 0 &&
          snapshot.output_gain_verified_writes == 0 &&
          snapshot.output_gain_failures == 1 &&
          snapshot.output_gain_presentations == 1);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x99621A2Fu, kOwner, kOwner, context, base);
    snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(snapshot.view && snapshot.view->phase ==
          thps::SettingsMenuPhase::Editing);
    const auto rumble_calls_before_retry = menu.rumble_calls;
    menu.output_gain_restore_target_throws = false;
    // Continue Editing closes a modal with Back propagation suppressed once.
    hooks.ObserveSettingsMenuScriptForTesting(
        0x70492CA4u, kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0x70492CA4u, kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        0xD6958A37u, kOwner, kOwner, context, base);
    CHECK(menu.rumble_calls == rumble_calls_before_retry);
    CHECK(menu.host_output_gain == 0.25f);
    snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(!snapshot.view);
    CHECK(snapshot.rumble_writes == 1 &&
          snapshot.rumble_verified_writes == 1);
    CHECK(snapshot.output_gain_writes == 1 &&
          snapshot.output_gain_verified_writes == 1 &&
          snapshot.output_gain_failures == 1 &&
          snapshot.output_gain_presentations == 1);
    hooks.BeginShutdown();
  }

  const auto exercise_reconciliation_fault =
      [&](int mode, const char *label) {
        Fixture function_fixture{&Original, &Predicate};
        SettingsMenuFixture menu;
        make_dirty(&menu);
        if (mode == 0) {
          menu.rumble_record_throws = true;
          menu.output_gain_mismatch = true;
        } else if (mode == 1) {
          menu.rumble_mismatch = true;
          menu.output_gain_record_rejects = true;
        } else {
          menu.rumble_record_omits_view = true;
          menu.output_gain_restore_target_throws = true;
        }
        TitleStateHooks hooks(
            Ops(function_fixture), &CallPredicate, &function_fixture,
            std::nullopt, nullptr, nullptr, true, &ReadPause, nullptr,
            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, {}, {}, {},
            nullptr, nullptr, callbacks(&menu), &PresentSettingsMenu, &menu,
            &CallSettingsRumble, &menu, &CallSettingsOutputGain, &menu);
        CHECK(hooks.Install() == InstallStatus::Installed);
        hooks.OnFrameBoundaryForTesting(context, base, kOwner);
        hooks.ObserveSettingsMenuScriptForTesting(
            thps8::hooks::kSettingsMenuCreateScript,
            kOwner, kOwner, context, base);
        hooks.ObserveSettingsMenuEventForTesting(
            thps8::hooks::kSettingsMenuPadBackEvent,
            thps8::hooks::kSettingsMenuVerticalMenu,
            kOwner, kOwner, context, base);
        const auto before = menu.presentations.size();
        hooks.ObserveSettingsMenuScriptForTesting(
            0xD6958A37u, kOwner, kOwner, context, base);
        const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
        Check(snapshot.view && menu.presentations.size() == before + 2 &&
                  menu.presentations[before] ==
                      thps8::hooks::kControlsMenuRumbleUnavailableScript &&
                  menu.presentations[before + 1] ==
                      thps8::hooks::kAudioMenuOutputGainUnavailableScript,
              label);
        if (mode == 0) {
          CHECK(snapshot.rumble_verified_writes == 1 &&
                snapshot.rumble_failures == 0 &&
                snapshot.rumble_reconciliation_failures == 1);
          CHECK(snapshot.output_gain_verified_writes == 0 &&
                snapshot.output_gain_failures == 1 &&
                snapshot.output_gain_reconciliation_failures == 0);
        } else if (mode == 1) {
          CHECK(snapshot.rumble_verified_writes == 0 &&
                snapshot.rumble_failures == 1 &&
                snapshot.rumble_reconciliation_failures == 0);
          CHECK(snapshot.output_gain_verified_writes == 1 &&
                snapshot.output_gain_failures == 0 &&
                snapshot.output_gain_reconciliation_failures == 1);
        } else {
          CHECK(snapshot.rumble_verified_writes == 1 &&
                snapshot.rumble_failures == 0 &&
                snapshot.rumble_reconciliation_failures == 1);
          CHECK(snapshot.output_gain_writes == 0 &&
                snapshot.output_gain_failures == 1 &&
                snapshot.output_gain_reconciliation_failures == 0);
        }
        hooks.BeginShutdown();
      };
  exercise_reconciliation_fault(
      0, "throwing reconciliation plus another physical failure stays open");
  exercise_reconciliation_fault(
      1, "rejected reconciliation plus another physical failure stays open");
  exercise_reconciliation_fault(
      2, "accepted reconciliation without a view stays fail closed");

  // Parent teardown uses the same classification. Here output gain restores
  // and the rumble target provider faults. The destroyed UI is not relabelled;
  // the failed domain remains dirty and counted for a later recovery attempt.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    make_dirty(&menu);
    menu.rumble_restore_target_throws = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu, &CallSettingsOutputGain, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.SetPauseOptionsExtensionEnabledForTesting(true);
    hooks.ObservePauseOptionsCreateForTesting(
        kOwner, kOwner, context, base);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuCreateScript,
        kOwner, kOwner, context, base);
    const auto before_destroy = menu.presentations.size();
    hooks.ObservePauseOptionsDestroyForTesting(
        kOwner, kOwner, context, base);
    CHECK(menu.presentations.size() == before_destroy);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(snapshot.view && snapshot.view->dirty);
    CHECK(snapshot.view->rumble_baseline != snapshot.view->rumble_preview);
    CHECK(snapshot.view->output_gain_baseline ==
          snapshot.view->output_gain_preview);
    CHECK(snapshot.cancel_calls == 1 && menu.cancels == 0);
    CHECK(snapshot.rumble_writes == 0 &&
          snapshot.rumble_verified_writes == 0 &&
          snapshot.rumble_failures == 1 &&
          snapshot.rumble_presentations == 0);
    CHECK(snapshot.output_gain_writes == 1 &&
          snapshot.output_gain_verified_writes == 1 &&
          snapshot.output_gain_failures == 0 &&
          snapshot.output_gain_presentations == 0);
    hooks.BeginShutdown();
  }
}

void TestOpenProfilesHandoffCancelsOnlyAfterPreviewRecovery() {
  constexpr std::uintptr_t kOwner = 0x2230;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.lr = 0x55667788u;
  std::uint8_t base[1]{};
  const auto callbacks = [](SettingsMenuFixture *menu) {
    thps8::hooks::SettingsMenuCallbacks result;
    result.context = menu;
    result.begin = &BeginSettingsMenu;
    result.request_back = &RequestSettingsBack;
    result.resolve_back = &ResolveSettingsBack;
    result.cancel = &CancelSettingsMenu;
    result.attach_rumble = &AttachSettingsRumble;
    result.record_rumble = &RecordSettingsRumble;
    result.rumble_restore_target = &SettingsRumbleRestoreTarget;
    result.cancel_rumble = &CancelSettingsMenuWithRumble;
    result.attach_output_gain = &AttachSettingsOutputGain;
    result.record_output_gain = &RecordSettingsOutputGain;
    result.output_gain_restore_target = &SettingsOutputGainRestoreTarget;
    result.cancel_previews = &CancelSettingsMenuWithPreviews;
    result.open_profiles_available = &SettingsOpenProfilesAvailable;
    result.open_profiles = &OpenSettingsProfiles;
    return result;
  };
  const auto open = [&](TitleStateHooks &hooks) {
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuOpenProfilesScript,
        kOwner, kOwner, context, base);
  };

  // Only an exact, outer, owner-bound OpenProfiles script with an active view
  // may consult runtime availability.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    open(hooks);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuOpenProfilesScript,
        kOwner, kOwner, context, base, true);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kSettingsMenuOpenProfilesScript,
        kOwner + 1, kOwner + 1, context, base);
    CHECK(menu.open_profiles_availability_calls == 0);
    CHECK(menu.open_profiles_calls == 0);
    hooks.BeginShutdown();
    open(hooks);
    CHECK(menu.open_profiles_availability_calls == 0);
  }

  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.view.dirty = true;
    menu.view.rumble_baseline = false;
    menu.view.rumble_preview = true;
    menu.retail_rumble = true;
    menu.view.output_gain_baseline = 0.25;
    menu.view.output_gain_preview = 0.75;
    menu.host_output_gain = 0.75f;
    menu.mutate_context = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu, &CallSettingsOutputGain, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    CHECK(menu.presentations.back() ==
          thps8::hooks::kSettingsMenuProfilesAvailableScript);
    CHECK(hooks.SettingsMenuSnapshotForTesting().profiles_page_active);
    const auto retail_context = context;
    hooks.ObserveSettingsMenuEventForTesting(
        thps8::input::kPadChooseEvent, thps8::input::kSystemTarget,
        kOwner, kOwner, context, base);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.rumble_calls == 1 && menu.rumble_records == 1);
    CHECK(menu.output_gain_calls == 1 && menu.output_gain_records == 1);
    CHECK(menu.cancels == 1 && menu.open_profiles_calls == 1);
    CHECK(snapshot.cancel_calls == 1 && snapshot.open_profiles_calls == 1);
    CHECK(snapshot.open_profiles_accepts == 1 &&
          snapshot.open_profiles_rejections == 0 && !snapshot.view);
    CHECK(!snapshot.profiles_page_active);
    CHECK(context.r3.u64 == retail_context.r3.u64 &&
          context.lr == retail_context.lr);
    hooks.BeginShutdown();
  }

  // A persistent draft is never implicit collateral of leaving for the
  // launcher. The existing Apply/Discard decision owns that disposition.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.persistent_dirty = true;
    menu.view.dirty = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    open(hooks);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.cancels == 0 && menu.open_profiles_calls == 0 &&
          menu.backs == 1);
    CHECK(snapshot.view && snapshot.view->phase ==
          thps::SettingsMenuPhase::AwaitingBackChoice);
    CHECK(snapshot.prompt_calls == 1 &&
          snapshot.open_profiles_rejections == 1);
    CHECK(menu.presentations.back() == 0xDA00181Cu);
    hooks.BeginShutdown();
  }

  // Restoring live state must not erase the persistent half of a mixed draft.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.persistent_dirty = true;
    menu.view.dirty = true;
    menu.view.rumble_baseline = false;
    menu.view.rumble_preview = true;
    menu.retail_rumble = true;
    menu.view.output_gain_baseline = 0.2;
    menu.view.output_gain_preview = 0.8;
    menu.host_output_gain = 0.8f;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        &CallSettingsRumble, &menu, &CallSettingsOutputGain, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    open(hooks);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.rumble_records == 1 && menu.output_gain_records == 1);
    CHECK(menu.view.rumble_baseline == menu.view.rumble_preview &&
          menu.view.output_gain_baseline == menu.view.output_gain_preview);
    CHECK(menu.cancels == 0 && menu.open_profiles_calls == 0);
    CHECK(snapshot.view && snapshot.view->dirty && snapshot.view->phase ==
          thps::SettingsMenuPhase::AwaitingBackChoice);
    hooks.BeginShutdown();
  }

  // A late publication/queue rejection happens after clean cancellation. It
  // must reopen the authority-owned clean session rather than strand the page.
  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.open_profiles_accept = false;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    open(hooks);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.cancels == 1 && menu.open_profiles_calls == 1 &&
          menu.begins == 2);
    CHECK(snapshot.view && !snapshot.view->dirty &&
          snapshot.open_profiles_rejections == 1 &&
          snapshot.open_profiles_accepts == 0);
    CHECK(menu.presentations.back() ==
          thps8::hooks::kSettingsMenuProfilesUnavailableScript);
    hooks.BeginShutdown();
  }

  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.open_profiles_available = false;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    CHECK(menu.presentations.back() ==
          thps8::hooks::kSettingsMenuProfilesUnavailableScript);
    open(hooks);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.cancels == 0 && menu.open_profiles_calls == 0);
    CHECK(snapshot.open_profiles_calls == 1 &&
          snapshot.open_profiles_rejections == 1 && snapshot.view);
    hooks.BeginShutdown();
  }

  {
    Fixture function_fixture{&Original, &Predicate};
    SettingsMenuFixture menu;
    menu.view.dirty = true;
    menu.view.output_gain_baseline = 0.2;
    menu.view.output_gain_preview = 0.8;
    menu.host_output_gain = 0.8f;
    menu.output_gain_mismatch = true;
    TitleStateHooks hooks(
        Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
        nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr,
        callbacks(&menu), &PresentSettingsMenu, &menu,
        nullptr, nullptr, &CallSettingsOutputGain, &menu);
    CHECK(hooks.Install() == InstallStatus::Installed);
    hooks.OnFrameBoundaryForTesting(context, base, kOwner);
    hooks.ObserveSettingsMenuScriptForTesting(
        thps8::hooks::kProfilesMenuCreateScript,
        kOwner, kOwner, context, base);
    open(hooks);
    const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
    CHECK(menu.cancels == 0 && menu.open_profiles_calls == 0);
    CHECK(snapshot.open_profiles_rejections == 1 && snapshot.view &&
          snapshot.view->dirty && snapshot.view->phase ==
              thps::SettingsMenuPhase::AwaitingBackChoice);
    CHECK(menu.presentations.back() == 0xDA00181Cu);
    hooks.BeginShutdown();
  }
}

void TestSettingsDisplaySubtitlesUsesRequestedOnlyVerifiedPreview() {
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  thps8::hooks::SettingsMenuCallbacks callbacks{};
  callbacks.context = &menu;
  callbacks.begin = &BeginSettingsMenu;
  callbacks.request_back = &RequestSettingsBack;
  callbacks.resolve_back = &ResolveSettingsBack;
  callbacks.cancel = &CancelSettingsMenu;
  callbacks.display_catalog = &SettingsDisplayCatalog;
  callbacks.attach_subtitles = &AttachSettingsSubtitles;
  callbacks.record_subtitles = &RecordSettingsSubtitles;
  callbacks.subtitles_restore_target = &SettingsSubtitlesRestoreTarget;
  callbacks.resolve_back_all_previews = &ResolveSettingsBackWithAllPreviews;
  callbacks.cancel_all_previews = &CancelSettingsMenuWithAllPreviews;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr, callbacks,
      &PresentSettingsMenu, &menu, nullptr, nullptr, nullptr, nullptr,
      &CallSettingsSubtitles, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2091;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.r4.u64 = 0x5555666677778888ull;
  context.lr = 0x12345678u;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(menu.subtitles_calls == 1 && menu.view.subtitles_baseline == true &&
        menu.view.subtitles_preview == true);
  CHECK(std::find(menu.presentations.begin(), menu.presentations.end(),
                  thps8::hooks::kDisplayMenuSubtitlesOnScript) !=
        menu.presentations.end());

  menu.subtitles_in_network_game = true;
  const auto clean_revision = menu.view.view_revision;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuSubtitlesRow,
      kOwner, kOwner, context, base);
  CHECK(menu.view.view_revision == clean_revision && !menu.view.dirty);
  CHECK(menu.presentations.back() ==
        thps8::hooks::kDisplayMenuSubtitlesUnavailableScript);

  menu.subtitles_in_network_game = false;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuSubtitlesRow,
      kOwner, kOwner, context, base);
  CHECK(menu.retail_subtitles == false && menu.view.subtitles_preview == false &&
        menu.view.dirty && menu.subtitles_records == 1);
  CHECK(menu.presentations.back() ==
        thps8::hooks::kDisplayMenuSubtitlesOffScript);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  menu.persistent_dirty = true;
  menu.fail_apply = true;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0x20095D99u, kOwner, kOwner, context, base);
  CHECK(hooks.SettingsMenuSnapshotForTesting().view &&
        hooks.SettingsMenuSnapshotForTesting().view->phase ==
            thps::SettingsMenuPhase::AwaitingApplyRecovery);
  menu.subtitles_in_network_game = true;
  // The parent destroy seam is armed only after the independently admitted
  // pause-options extension has claimed its matching parent instance.
  hooks.SetPauseOptionsExtensionEnabledForTesting(true);
  hooks.ObservePauseOptionsCreateForTesting(
      kOwner, kOwner, context, base);
  hooks.ObservePauseOptionsDestroyForTesting(
      kOwner, kOwner, context, base);
  CHECK(menu.retail_subtitles == true && menu.subtitles_records == 2 &&
        menu.cancels == 1 && !hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.subtitles_call_kinds.back() ==
        thps8::hooks::SubtitlesCallKind::RollbackExactBaseline);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.subtitles_reads == 1 && snapshot.subtitles_writes == 3 &&
        snapshot.subtitles_verified_writes == 2 &&
        snapshot.subtitles_presentations >= 3 &&
        snapshot.pause_options_create_calls == 1 &&
        snapshot.pause_options_destroy_calls == 1);
  CHECK(context.r3.u64 == 0x1111222233334444ull);
  CHECK(context.r4.u64 == 0x5555666677778888ull);
  CHECK(context.lr == 0x12345678u);
  hooks.BeginShutdown();
}

void TestSettingsDisplayTrickStringUsesExactFlagPreviewWithoutNetworkGate() {
  CHECK(thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::Read, std::nullopt, std::nullopt}));
  CHECK(thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::UserWrite, false, std::nullopt}));
  CHECK(thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::RollbackExactBaseline,
       true, true}));
  CHECK(!thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::Read, true, std::nullopt}));
  CHECK(!thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::UserWrite, std::nullopt,
       std::nullopt}));
  CHECK(!thps8::hooks::IsValidTrickStringRequest(
      {thps8::hooks::TrickStringCallKind::RollbackExactBaseline,
       false, true}));
  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  thps8::hooks::SettingsMenuCallbacks callbacks{};
  callbacks.context = &menu;
  callbacks.begin = &BeginSettingsMenu;
  callbacks.request_back = &RequestSettingsBack;
  callbacks.resolve_back = &ResolveSettingsBack;
  callbacks.cancel = &CancelSettingsMenu;
  callbacks.display_catalog = &SettingsDisplayCatalog;
  callbacks.attach_trick_string = &AttachSettingsTrickString;
  callbacks.record_trick_string = &RecordSettingsTrickString;
  callbacks.trick_string_restore_target = &SettingsTrickStringRestoreTarget;
  callbacks.resolve_back_all_previews = &ResolveSettingsBackWithAllPreviews;
  callbacks.cancel_all_previews = &CancelSettingsMenuWithAllPreviews;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr, callbacks,
      &PresentSettingsMenu, &menu, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, &CallSettingsTrickString, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2092;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.lr = 0x12345678u;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  menu.trick_string_network_game = true;
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuCreateScript,
      kOwner, kOwner, context, base);
  CHECK(menu.trick_string_calls == 1 &&
        menu.view.trick_string_baseline == true &&
        menu.view.trick_string_preview == true);
  CHECK(std::find(menu.presentations.begin(), menu.presentations.end(),
                  thps8::hooks::kDisplayMenuTrickStringOnScript) !=
        menu.presentations.end());

  const auto attached_revision = menu.view.view_revision;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuTrickStringRow,
      kOwner, kOwner, context, base);
  CHECK(menu.retail_trick_string == false &&
        menu.view.trick_string_preview == false && menu.view.dirty &&
        menu.view.view_revision == attached_revision + 1 &&
        menu.trick_string_records == 1);
  CHECK(menu.presentations.back() ==
        thps8::hooks::kDisplayMenuTrickStringOffScript);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  CHECK(menu.retail_trick_string == true && menu.trick_string_records == 2 &&
        !hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.trick_string_call_kinds.back() ==
        thps8::hooks::TrickStringCallKind::RollbackExactBaseline);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.trick_string_reads == 1 &&
        snapshot.trick_string_writes == 2 &&
        snapshot.trick_string_verified_writes == 2 &&
        snapshot.trick_string_failures == 0);
  CHECK(context.r3.u64 == 0x1111222233334444ull);
  CHECK(context.lr == 0x12345678u);

  hooks.BeginShutdown();
}

void TestSettingsDisplayBrightnessUsesExactSessionPreview() {
  using thps8::hooks::BrightnessCallKind;
  CHECK(thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::Read, std::nullopt, std::nullopt}));
  CHECK(thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::UserWrite, 0, std::nullopt}));
  CHECK(thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::RollbackExactBaseline, 5, 5}));
  CHECK(!thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::UserWrite, -1, std::nullopt}));
  CHECK(!thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::UserWrite, 11, std::nullopt}));
  CHECK(!thps8::hooks::IsValidBrightnessRequest(
      {BrightnessCallKind::RollbackExactBaseline, 4, 5}));

  Fixture function_fixture{&Original, &Predicate};
  SettingsMenuFixture menu;
  thps8::hooks::SettingsMenuCallbacks callbacks{};
  callbacks.context = &menu;
  callbacks.begin = &BeginSettingsMenu;
  callbacks.request_back = &RequestSettingsBack;
  callbacks.resolve_back = &ResolveSettingsBack;
  callbacks.cancel = &CancelSettingsMenu;
  callbacks.display_catalog = &SettingsDisplayCatalog;
  callbacks.attach_brightness = &AttachSettingsBrightness;
  callbacks.record_brightness = &RecordSettingsBrightness;
  callbacks.mark_brightness_restore_required =
      &MarkSettingsBrightnessRestoreRequired;
  callbacks.brightness_restore_target = &SettingsBrightnessRestoreTarget;
  callbacks.resolve_back_all_previews = &ResolveSettingsBackWithAllPreviews;
  callbacks.cancel_all_previews = &CancelSettingsMenuWithAllPreviews;
  TitleStateHooks hooks(
      Ops(function_fixture), &CallPredicate, &function_fixture, std::nullopt,
      nullptr, nullptr, true, &ReadPause, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, {}, {}, {}, nullptr, nullptr, callbacks,
      &PresentSettingsMenu, &menu, nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, nullptr, &CallSettingsBrightness, &menu);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t kOwner = 0x2093;
  PPCContext context{};
  context.r3.u64 = 0x1111222233334444ull;
  context.lr = 0x12345678u;
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, kOwner);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuCreateScript, kOwner, kOwner, context, base);
  CHECK(menu.brightness_calls == 1 && menu.view.brightness_baseline == 5 &&
        menu.view.brightness_preview == 5);
  CHECK(std::find(menu.presentations.begin(), menu.presentations.end(),
                  thps8::hooks::kDisplayMenuBrightnessPresentationScripts[5]) !=
        menu.presentations.end());

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuDecrementBrightnessScript,
      kOwner, kOwner, context, base);
  CHECK(menu.brightness_calls == 1 && menu.retail_brightness == 5);

  const auto attached_revision = menu.view.view_revision;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadLeftEvent,
      thps8::hooks::kDisplayMenuBrightnessRow,
      kOwner, kOwner, context, base);
  CHECK(menu.retail_brightness == 4 && menu.view.brightness_preview == 4 &&
        menu.view.dirty && menu.view.view_revision == attached_revision + 1 &&
        menu.brightness_records == 1);
  CHECK(menu.presentations.back() ==
        thps8::hooks::kDisplayMenuBrightnessPresentationScripts[4]);

  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript, kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadBackEvent,
      thps8::hooks::kSettingsMenuVerticalMenu,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      0xD6958A37u, kOwner, kOwner, context, base);
  CHECK(menu.retail_brightness == 5 && menu.brightness_records == 2 &&
        !hooks.SettingsMenuSnapshotForTesting().view);
  CHECK(menu.brightness_call_kinds.back() ==
        BrightnessCallKind::RollbackExactBaseline);
  const auto snapshot = hooks.SettingsMenuSnapshotForTesting();
  CHECK(snapshot.brightness_reads == 1 && snapshot.brightness_writes == 2 &&
        snapshot.brightness_verified_writes == 2 &&
        snapshot.brightness_failures == 0);
  CHECK(context.r3.u64 == 0x1111222233334444ull);
  CHECK(context.lr == 0x12345678u);

  menu.view.phase = thps::SettingsMenuPhase::Editing;
  menu.view.dirty = false;
  menu.view.brightness_baseline.reset();
  menu.view.brightness_preview.reset();
  menu.view.brightness_restore_required = false;
  menu.retail_brightness = 3;
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kSettingsMenuCreateScript,
      kOwner, kOwner, context, base);
  hooks.ObserveSettingsMenuScriptForTesting(
      thps8::hooks::kDisplayMenuCreateScript,
      kOwner, kOwner, context, base);
  menu.brightness_status =
      thps8::hooks::BrightnessCallStatus::MutationRestoreRequired;
  menu.brightness_mismatch = true;
  hooks.ObserveSettingsMenuEventForTesting(
      thps8::hooks::kSettingsMenuPadRightEvent,
      thps8::hooks::kDisplayMenuBrightnessRow,
      kOwner, kOwner, context, base);
  const auto uncertain = hooks.SettingsMenuSnapshotForTesting();
  CHECK(uncertain.view);
  CHECK(uncertain.view->brightness_restore_required);
  CHECK(uncertain.view->dirty);
  CHECK(uncertain.view->brightness_preview == 3);
  hooks.BeginShutdown();
}

#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
void TestRetailUiDiagnosticRequiresLiveMatchedOwner() {
  static std::uint32_t observations = 0;
  observations = 0;
  constexpr auto event = thps8::hooks::kSettingsMenuPadRightEvent;
  constexpr auto target = thps8::hooks::kDisplayMenuWindowSizeRow;
  const auto inspect = +[](std::uint32_t observed_event,
                          std::uint32_t observed_target) noexcept {
    CHECK(observed_event == thps8::hooks::kSettingsMenuPadRightEvent);
    CHECK(observed_target == thps8::hooks::kDisplayMenuWindowSizeRow);
    ++observations;
  };
  Fixture fixture{&Original, &Predicate};
  TitleStateHooks hooks(Ops(fixture), &CallPredicate, &fixture,
                        std::nullopt, nullptr, nullptr, false, &ReadPause);
  CHECK(hooks.Install() == InstallStatus::Installed);
  constexpr std::uintptr_t owner = 0x275;
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner, owner, inspect);
  CHECK(observations == 0);
  PPCContext context{};
  std::uint8_t base[1]{};
  hooks.OnFrameBoundaryForTesting(context, base, owner);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner, owner, inspect);
  CHECK(observations == 1);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, 0, 0, inspect);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner, owner + 1, inspect);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner + 1, owner + 1, inspect);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(0, target, owner, owner, inspect);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, 0, owner, owner, inspect);
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner, owner, nullptr);
  CHECK(observations == 1);
  hooks.BeginShutdown();
  TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(event, target, owner, owner, inspect);
  CHECK(observations == 1);
}
#endif

int main(int argc, char **argv) {
  CHECK(argc == 2);
  seed_fixture_root = argv[1];
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  TestRetailUiDiagnosticRequiresLiveMatchedOwner();
#endif
  TestAllocatorReuseV63HappyFlowClosesWithExactReuse();
  TestV59SubmissionWithoutAllocatorScopeDoesNotInventV63Rejection();
  TestSettingsUiTreeIdentityGenerationAndInputContext();
  TestAuthoredUiTreeDestroyOwnsOnlyItsPublishedIdentity();
  TestSettingsMenuBridgeIsOwnerBoundRetainedAndCanceled();
  TestSettingsMenuEventBridgeRequiresExactEventAndTarget();
  TestSettingsMenuBackRoutesExactGuestScriptsAndRetainsFailures();
  TestSettingsMenuGuestRouteFailuresRecoverUsableView();
  TestSettingsMenuRestartFlowRoutesExactAuthoredScripts();
  TestSettingsMenuRestartPromptFailureFallsBackToLater();
  TestSettingsDisplayBridgeRetainsDraftAndPresentsTruthfully();
  TestSettingsDisplayUsesObservedOutputWithoutChangingRequests();
  TestSettingsGraphicsBridgeRetainsSharedPerformanceDraft();
  TestSettingsControlsRumbleUsesVerifiedLogicalSlotZeroPreview();
  TestCommittedRumbleIntentBridgesApplyToStockSaveOnly();
  TestSettingsAudioOutputGainUsesVerifiedCurrentRunPreview();
  TestCurrentRunRestoreRecoveryIsPerDomain();
  TestOpenProfilesHandoffCancelsOnlyAfterPreviewRecovery();
  TestSettingsDisplaySubtitlesUsesRequestedOnlyVerifiedPreview();
  TestSettingsDisplayTrickStringUsesExactFlagPreviewWithoutNetworkGate();
  TestSettingsDisplayBrightnessUsesExactSessionPreview();
  TestTerminalSinkReturnedObserverIsTerminalSuccessfulAndExactlyOnce();
  TestInstallRefusalsAndOrder();
  TestLinkedIndirectDispatcherInstallRollbackAndRestore();
  TestDispatcherDestructionRestoresAndReinstallCapturesRetail();
  TestLinkedInstallRefusesPendingDirectRecovery();
  TestBoundaryMappingQueueAndShutdown();
  TestFixedSeedCommandUsesOnlyPostRetailOwnerBoundary();
  TestSeedActivationRequiresExactRegistrationReceiptAndRunningOwner();
  TestExplicitSeedLoadOnlyNeverArmsRegistration();
  TestShutdownCensorsArmedSeedRegistration();
  TestPrebindFrontendWitnessRegistersAtFirstOwnerDrain();
  TestGenericPackageAdmissionCannotBypassPreflight();
  TestDeferredSeedMutationDuplicateAndShutdownFailClosed();
  TestSeedPreflightRejectionNeverAttemptsGuest();
  TestConsumerReadFacadeIsAbsentBeforeCoreAndReadableThroughShutdown();
  TestGuestQueueBindsLogicalOwnerAndExecutesTypedCallFrame();
  TestGuestQueueMissingAdapterCompletesUnavailable();
  TestGuestQueueContainsPredicateAdapterFault();
  TestGuestQueueBoundaryHarvestCannotBeStolenConcurrently();
  TestGuestWriterSurvivesHostThreadMigration();
  TestUnprovenFirstBoundariesCannotPoisonOwner();
  TestPauseProjectionIsPairedResetFirstAndFailClosed();
  TestZeroOwnerAndReductionFailureDoNotDivergeProjector();
  TestStablePauseStatesDoNotResubmitPhaseClaims();
  TestFrontendMapProjectsTransactionallyAndFailsClosed();
  TestShutdownDrainNeverProjectsPauseEvidence();
  TestOnlyBoundaryOwnerExitBeginsShutdown();
  TestDirectShutdownTerminalPublicationIsIdempotentPrivateAndReentrant();
  TestPauseIngressOwnerAndTerminalAccounting();
  TestOwnerExitSnapshotsPendingPauseIngress();
  TestMovieIngressDrainsOnlyAtMatchingPostOriginalBoundary();
  TestMovieShutdownAccountingNeverMutatesTitleState();
  TestSkaterIngressIsPostOriginalOwnerBoundAndDiagnosticOnly();
  TestSkaterShutdownPreservesPendingEvidence();
  TestSkaterObservationBeforeProvenOwnerCannotFalseClean();
  TestLoadingScreenIngressProjectsNormalizedFinalState();
  TestLoadingScreenNormalizationIsOwnerDrainedPersistentAndProjected();
  TestLoadingProjectionIsTraceIndependentDirtyAndTransactional();
  TestLoadingScreenPrebindPreservesMismatchAndOverflowPrefix();
  TestLoadingScreenPrebindShutdownDiscardsAndSeals();
  TestLevelLaunchPrebindOwnerDrainAndTerminalSnapshotAreDiagnosticOnly();
  TestLevelLaunchFollowupPrebindDrainAndTerminalAreOrderedDiagnosticOnly();
  TestLevelLaunchCorePrebindDrainAndTerminalAreOrderedDiagnosticOnly();
  TestLevelLaunchV55BranchSharesV51LeaseAndDrainsAtOwnerBoundary();
  TestCameraAssignmentIngressIsOwnerBoundAndDiagnosticOnly();
  TestOwnerExitSnapshotsPendingMovieIngress();
  TestCameraContinuityOwnerDrainAndShutdownAccounting();
  TestCameraRegistryProducerIngressIsOwnerBoundAndFailClosed();
  TestCameraRegistryPrebindFifoReplaysInOrderAndFailsWrongProducerClosed();
  TestCameraRegistryPrebindOverflowAndShutdownFailClosed();
  TestCameraAssignmentCorrelationLossIsAuditable();
  TestCollectorLeaseSpansShutdownAndSealsAdmission();
  TestDispatcherWrapperAccountingIsClassedBalancedAndSealed();
  TestDispatcherWrapperTransactionSpansShutdown();
  TestLevelLaunchProducerLeaseSpansShutdown();
  TestLevelLaunchFollowupProducerLeaseSpansShutdown();
  TestLevelLaunchCoreProducerLeaseSpansShutdown();
  TestManagerSlotTransferV56LeasePrebindDrainAndShutdown();
  TestRestartLevelV57LeasePrebindDrainAndShutdown();
  TestDispatchWindowV73LeaseOwnerPrebindAndShutdown();
  TestNotifyBailDoneV58LeasePrebindDrainAndShutdown();
  TestViewportRegistryV59PrebindRemovalCensorAndShutdownGate();
  TestViewportRegistryV59RejectsWrongProducerAndCollectorBatchAtomically();
  TestViewportRegistryV59PreboundaryCollectorFailsClosedWithoutRetention();
  TestViewportRegistryV59EmptyCollectorNeutralUntilBoundAndThenReconciles();
  TestViewportRegistryV59EarlyEmptyCollectorRemainsTerminallyAbsent();
  TestViewportRegistryV59SharedLeaseSpansBothLegacyFanoutsAndShutdown();
  TestCollectorBatchIsAtomicOrderedPrivateAndTraced();
  TestMainHandoffPrebindsWithoutAuthorityAndDrainsAtNextExactOwner();
  TestMainHandoffShutdownTerminalDrainAndPostSealRejection();
  TestMainHandoffCaptureFaultDeltaFailsTerminalGateIdempotently();
  TestMainHandoffShutdownWithoutOwnerCensorsPendingEvidence();
  TestMainHandoffProducerLeaseLinearizesShutdown();
  TestMainHandoffReturnAfterEpochSealCompletesRejectedReport();
  TestMainHandoffEpochSealDoesNotWaitForActiveCoordinator();
  TestMainHandoffPreDf50CoordinatorIsCutoffCensoredWithoutWait();
  TestMainTailTaskVisitPairsAfterHandoffOnExactOwnerBoundary();
  TestMainTailTaskVisitTerminalDrainAndPostSealRejection();
  TestCombinedTailOpaqueActiveCutoffIsCensoredAndImmutable();
  TestMainHandoffAcknowledgementFaultsFailClosedAndAreAccounted();
  TestShutdownWaitsForProducersAndTerminalIsImmutable();
  TestConcurrentShutdownHasOneWinnerAndDrainsAdmittedProducerOnce();
  TestConcurrentTerminalPublicationIsExactlyOnceAndReentrant();
  TestDestructorPublishesOnceAndExplicitPublicationIsIdempotent();
  TestOwnerExitAndDirectPublicationRaceEmitsOneTerminal();
  TestClosingLeasedBoundaryLeavesCancellationToShutdownWinner();
  TestFrontendWitnessIngressIsLeaseBoundAndOwnerDrained();
  TestFrontendWitnessTraceComposesCapturePrebindAndOwnerDrain();
  TestFrontendWitnessShutdownCensorsPendingAndSealsAvailability();
  TestFrontendWitnessShutdownBeforeOwnerCensorsPrebindExactly();
  TestFrontendWitnessCaptureIsPerHooksOwnerAndTerminallyFrozen();
  // This deliberately leaves a sealed, active acknowledgement to prove a
  // late wrapper return cannot mutate terminal evidence, so it must run last.
  TestActiveAcknowledgementCutoffRejectsLateReturnAndFreezesTerminal();
  return 0;
}
