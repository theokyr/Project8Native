// Cheats, built on the engine's own script-command table.
//
// The table (guest_probe.h) hands us 1,366 named guest functions. Calling one
// is the cheat mechanism: `ChangeLevel` is a level warp, `RestartLevel` is a
// respawn, `UnlockSkater` is an unlock. Nothing here pokes bytes at an address
// found by trial and error when the engine already exports a function that
// does the job under a name it chose itself.
//
// TWO CONSTRAINTS SHAPE EVERYTHING BELOW
//
// 1. A script command's C++ signature is `handler(CStruct* params, CScript*
//    script)`. Passing 0 is not a way around `params`: sub_82212218 opens with
//    `lwz r30,4(r3)` and no null check. The retail binary does, however, retain
//    the complete CStruct lifecycle and typed adders. GuestStruct below uses
//    its constructor (0x82211B90), destructor (0x82213B18), AddString
//    (0x82214768), and AddChecksum (0x82214A50) against a 16-byte object on the
//    current guest stack. This is the game's allocator and representation, not
//    a host-side guess. The original 109-command no-parameter allowlist remains
//    the gate for generic `script_call Name` invocations.
//
// 2. Calls must happen on a guest thread. `GuestToHostFunction` returns a
//    value-initialised result and does nothing at all when
//    `ThreadState::Get()` is null, which is exactly the case on the UI thread
//    where console commands run. Everything here therefore goes through
//    `guest_call::Post`, and every call increments a counter so `cheat_status`
//    can distinguish "ran and did nothing" from "never ran".

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ppc/stack.h>
#include <rex/runtime.h>

#include "guest_call.h"
#include "guest_probe.h"
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#include "retail_capture_ui.h"
#endif

REXCVAR_DEFINE_BOOL(cheat_unsafe_calls, false, "Cheats",
                    "Allow script_call to invoke commands that read a parameter "
                    "struct with a null one. The engine's CStruct getter does not "
                    "null-check, so this can fault. Debugging only.");

namespace thps::cheats {

namespace detail {

struct State {
  std::atomic<uint64_t> calls{0};
  std::atomic<uint64_t> call_failures{0};
  std::atomic<uint64_t> structs_built{0};
  std::atomic<uint64_t> script_spawns{0};
  std::atomic<uint64_t> teleports{0};
  std::atomic<uint64_t> warps{0};
  std::atomic<uint64_t> zone_changes{0};
  std::atomic<bool> ready{false};
};

inline State& state() {
  static State s;
  return s;
}

}  // namespace detail

// Resolves a guest function address to something callable. The dispatcher is
// the same table the recompiler filled, so a hit here also proves the address
// belongs to this dump.
inline ::PPCFunc* Resolve(uint32_t addr) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return nullptr;
  auto* dispatcher = runtime->function_dispatcher();
  if (!dispatcher) return nullptr;
  return dispatcher->GetFunction(addr);
}

inline constexpr uint32_t kCStructConstruct = 0x82211B90;
inline constexpr uint32_t kCStructDestroy = 0x82213B18;
inline constexpr uint32_t kCStructAddString = 0x82214768;
inline constexpr uint32_t kCStructAddChecksum = 0x82214A50;
// The retail float adder, named from the screen-element commands
// ("angleX/angleY/angleZ") and the add-param commands
// ("component->value.f"):
// sub_822149A8(self, name, float value).
// Retail 0x82214920 creates component type 1, stores the key at +4 and
// integer at +8, then inserts it through 0x82214618. The QB integer decoder
// 0x82218A88 uses this same helper; checksum type 13 is not interchangeable.
inline constexpr uint32_t kCStructAddInteger = 0x82214920;
// The float component adder. The CStruct getter family matches by entry type:
// 0x822128C8 (GetFloat) only finds a float entry, so a distance parameter sent
// as an integer is silently absent, never an error.
inline constexpr uint32_t kCStructAddFloat = 0x822149A8;
inline constexpr uint32_t kCStructAddVector = 0x82214AD8;
// The retail asynchronous script constructor. Shipped callers use the minimal
// form QueueScript(script checksum, params, 0, 0, 0, 0, 0, 0, false, false).
// The nearby 0x822109A0 runner is synchronous: a script that waits for a later
// game tick will pin the calling guest thread inside it.
inline constexpr uint32_t kQueueScript = 0x82210860;
// The retail QB global-symbol hash table pointer. sub_822104B0 and
// sub_82211BE0 establish the node contract: type at +2, checksum at +4,
// value at +12 and the bucket chain at +16. Type 13 aliases through the
// checksum in value; type 10 stores a CStruct pointer there.
inline constexpr uint32_t kGlobalSymbolTablePointer = 0x8274A4B4;
inline constexpr uint8_t kSymbolStructure = 10;
inline constexpr uint8_t kSymbolName = 13;
inline constexpr uint32_t kGetLocalSkater = 0x822DF688;
inline constexpr uint32_t kSkaterManagerGlobal = 0x8276F3DC;
inline constexpr uint32_t kSkaterPositionOffset = 0x70;

template <typename... Args>
inline bool InvokeVoid(uint32_t addr, Args... args) {
  ::PPCFunc* fn = Resolve(addr);
  if (!fn) {
    REXLOG_WARN("[cheat] helper {:08X} is not a registered guest function", addr);
    detail::state().call_failures.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  GuestToHostFunction<void>(fn, args...);
  return true;
}

// A real retail CStruct whose storage lives for exactly one pumped job. The
// typed adders allocate components on the guest heap and the destructor frees
// them before stack_guard restores r1. No guest pointer escapes the scope.
class GuestStruct {
 public:
  GuestStruct() : guard_() {
    std::array<uint8_t, 16> zero{};
    address_ = rex::ppc::stack_push(zero.data(), zero.size());
    valid_ = InvokeVoid(kCStructConstruct, address_);
    if (valid_) detail::state().structs_built.fetch_add(1, std::memory_order_relaxed);
  }

  ~GuestStruct() {
    if (valid_) InvokeVoid(kCStructDestroy, address_);
  }

  GuestStruct(const GuestStruct&) = delete;
  GuestStruct& operator=(const GuestStruct&) = delete;

  bool valid() const { return valid_; }
  uint32_t address() const { return address_; }

  bool AddString(uint32_t key, const std::string& value) {
    if (!valid_) return false;
    const uint32_t guest_string = rex::ppc::stack_push_string(value.c_str());
    return InvokeVoid(kCStructAddString, address_, key, guest_string);
  }

  bool AddChecksum(uint32_t key, uint32_t value) {
    return valid_ && InvokeVoid(kCStructAddChecksum, address_, key, value);
  }

  bool AddInteger(uint32_t key, int32_t value) {
    return valid_ && InvokeVoid(kCStructAddInteger, address_, key, value);
  }

  bool AddFloat(uint32_t key, float value) {
    return valid_ && InvokeVoid(kCStructAddFloat, address_, key, value);
  }

  bool AddVector(uint32_t key, float x, float y, float z) {
    return valid_ && InvokeVoid(kCStructAddVector, address_, key, x, y, z);
  }

 private:
  rex::ppc::stack_guard guard_;
  uint32_t address_ = 0;
  bool valid_ = false;
};

inline uint32_t SpawnScriptOnGuestThread(std::string_view name,
                                         uint32_t params = 0) {
  ::PPCFunc* spawn = Resolve(kQueueScript);
  if (!spawn) {
    REXLOG_WARN("[cheat] script-queue helper {:08X} is unavailable",
                kQueueScript);
    detail::state().call_failures.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  const uint32_t checksum = probe::Checksum(name);
  // sub_82210860 preserves the retail script-launch ABI: r3 is the script
  // checksum and r4 is the CStruct parameter source. Its wrapper moves that
  // original r4 into sub_8220EBC8's r6, where the constructor clones it into
  // the queued script object before returning. A temporary GuestStruct is
  // therefore valid for asynchronous launches.
  const uint32_t result = GuestToHostFunction<uint32_t>(
      spawn, checksum, params, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
  detail::state().script_spawns.fetch_add(1, std::memory_order_relaxed);
  REXLOG_INFO("[cheat] script '{}' ({:08X}) returned {:08X}", name, checksum,
              result);
  return result;
}

struct GlobalSymbol {
  uint32_t address = 0;
  uint32_t checksum = 0;
  uint32_t value = 0;
  uint8_t type = 0;
};

// Mirrors the bounded lookup in the retail script VM. The two limits turn a
// corrupt bucket or alias loop into a visible refusal rather than an endless
// guest-frame job.
inline bool ResolveGlobalSymbol(uint32_t checksum, GlobalSymbol& out) {
  uint32_t table = 0;
  if (!probe::ReadU32(kGlobalSymbolTablePointer, table) || !table) {
    REXLOG_WARN("[cheat] QB global-symbol table is unavailable");
    return false;
  }

  for (uint32_t aliases = 0; aliases < 8; ++aliases) {
    const uint32_t bucket = table + ((checksum << 2) & 0x1FFFCu);
    uint32_t node = 0;
    if (!probe::ReadU32(bucket, node)) return false;

    bool found = false;
    for (uint32_t links = 0; node && links < 4096; ++links) {
      uint32_t candidate = 0;
      if (!probe::ReadU32(node + 4, candidate)) return false;
      if (candidate == checksum) {
        found = true;
        break;
      }
      if (!probe::ReadU32(node + 16, node)) return false;
    }
    if (!found) return false;

    uint8_t type = 0;
    uint32_t value = 0;
    if (!probe::ReadU8(node + 2, type) ||
        !probe::ReadU32(node + 12, value)) return false;
    if (type != kSymbolName) {
      out = {.address = node, .checksum = checksum,
             .value = value, .type = type};
      return true;
    }
    checksum = value;
  }
  REXLOG_WARN("[cheat] QB global alias chain exceeded its safety bound");
  return false;
}

inline std::string CleanArgument(std::string_view raw) {
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())))
    raw.remove_prefix(1);
  while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())))
    raw.remove_suffix(1);
  if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"')
    raw = raw.substr(1, raw.size() - 2);
  return std::string(raw);
}

// Commands this module is willing to call with (0, 0).
//
// Each verdict is the `params`/`script` result from the script-command
// classifier used when this allowlist was authored,
// and "unused" means the register is written before it is ever read and never
// live across a call, so a 0 cannot be dereferenced by this function or
// anything it calls. The list is by NAME rather than address so it survives a
// table that moves; the address is resolved from the live table at call time.
//
// Kept explicit rather than generated: this is the allowlist that stops a
// typo at the console from calling something that walks a null CStruct, and it
// should be read and extended deliberately.
inline bool IsCallableWithoutParams(std::string_view name) {
  static constexpr std::string_view kSafe[] = {
      // Frontend / movie state - the intro-skip gating predicates.
      "InFrontend", "IsMoviePlaying", "IsMovieQueued", "HasMovieStarted",
      // Mode predicates.
      "IsCareerMode", "InMultiplayerGame", "InNetGame", "InTeamGame", "IsOnline",
      // Level and game launch.
      "ChangeLevelPending", "LaunchLevel", "LaunchGame",
      // Pause / resume that take nothing.
      "UnPauseGame", "UnPauseObjects", "PauseObjects",
      // The engine's own diagnostics - a memory and render-metrics readout the
      // retail build still carries.
      "DumpMemStatistics", "DumpHavokMemStats", "DumpCOIMEntries",
      "DumpNetMessageStats", "ToggleRenderMetrics", "RenderingEnabled",
      // Skater bookkeeping.
      "InitializeSkaters", "ReinsertSkaters", "AllSkatersAreIdle",
      "ResetComboRecords", "ClearPowerups", "ResetProSetFlags",
  };
  for (std::string_view s : kSafe)
    if (s.size() == name.size() &&
        std::equal(s.begin(), s.end(), name.begin(),
                   [](char a, char b) {
                     return ::tolower(static_cast<unsigned char>(a)) ==
                            ::tolower(static_cast<unsigned char>(b));
                   }))
      return true;
  return false;
}

// Synchronous half of CallByName. This is also what a GuestStruct-backed job
// uses: its stack address must be consumed before that job returns.
inline bool CallByNameOnGuestThread(std::string_view name, uint32_t params,
                                    uint32_t script, uint32_t& result) {
  if (probe::commands().empty()) probe::ScanScriptTable();
  const uint32_t addr = probe::LookupCaseless(name);
  if (!addr) {
    REXLOG_WARN("[cheat] no script command named '{}'", name);
    return false;
  }
  if (probe::IsStub(addr)) {
    REXLOG_WARN("[cheat] '{}' is a retail no-op stub ({:08X}); calling it would "
                "do nothing and look like a working cheat", name, addr);
    return false;
  }
  // The allowlist only governs the no-parameter call. Once a caller supplies a
  // real params/script pointer it is answering for them itself.
  if (params == 0 && script == 0 && !IsCallableWithoutParams(name) &&
      !REXCVAR_GET(cheat_unsafe_calls)) {
    REXLOG_WARN("[cheat] '{}' is not proven safe with null parameters; generic "
                "script_call cannot infer its schema. See "
                "`script_commands.py --classify`. Override with "
                "--cheat_unsafe_calls=true if you are debugging and accept a fault.",
                name);
    return false;
  }
  ::PPCFunc* fn = Resolve(addr);
  if (!fn) {
    REXLOG_WARN("[cheat] {} at {:08X} is not a registered guest function", name, addr);
    detail::state().call_failures.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  result = GuestToHostFunction<uint32_t>(fn, params, script);
  detail::state().calls.fetch_add(1, std::memory_order_relaxed);
  return true;
}

// Calls a script command by name on the next guest frame.
//
// `params` and `script` are persistent guest pointers passed as r3/r4. The
// ordinary console form uses 0/0 and is guarded by the proven allowlist above;
// temporary GuestStruct pointers use CallByNameOnGuestThread directly.
inline bool CallByName(std::string_view name, uint32_t params = 0,
                       uint32_t script = 0) {
  // Validate before posting so a typo gets immediate feedback at the console.
  if (probe::commands().empty()) probe::ScanScriptTable();
  if (!probe::LookupCaseless(name)) {
    REXLOG_WARN("[cheat] no script command named '{}'", name);
    return false;
  }
  const std::string owned(name);
  guest_call::Post([owned, params, script]() {
    uint32_t result = 0;
    if (CallByNameOnGuestThread(owned, params, script, result))
      REXLOG_INFO("[cheat] {} returned {}", owned, result);
  });
  return true;
}

inline void Install() {
  const size_t n = probe::ScanScriptTable();
  if (n == 0) {
    REXLOG_WARN("[cheat] script-command table not readable yet; `script_table` "
                "can rescan once the guest image is mapped");
    return;
  }
  detail::state().ready.store(true, std::memory_order_relaxed);
  REXLOG_INFO("[cheat] {} script commands available (try `script_find level`)", n);
}

inline uint64_t calls() {
  return detail::state().calls.load(std::memory_order_relaxed);
}
inline uint64_t call_failures() {
  return detail::state().call_failures.load(std::memory_order_relaxed);
}
inline uint64_t structs_built() {
  return detail::state().structs_built.load(std::memory_order_relaxed);
}
inline uint64_t script_spawns() {
  return detail::state().script_spawns.load(std::memory_order_relaxed);
}
inline uint64_t teleports() {
  return detail::state().teleports.load(std::memory_order_relaxed);
}
inline uint64_t warps() {
  return detail::state().warps.load(std::memory_order_relaxed);
}
inline uint64_t zone_changes() {
  return detail::state().zone_changes.load(std::memory_order_relaxed);
}

}  // namespace thps::cheats

REXCVAR_DEFINE_COMMAND_ARGS(
    script_call,
    ([](std::string_view args) {
      std::string name(args);
      uint32_t params = 0, script = 0;
      char namebuf[128] = {};
      if (std::sscanf(name.c_str(), "%127s %x %x", namebuf, &params, &script) >= 1)
        thps::cheats::CallByName(namebuf, params, script);
      else
        REXLOG_WARN("[cheat] usage: script_call <Name> [hex-params] [hex-script]");
    }),
    "Cheats",
    "script_call <Name> [params] [script] - call an engine script command "
    "(developer tool: a command that needs parameters may fault without them)");

REXCVAR_DEFINE_COMMAND(
    cheat_status,
    ([]() {
      // Provenance, so a bench artifact can never quietly compare a cheated arm
      // against a clean one.
      REXLOG_INFO("[cheat] table entries={} script calls={} failures={} "
                  "structs={} script_spawns={} teleports={} warps={} zones={}",
                  thps::probe::commands().size(), thps::cheats::calls(),
                  thps::cheats::call_failures(), thps::cheats::structs_built(),
                  thps::cheats::script_spawns(),
                  thps::cheats::teleports(), thps::cheats::warps(),
                  thps::cheats::zone_changes());
    }),
    "Cheats", "Report which cheat machinery has actually run this session");

// A synchronous no-parameter call, for predicates whose answer we need now.
// Must run on a guest thread, so this is only valid from inside a pumped job.
namespace thps::cheats {

inline bool CallPredicateOnGuestThread(std::string_view name, uint32_t& out) {
  const uint32_t addr = probe::LookupCaseless(name);
  if (!addr || probe::IsStub(addr) || !IsCallableWithoutParams(name)) return false;
  ::PPCFunc* fn = Resolve(addr);
  if (!fn) return false;
  out = GuestToHostFunction<uint32_t>(fn, 0u, 0u);
  return true;
}

struct Position {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
  float w = 0.0f;
};

inline bool GetLocalSkaterOnGuestThread(uint32_t& skater) {
  uint32_t manager = 0;
  if (!probe::ReadU32(kSkaterManagerGlobal, manager) || !manager) {
    REXLOG_WARN("[cheat] local-skater manager is not available yet");
    return false;
  }
  ::PPCFunc* fn = Resolve(kGetLocalSkater);
  if (!fn) {
    REXLOG_WARN("[cheat] local-skater resolver {:08X} is unavailable",
                kGetLocalSkater);
    detail::state().call_failures.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  skater = GuestToHostFunction<uint32_t>(fn, manager);
  if (!skater) {
    REXLOG_WARN("[cheat] no local skater exists in the current game state");
    return false;
  }
  return true;
}

inline bool ReadPosition(uint32_t skater, Position& p) {
  const uint32_t va = skater + kSkaterPositionOffset;
  return probe::ReadFloat(va + 0, p.x) && probe::ReadFloat(va + 4, p.y) &&
         probe::ReadFloat(va + 8, p.z) && probe::ReadFloat(va + 12, p.w);
}

inline bool WritePosition(uint32_t skater, const Position& p) {
  const uint32_t va = skater + kSkaterPositionOffset;
  // Resolve the whole vector before the first write so failure cannot leave a
  // partially-updated position.
  if (!probe::Resolve(va) || !probe::Resolve(va + 15)) return false;
  return probe::WriteFloat(va + 0, p.x) && probe::WriteFloat(va + 4, p.y) &&
         probe::WriteFloat(va + 8, p.z) && probe::WriteFloat(va + 12, p.w);
}

}  // namespace thps::cheats

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_try_code,
    ([](std::string_view args) {
      std::string code = thps::cheats::CleanArgument(args);
      if (code.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_try_code <retail cheat text>");
        return;
      }
      thps::guest_call::Post([code = std::move(code)]() {
        thps::cheats::GuestStruct params;
        // Shipped dbg.pak.xen: 0x61414D56 -> "string". TryCheatString asks for
        // this key through the string getter at 0x82212780.
        if (!params.valid() || !params.AddString(0x61414D56, code)) {
          REXLOG_WARN("[cheat] could not build TryCheatString parameters");
          return;
        }
        uint32_t result = 0;
        if (thps::cheats::CallByNameOnGuestThread(
                "TryCheatString", params.address(), 0, result)) {
          REXLOG_INFO("[cheat] TryCheatString returned {} for '{}'", result, code);
        }
      });
    }),
    "Cheats", "cheat_try_code <text> - submit text to the retail cheat parser");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_change_level,
    ([](std::string_view args) {
      std::string level = thps::cheats::CleanArgument(args);
      if (level.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_change_level <level-name>");
        return;
      }
      thps::guest_call::Post([level = std::move(level)]() {
        thps::cheats::GuestStruct params;
        // Shipped dbg.pak.xen: 0x651533EC -> "level". ChangeLevel consumes it
        // with the name/checksum getter at 0x82212D48.
        if (!params.valid() ||
            !params.AddChecksum(0x651533EC, thps::probe::Checksum(level))) {
          REXLOG_WARN("[cheat] could not build ChangeLevel parameters");
          return;
        }
        uint32_t result = 0;
        if (thps::cheats::CallByNameOnGuestThread(
                "ChangeLevel", params.address(), 0, result)) {
          REXLOG_INFO("[cheat] ChangeLevel('{}', {:08X}) returned {}", level,
                      thps::probe::Checksum(level), result);
        }
      });
    }),
    "Cheats", "cheat_change_level <name> - load a level through the retail command");

REXCVAR_DEFINE_COMMAND(
    cheat_position,
    ([]() {
      thps::guest_call::Post([]() {
        uint32_t skater = 0;
        thps::cheats::Position p;
        if (!thps::cheats::GetLocalSkaterOnGuestThread(skater) ||
            !thps::cheats::ReadPosition(skater, p)) {
          REXLOG_WARN("[cheat] could not read the local skater position");
          return;
        }
        REXLOG_INFO("[cheat] skater {:08X} position {:.3f} {:.3f} {:.3f} "
                    "(w={:.3f})", skater, p.x, p.y, p.z, p.w);
      });
    }),
    "Cheats", "Report the local skater's world position");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_teleport,
    ([](std::string_view args) {
      thps::cheats::Position target;
      char extra = 0;
      const int parsed = std::sscanf(std::string(args).c_str(), "%f %f %f %c",
                                     &target.x, &target.y, &target.z, &extra);
      if (parsed != 3 ||
          !std::isfinite(target.x) || !std::isfinite(target.y) ||
          !std::isfinite(target.z) || std::fabs(target.x) > 10000000.0f ||
          std::fabs(target.y) > 10000000.0f ||
          std::fabs(target.z) > 10000000.0f) {
        REXLOG_WARN("[cheat] usage: cheat_teleport <finite-x> <finite-y> "
                    "<finite-z>");
        return;
      }
      thps::guest_call::Post([target]() mutable {
        uint32_t skater = 0;
        thps::cheats::Position before;
        if (!thps::cheats::GetLocalSkaterOnGuestThread(skater) ||
            !thps::cheats::ReadPosition(skater, before)) {
          REXLOG_WARN("[cheat] teleport: local skater position unavailable");
          return;
        }
        target.w = before.w;
        if (!thps::cheats::WritePosition(skater, target)) {
          REXLOG_WARN("[cheat] raw position target is not mapped");
          return;
        }
        thps::cheats::detail::state().teleports.fetch_add(
            1, std::memory_order_relaxed);
        REXLOG_INFO("[cheat] raw position write {:08X}: "
                    "{:.3f} {:.3f} {:.3f} -> {:.3f} {:.3f} {:.3f}",
                    skater, before.x, before.y, before.z,
                    target.x, target.y, target.z);
      });
    }),
    "Cheats", "cheat_teleport <x> <y> <z> - raw position diagnostic; game "
              "state may restore it");

namespace thps::cheats {

// The shipped ScreenFX script-command family drives the post-effect chain.
// The table wrapper (`sub_822953A8`, SCREEN_FX) resolves an optional `Viewport` key —
// absent means main gameplay viewport 0 — and forwards
// (viewport->screen_fx(), params, script) to the manager method. All
// checksums below were resolved with the verified debug-pak
// dictionary; the per-class readers are
// sub_82315D00 (`{vt_82015BA4}::{vfunc_5}` — the `DOF` type) and
// sub_82316C58 (`{vt_82015C34}::{vfunc_5}` — the `poisson_dof` type).
inline constexpr uint32_t kScreenFxType = 0x7321A8D6;
inline constexpr uint32_t kScreenFxName = 0xA1DC81F9;
// DOF class parameters: On is the integer getter 0x82212860; the distances
// are the float getter 0x822128C8. Colors (backcolor/frontcolor) take the
// named-colour getter 0x82212AD0 and default from retail data; not exposed.
inline constexpr uint32_t kScreenFxOn = 0xF649D637;
inline constexpr uint32_t kScreenFxBackDist = 0xE568F442;
inline constexpr uint32_t kScreenFxFrontDist = 0x3B909E50;
inline constexpr uint32_t kScreenFxStrength = 0x29461E27;
inline constexpr uint32_t kScreenFxCrossFade = 0xB7462B1D;
inline constexpr uint32_t kScreenFxFocaldist = 0xBA48BE48;
inline constexpr uint32_t kScreenFxClampback = 0xD7AF46F5;
inline constexpr uint32_t kScreenFxTime = 0x906B67BA;

// The `Type` dispatch in sub_82314118 (decomp vt_82015af8_82313330.c).
// Each type allocates the effect object and a companion object through the
// class install function; the draw side per type:
//   dof          -> {vt_82015BA4} single-pass DoF (depth_of_field_draw
//                   0x82340850) - the packet shape the native renderer's
//                   depth-blend admission assumes;
//   poisson_dof  -> {vt_82015C34} two-pass DoF (0x82341F20, built-in
//                   shaders 39/40) - a different captured shape;
//   bloom/noise/blur/fog/bright_sat -> their own classes.
inline uint32_t ScreenFxTypeChecksum(std::string_view type) {
  // Case-folded, checksummed with the engine's own resolver so future
  // spellings cannot drift from the retail table.
  std::string lower(type);
  for (char& c : lower) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
  if (lower == "dof") return 0x09D4F614u;
  if (lower == "poisson_dof") return 0x008D9389u;
  if (lower == "bloom") return 0x393282E4u;
  if (lower == "noise") return 0x025669D6u;
  if (lower == "blur") return 0xE21AB08Cu;
  if (lower == "fog") return 0x7D5712ECu;
  if (lower == "bright_sat") return 0x90258C6Au;
  return 0;
}

// The typed keys the two DoF-class readers accept. Anything else is refused
// at the console rather than silently dropped by a getter that never finds
// its entry type.
struct ScreenFxParam {
  std::string_view name;
  uint32_t checksum;
  bool integer;
};
inline constexpr ScreenFxParam kScreenFxParams[] = {
    {"on", kScreenFxOn, true},
    {"backdist", kScreenFxBackDist, false},
    {"frontdist", kScreenFxFrontDist, false},
    {"strength", kScreenFxStrength, false},
    {"crossfade", kScreenFxCrossFade, false},
    {"focaldist", kScreenFxFocaldist, false},
    {"clampback", kScreenFxClampback, false},
    {"time", kScreenFxTime, false},
};

inline bool AddScreenFxParams(GuestStruct& params,
                              std::vector<std::pair<std::string, std::string>> fields) {
  for (auto& [key, text] : fields) {
    std::string lower(key);
    for (char& c : lower)
      c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    const ScreenFxParam* found = nullptr;
    for (const auto& entry : kScreenFxParams)
      if (entry.name == lower) found = &entry;
    if (!found) {
      REXLOG_WARN("[cheat] screenfx: unknown parameter key '{}' (accepted: "
                  "on, backdist, frontdist, strength, crossfade, focaldist, "
                  "clampback, time)", key);
      return false;
    }
    if (found->integer) {
      // Booleans arrive as integers in retail scripts (GetInteger 0x82212860).
      int value = 0;
      if (text != "0" && text != "1") {
        REXLOG_WARN("[cheat] screenfx: '{}' wants 0 or 1, got '{}'", key, text);
        return false;
      }
      value = text == "1";
      if (!params.AddInteger(found->checksum, value)) return false;
    } else {
      size_t consumed = 0;
      const float value = std::stof(text, &consumed);
      if (consumed != text.size() || !std::isfinite(value)) {
        REXLOG_WARN("[cheat] screenfx: '{}' wants a finite float, got '{}'",
                    key, text);
        return false;
      }
      if (!params.AddFloat(found->checksum, value)) return false;
    }
  }
  return true;
}

}  // namespace thps::cheats

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_screenfx,
    ([](std::string_view args) {
      // Grammar:
      //   cheat_screenfx add <type> <name> [key=value ...]
      //   cheat_screenfx remove <name>
      //   cheat_screenfx clear
      // All three run through the shipped ScreenFX wrapper with a real CStruct
      // (the wrapper reads the optional Viewport key from it), and are
      // meaningful in gameplay where the main viewport exists.
      const std::string text(args);
      std::vector<std::string> tokens;
      size_t position = 0;
      while (position < text.size()) {
        while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position]))) ++position;
        const size_t begin = position;
        while (position < text.size() && !std::isspace(static_cast<unsigned char>(text[position]))) ++position;
        if (position > begin) tokens.push_back(text.substr(begin, position - begin));
      }
      if (tokens.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_screenfx add <dof|poisson_dof|bloom|"
                    "noise|blur|fog|bright_sat> <name> [key=value ...] | "
                    "remove <name> | clear");
        return;
      }
      const std::string verb = thps::cheats::CleanArgument(tokens[0]);
      std::string verb_lower = verb;
      for (char& c : verb_lower)
        c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
      if (verb_lower == "clear") {
        thps::guest_call::Post([]() {
          thps::cheats::GuestStruct params;
          if (!params.valid()) return;
          uint32_t result = 0;
          if (thps::cheats::CallByNameOnGuestThread(
                  "ScreenFX_ClearFXInstances", params.address(), 0, result))
            REXLOG_INFO("[cheat] ScreenFX_ClearFXInstances returned {}", result);
        });
        return;
      }
      if (verb_lower == "remove") {
        if (tokens.size() != 2) {
          REXLOG_WARN("[cheat] usage: cheat_screenfx remove <name>");
          return;
        }
        const std::string name = thps::cheats::CleanArgument(tokens[1]);
        thps::guest_call::Post([name]() {
          thps::cheats::GuestStruct params;
          if (!params.valid() ||
              !params.AddChecksum(thps::cheats::kScreenFxName,
                                  thps::probe::Checksum(name))) {
            REXLOG_WARN("[cheat] screenfx: could not build remove parameters");
            return;
          }
          uint32_t result = 0;
          if (thps::cheats::CallByNameOnGuestThread(
                  "ScreenFX_RemoveFXInstance", params.address(), 0, result))
            REXLOG_INFO("[cheat] ScreenFX_RemoveFXInstance('{}') returned {}",
                        name, result);
        });
        return;
      }
      if (verb_lower != "add" || tokens.size() < 3) {
        REXLOG_WARN("[cheat] usage: cheat_screenfx add <type> <name> "
                    "[key=value ...]");
        return;
      }
      const std::string type = thps::cheats::CleanArgument(tokens[1]);
      const uint32_t type_checksum = thps::cheats::ScreenFxTypeChecksum(type);
      if (!type_checksum) {
        REXLOG_WARN("[cheat] screenfx: unknown type '{}' (accepted: dof, "
                    "poisson_dof, bloom, noise, blur, fog, bright_sat)", type);
        return;
      }
      const std::string name = thps::cheats::CleanArgument(tokens[2]);
      std::vector<std::pair<std::string, std::string>> fields;
      for (size_t index = 3; index < tokens.size(); ++index) {
        const std::string pair = thps::cheats::CleanArgument(tokens[index]);
        const auto equals = pair.find('=');
        if (equals == std::string::npos || equals == 0 ||
            equals + 1 == pair.size()) {
          REXLOG_WARN("[cheat] screenfx: parameter '{}' is not key=value", pair);
          return;
        }
        fields.emplace_back(pair.substr(0, equals), pair.substr(equals + 1));
      }
      for (size_t index = 0; index < fields.size(); ++index)
        for (size_t other = index + 1; other < fields.size(); ++other)
          if (fields[index].first == fields[other].first) {
            REXLOG_WARN("[cheat] screenfx: duplicate key '{}'",
                        fields[index].first);
            return;
          }
      thps::guest_call::Post([type, type_checksum, name,
                              fields = std::move(fields)]() {
        thps::cheats::GuestStruct params;
        if (!params.valid() ||
            !params.AddChecksum(thps::cheats::kScreenFxType, type_checksum) ||
            !params.AddChecksum(thps::cheats::kScreenFxName,
                                thps::probe::Checksum(name)) ||
            !thps::cheats::AddScreenFxParams(params, fields)) {
          REXLOG_WARN("[cheat] screenfx: could not build add parameters");
          return;
        }
        uint32_t result = 0;
        if (thps::cheats::CallByNameOnGuestThread(
                "ScreenFX_AddFXInstance", params.address(), 0, result))
          REXLOG_INFO("[cheat] ScreenFX_AddFXInstance(type={}, {:08X}, "
                      "name='{}', {:08X}, {} fields) returned {}",
                      type, type_checksum, name,
                      thps::probe::Checksum(name), fields.size(), result);
      });
    }),
    "Cheats", "cheat_screenfx add <type> <name> [key=value ...] | remove <name> "
              "| clear - drive the shipped ScreenFX effect chain (gameplay "
              "only)");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_spawn_script,
    ([](std::string_view args) {
      // cheat_spawn_script <name> [key=value ...]: a value that parses whole as an integer is an integer, one with a '.' that parses
      // whole as a float is a float, anything else is a name checksum (goal_id=m_turf_Houses). Used by goal repro routes, e.g.
      // `cheat_spawn_script turf_war_check_should_start goal_id=m_turf_Houses` starts the Houses turf war without the first trick.
      const std::string text(args);
      std::vector<std::string> tokens;
      size_t position = 0;
      while (position < text.size()) {
        while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position]))) ++position;
        const size_t begin = position;
        while (position < text.size() && !std::isspace(static_cast<unsigned char>(text[position]))) ++position;
        if (position > begin) tokens.push_back(text.substr(begin, position - begin));
      }
      std::string name = tokens.empty() ? std::string() : thps::cheats::CleanArgument(tokens[0]);
      if (name.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_spawn_script <script-name> [key=value ...]");
        return;
      }
      std::vector<std::pair<std::string, std::string>> fields;
      for (size_t index = 1; index < tokens.size(); ++index) {
        const std::string pair = thps::cheats::CleanArgument(tokens[index]);
        const auto equals = pair.find('=');
        if (equals == std::string::npos || equals == 0 || equals + 1 == pair.size()) {
          REXLOG_WARN("[cheat] spawn_script: parameter '{}' is not key=value", pair);
          return;
        }
        fields.emplace_back(pair.substr(0, equals), pair.substr(equals + 1));
      }
      thps::guest_call::Post([name = std::move(name), fields = std::move(fields)]() {
        if (fields.empty()) {
          thps::cheats::SpawnScriptOnGuestThread(name);
          return;
        }
        thps::cheats::GuestStruct params;
        if (!params.valid()) {
          REXLOG_WARN("[cheat] spawn_script: could not build parameters");
          return;
        }
        for (const auto& [key, value] : fields) {
          const uint32_t key_checksum = thps::probe::Checksum(key);
          const char* begin = value.c_str();
          char* end = nullptr;
          bool added = false;
          const long integer = std::strtol(begin, &end, 10);
          if (end && *end == '\0' && end != begin) {
            added = params.AddInteger(key_checksum, static_cast<int32_t>(integer));
          } else if (value.find('.') != std::string::npos) {
            const float real = std::strtof(begin, &end);
            added = end && *end == '\0' && end != begin && params.AddFloat(key_checksum, real);
          }
          if (!added && !(end && *end == '\0' && end != begin))
            added = params.AddChecksum(key_checksum, thps::probe::Checksum(value));
          if (!added) {
            REXLOG_WARN("[cheat] spawn_script: could not add {}={}", key, value);
            return;
          }
        }
        thps::cheats::SpawnScriptOnGuestThread(name, params.address());
      });
    }),
    "Cheats", "cheat_spawn_script <name> [key=value ...] - start a shipped QB script; values are integers, floats or name "
              "checksums");

// cheat_play_cutscene: the retail PlayCutscene command (sub_82292348) with `name = "<cutscene>"` (the string its start reads,
// 0xA1DC81F9), e.g. c_pro_mullen_1 (DATA/COMPRESSED/CUTSCENES/<name>_main.pak). A measurement entry for the in-level cutscene clock
// that does not need the goal that plays it in a career.
REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_play_cutscene,
    ([](std::string_view args) {
      std::string name = thps::cheats::CleanArgument(args);
      if (name.empty() || name.find_first_of(" \t\r\n") != std::string::npos) {
        REXLOG_WARN("[cheat] usage: cheat_play_cutscene <cutscene-name>");
        return;
      }
      thps::guest_call::Post([name = std::move(name)]() {
        thps::cheats::GuestStruct params;
        if (!params.valid() || !params.AddString(0xA1DC81F9u /* name */, name)) return;
        std::uint32_t result = 0;
        const bool ok = thps::cheats::CallByNameOnGuestThread("PlayCutscene", params.address(), 0, result);
        REXLOG_INFO("[cheat] PlayCutscene name=\"{}\" called={} returned {:08X}", name, ok, result);
      });
    }),
    "Cheats", "cheat_play_cutscene <name> - run the retail PlayCutscene command with name=\"<name>\"");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_capture_menu,
    ([](std::string_view args) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
      const std::string action = thps::cheats::CleanArgument(args);
      using thps8::retail_ui::CaptureMenu;
      CaptureMenu required;
      if (action == "intro") required = CaptureMenu::Intro;
      else if (action == "movie") required = CaptureMenu::IntroMovie;
      else if (action == "freeskate") required = CaptureMenu::MainMenu;
      else if (action == "selectskater") required = CaptureMenu::SelectSkater;
      else if (action == "enter") required = CaptureMenu::FreeSkateReady;
      else {
        REXLOG_WARN("[cheat] usage: cheat_capture_menu "
                    "intro|movie|freeskate|selectskater|enter");
        return;
      }
      thps::guest_call::Post([action, required] {
        // Revalidate on the actual mutation owner. A prior input-poll witness
        // never grants permission to launch after that UI has disappeared.
        if ((action == "intro" || action == "movie") &&
            thps8::retail_ui::CaptureMenuReady(CaptureMenu::MainMenu)) {
          REXLOG_INFO("[capture-menu] action={} already completed", action);
          return;
        }
        if (!thps8::retail_ui::CaptureMenuReady(required)) {
          REXLOG_WARN("[capture-menu] refused action={} required UI unavailable",
                      action);
          return;
        }
        thps::cheats::GuestStruct params;
        if (!params.valid()) return;
        const char* script = nullptr;
        if (action == "intro") {
          // The positive press-start anchor owns this exact callback. It waits
          // for the file cache and movie internally before building the menu.
          script = "ui_mainmenu_wait_for_movie";
        } else if (action == "movie") {
          // ui_mainmenu_wait_for_caching_finished rebuilds the press-start
          // anchor with KillMovie(TextureSlot=0). Only its completed, still
          // current focused anchor admits this same shipped movie-skip script.
          script = "ui_mainmenu_skip_movie";
        } else if (action == "freeskate") {
          // Retail mainmenu Free Skate item: exit callback, chosen FSM state,
          // and real controller number. ui_create_freeskate alone skips the
          // mainmenu cleanup/sign-in and leaves the FSM in its prior state.
          if (!params.AddChecksum(0xF1FF8B68u, 0x16178CC7u) ||
              !params.AddInteger(0xC9428A08u, 0)) return;
          script = "ui_exit_mainmenu";
        } else if (action == "selectskater") {
          // This callback reads the current retail profile, binds controller
          // zero, retires the selector and transitions to Free Skate READY.
          if (!params.AddInteger(0xC9428A08u, 0)) return;
          script = "select_skater_hmenu_choose";
        } else {
          script = "ui_enter_freeskate";
        }
        const auto result = thps::cheats::SpawnScriptOnGuestThread(
            script, params.address());
        REXLOG_INFO("[capture-menu] action={} script={} queued={:08X}",
                    action, script, result);
      });
#else
      (void)args;
      REXLOG_WARN("[capture-menu] diagnostic build required");
#endif
    }),
    "Cheats", "cheat_capture_menu intro|movie|freeskate|selectskater|enter - run a "
              "retail menu callback only at its observed ready UI");

// cheat_zone_rng_seed: the title's game RNG (sub_821E8508, Rnd(n): three words at 0x82732048 +0 / +12 / +1924, stored by no other code and
// never reseeded from a clock) advances once a call, and the menus call it a frame-rate-dependent number of times, so its state at a zone load
// differs run to run (logged as "[cheat] zone rng"). Nonzero: cheat_zone stores a fixed state derived from the value before it starts the load.
// It was built to pin a spawn point's view state (which of two record counts the walk draws), and it does not: with a fixed seed the
// count still varies, so that state is not decided by this RNG's state at the load. Kept as a diagnostic. 0 = off (the state is only logged).
REXCVAR_DEFINE_UINT32(cheat_zone_rng_seed, 0, "Cheats",
                      "Nonzero: cheat_zone reseeds the title's game RNG (0x82732048) from this value before the load (diagnostic: it does not "
                      "pin the spawn-view record state); 0: log the RNG state only");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_zone,
    ([](std::string_view args) {
      std::string zone = thps::cheats::CleanArgument(args);
      if (zone.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_zone <zone> (e.g. funpark, houses, center)");
        return;
      }
      std::string level = zone.rfind("load_z_", 0) == 0 ? zone : "load_z_" + zone;
      const uint32_t level_checksum = thps::probe::Checksum(level);
      thps::guest_call::Post([level = std::move(level), level_checksum]() {
        {
          constexpr uint32_t kRng = 0x82732048u;
          uint32_t w0 = 0, w12 = 0, w1924 = 0;
          thps::probe::ReadU32(kRng, w0);
          thps::probe::ReadU32(kRng + 12u, w12);
          thps::probe::ReadU32(kRng + 1924u, w1924);
          const uint32_t seed = REXCVAR_GET(cheat_zone_rng_seed);
          if (seed != 0u) {
            thps::probe::WriteU32(kRng, seed);
            thps::probe::WriteU32(kRng + 12u, seed * 0x9E3779B9u + 0x7F4A7C15u);
            thps::probe::WriteU32(kRng + 1924u, (seed ^ 0x5BD1E995u) | 1u);
          }
          REXLOG_INFO("[cheat] zone rng {:08X} {:08X} {:08X}{}", w0, w12, w1924, seed != 0u ? " (reseeded)" : "");
        }
        constexpr uint32_t kLevel = 0x651533EC;
        constexpr uint32_t kNotFromLevelSelectMenu = 0x856E853E;
        // The shipped Free Skate READY handler calls level_select_change_level
        // with level=load_z_houses and not_from_levelselect_menu. Reproduce
        // that exact launch contract with any load_z_<zone> name. Unlike
        // Zone_Changed, this path owns the full loading-screen, pak, world,
        // node, ped, and setup sequence, so it is valid both from the frontend
        // and in-level.
        thps::cheats::GuestStruct params;
        if (!params.valid() ||
            !params.AddChecksum(kLevel, level_checksum) ||
            !params.AddChecksum(kNotFromLevelSelectMenu,
                                kNotFromLevelSelectMenu)) {
          REXLOG_WARN("[cheat] could not build level-select parameters");
          return;
        }
        const uint32_t result = thps::cheats::SpawnScriptOnGuestThread(
            "level_select_change_level", params.address());
        if (result) {
          thps::cheats::detail::state().zone_changes.fetch_add(
              1, std::memory_order_relaxed);
          // The retail menus tear the main menu's background movie down on the
          // way into a level; this launch skips them, so the movie kept
          // playing over the level (emulated and native alike).
          // The shipped skip script is what the capitol routes send by hand.
          const uint32_t skipped =
              thps::cheats::SpawnScriptOnGuestThread("ui_mainmenu_skip_movie");
          REXLOG_INFO("[cheat] ui_mainmenu_skip_movie after the zone change "
                      "returned {:08X}", skipped);
        }
        REXLOG_INFO("[cheat] level_select_change_level({}, {:08X}) "
                    "returned {:08X}", level, level_checksum, result);
      });
    }),
    "Cheats", "cheat_zone <zone> - load any shipped zone through the retail "
              "Free Skate level-selection path");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_warp,
    ([](std::string_view args) {
      std::string node = thps::cheats::CleanArgument(args);
      if (node.empty()) {
        REXLOG_WARN("[cheat] usage: cheat_warp <restart-node-name>");
        return;
      }
      thps::guest_call::Post([node = std::move(node)]() {
        thps::cheats::GuestStruct params;
        const uint32_t node_checksum = thps::probe::Checksum(node);
        // Shipped dbg.pak.xen: 0x9F92BA78 -> "nodename". Retail
        // AddWarpPointsToMenu stores this exact CStruct as pad_choose_params
        // beside pad_choose_script=WarpSkater. The menu selection then queues
        // WarpSkater through the same asynchronous constructor used here.
        if (!params.valid() || !params.AddChecksum(0x9F92BA78, node_checksum)) {
          REXLOG_WARN("[cheat] could not build WarpSkater parameters");
          return;
        }
        const uint32_t warp_checksum = thps::probe::Checksum("WarpSkater");
        const uint32_t result = thps::cheats::SpawnScriptOnGuestThread(
            "WarpSkater", params.address());
        thps::cheats::detail::state().warps.fetch_add(
            1, std::memory_order_relaxed);
        REXLOG_INFO("[cheat] WarpSkater('{}', {:08X}; script {:08X}) returned "
                    "{:08X}", node, node_checksum, warp_checksum, result);
      });
    }),
    "Cheats", "cheat_warp <restart-node-name> - run the retail WarpSkater script");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_warp_pos,
    ([](std::string_view args) {
      thps::cheats::Position target;
      char extra = 0;
      const int parsed = std::sscanf(std::string(args).c_str(), "%f %f %f %c",
                                     &target.x, &target.y, &target.z, &extra);
      if (parsed != 3 || !std::isfinite(target.x) ||
          !std::isfinite(target.y) || !std::isfinite(target.z) ||
          std::fabs(target.x) > 10000000.0f ||
          std::fabs(target.y) > 10000000.0f ||
          std::fabs(target.z) > 10000000.0f) {
        REXLOG_WARN("[cheat] usage: cheat_warp_pos <finite-x> <finite-y> "
                    "<finite-z>");
        return;
      }
      thps::guest_call::Post([target]() {
        thps::cheats::GuestStruct params;
        // The shipped WarpSkater script forwards all parameters to the
        // skater-bound TeleportSkaterToNode script. That script accepts either
        // nodename or pos; the latter calls obj_movetopos and updates the full
        // skater/physics state instead of only poking the render position.
        constexpr uint32_t kPos = 0x7F261953;
        if (!params.valid() ||
            !params.AddVector(kPos, target.x, target.y, target.z)) {
          REXLOG_WARN("[cheat] could not build WarpSkater position parameters");
          return;
        }
        const uint32_t result = thps::cheats::SpawnScriptOnGuestThread(
            "WarpSkater", params.address());
        thps::cheats::detail::state().warps.fetch_add(
            1, std::memory_order_relaxed);
        REXLOG_INFO("[cheat] WarpSkater(pos {:.3f} {:.3f} {:.3f}) returned "
                    "{:08X}", target.x, target.y, target.z, result);
      });
    }),
    "Cheats", "cheat_warp_pos <x> <y> <z> - move through the retail "
              "skater-bound teleport script");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_warp_pose,
    ([](std::string_view args) {
      thps::cheats::Position target;
      float qx = 0, qy = 0, qz = 0;
      char extra = 0;
      const int parsed = std::sscanf(std::string(args).c_str(),
                                     "%f %f %f %f %f %f %c", &target.x,
                                     &target.y, &target.z, &qx, &qy, &qz, &extra);
      const double qlength2 = double(qx) * qx + double(qy) * qy + double(qz) * qz;
      if (parsed != 6 || !std::isfinite(target.x) ||
          !std::isfinite(target.y) || !std::isfinite(target.z) ||
          !std::isfinite(qlength2) || qlength2 > 1.0 ||
          std::fabs(target.x) > 10000000.0f ||
          std::fabs(target.y) > 10000000.0f ||
          std::fabs(target.z) > 10000000.0f) {
        REXLOG_WARN("[cheat] usage: cheat_warp_pose <finite-x> <finite-y> "
                    "<finite-z> <qx> <qy> <qz>; quaternion xyz length <= 1");
        return;
      }
      thps::guest_call::Post([target, qx, qy, qz]() {
        thps::cheats::GuestStruct params;
        // Math_RotateQuat reads the retail type-6 vector for key 'quat' and
        // derives the nonnegative fourth lane from 1 - dot(xyz, xyz).
        constexpr uint32_t kPos = 0x7F261953;
        constexpr uint32_t kQuat = 0x748CA262;
        if (!params.valid() ||
            !params.AddVector(kPos, target.x, target.y, target.z) ||
            !params.AddVector(kQuat, qx, qy, qz)) {
          REXLOG_WARN("[cheat] could not build WarpSkater pose parameters");
          return;
        }
        const uint32_t result = thps::cheats::SpawnScriptOnGuestThread(
            "WarpSkater", params.address());
        thps::cheats::detail::state().warps.fetch_add(
            1, std::memory_order_relaxed);
        REXLOG_INFO("[cheat] WarpSkater(pos {:.3f} {:.3f} {:.3f}, "
                    "quat {:.5f} {:.5f} {:.5f}) returned {:08X}",
                    target.x, target.y, target.z, qx, qy, qz, result);
      });
    }),
    "Cheats", "cheat_warp_pose <x> <y> <z> <qx> <qy> <qz> - retail teleport "
              "with quaternion xyz (nonnegative w is derived)");

REXCVAR_DEFINE_COMMAND_ARGS(
    cheat_warp_zone,
    ([](std::string_view args) {
      // A raw cheat_warp_pos leaves the destination at its far LOD shell: each zone is z_<zone>.pak plus z_<zone>_lod.pak, and the
      // engine streams the full pack of the current zone and its linked neighbours (CreatePakManMap map=Zones Links=WWWZones uselinkslots).
      // Riding across a boundary moves that set by position without a script call, but a jump across the map lands outside it. So this
      // makes the call the level load makes - SetPakManCurrent map=Zones pakname="Z_<zone>" (pakman_trace) - and then
      // moves the skater through the retail WarpSkater path.
      char zone[64] = {}, node_name[96] = {};
      thps::cheats::Position target;
      char extra = 0;
      const int parsed = std::sscanf(std::string(args).c_str(), "%63s %f %f %f %c", zone, &target.x, &target.y, &target.z, &extra);
      // Or a restart node of the zone (Z_<Zone>_TRG_Multiplayer_Restart_00..07, Z_<Zone>_TRG_Restart_Default), which every zone ships.
      const bool by_node = parsed != 4 && std::sscanf(std::string(args).c_str(), "%63s %95s %c", zone, node_name, &extra) == 2;
      if (!by_node && (parsed != 4 || !std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z))) {
        REXLOG_WARN("[cheat] usage: cheat_warp_zone <zone, e.g. factory> <x> <y> <z> | <zone> <restart-node-name>");
        return;
      }
      std::string pak = zone;
      if (pak.rfind("z_", 0) != 0 && pak.rfind("Z_", 0) != 0) pak = "Z_" + pak;
      const std::string node = by_node ? node_name : "";
      thps::guest_call::Post([pak, target, node]() {
        constexpr uint32_t kSetPakManCurrent = 0x821FDFF0;   // the script command's handler (script_commands.py)
        constexpr uint32_t kMap = 0x6C525544, kZones = 0x7A354E97, kPakname = 0xDCD6CB13, kPos = 0x7F261953;
        {
          thps::cheats::GuestStruct params;
          if (!params.valid() || !params.AddChecksum(kMap, kZones) || !params.AddString(kPakname, pak)) {
            REXLOG_WARN("[cheat] could not build SetPakManCurrent parameters");
            return;
          }
          ::PPCFunc* set_current = thps::cheats::Resolve(kSetPakManCurrent);
          if (set_current == nullptr) {
            REXLOG_WARN("[cheat] SetPakManCurrent {:08X} is not a registered guest function", kSetPakManCurrent);
            return;
          }
          const uint32_t result = GuestToHostFunction<uint32_t>(set_current, params.address(), 0u);
          REXLOG_INFO("[cheat] SetPakManCurrent(map=Zones pakname={}) returned {}", pak, result);
        }
        const auto warp = [target, node]() {
          thps::cheats::GuestStruct params;
          constexpr uint32_t kNodeName = 0x9F92BA78;   // "nodename", as cheat_warp passes it
          if (!params.valid() || !(node.empty() ? params.AddVector(kPos, target.x, target.y, target.z)
                                                : params.AddChecksum(kNodeName, thps::probe::Checksum(node)))) {
            REXLOG_WARN("[cheat] could not build WarpSkater parameters");
            return;
          }
          const uint32_t result = thps::cheats::SpawnScriptOnGuestThread("WarpSkater", params.address());
          thps::cheats::detail::state().warps.fetch_add(1, std::memory_order_relaxed);
          if (node.empty())
            REXLOG_INFO("[cheat] WarpSkater(pos {:.3f} {:.3f} {:.3f}) after the zone switch returned {:08X}", target.x, target.y, target.z, result);
          else
            REXLOG_INFO("[cheat] WarpSkater(node {}) after the zone switch returned {:08X}", node, result);
        };
        if (node.empty()) {
          warp();
          return;
        }
        // A restart node exists only once the new zone's node array has loaded, which is frames after SetPakManCurrent. WarpSkater on a node that is
        // not there reads its pos through a null CStruct (a guest read of 0x4 at 0x82212220 shortly after the switch). IsInNodeArray
        // (0x821C7B38) reads one unnamed checksum and returns sub_822DFF48(name); that is polled here, once a guest frame, before the warp.
        constexpr uint32_t kNodeLoaded = 0x822DFF48;
        // The poll holds itself weakly; only the job queued for the next frame owns it, so it is freed when the chain ends.
        auto poll = std::make_shared<std::function<void(uint32_t)>>();
        *poll = [self = std::weak_ptr<std::function<void(uint32_t)>>(poll), warp, node,
                 checksum = thps::probe::Checksum(node)](uint32_t frames) {
          ::PPCFunc* loaded = thps::cheats::Resolve(kNodeLoaded);
          if (loaded != nullptr && (GuestToHostFunction<uint32_t>(loaded, checksum) & 0xFFu) != 0) {
            REXLOG_INFO("[cheat] node {} loaded after {} guest frames", node, frames);
            warp();
            return;
          }
          if (loaded == nullptr || frames >= 1200u) {
            REXLOG_WARN("[cheat] node {} did not load in {} guest frames; not warping", node, frames);
            return;
          }
          if (auto next = self.lock()) thps::guest_call::Post([next, frames]() { (*next)(frames + 1u); });
        };
        (*poll)(0u);
      });
    }),
    "Cheats", "cheat_warp_zone <zone> <x> <y> <z> | <zone> <restart-node> - make <zone> the current streamed zone (as the level load does) "
              "and teleport there");

REXCVAR_DEFINE_COMMAND(
    cheat_where,
    ([]() {
      // Parameter-free does not imply phase-safe. InFrontend can enter the
      // retail map lookup's authentic low-address fallback before the state is
      // populated, and IsMoviePlaying can hang outside its script VM chain.
      // Keep this command to the remaining independently exercised query.
      thps::guest_call::Post([]() {
        static constexpr const char* kProbes[] = {"IsCareerMode"};
        for (const char* p : kProbes) {
          uint32_t v = 0;
          if (thps::cheats::CallPredicateOnGuestThread(p, v))
            REXLOG_INFO("[cheat] {:<18} = {}", p, v);
          else
            REXLOG_WARN("[cheat] {:<18} unavailable", p);
        }
      });
    }),
    "Cheats", "Report the game's proven-safe frontend and career predicates");

REXCVAR_DEFINE_COMMAND(
    cheat_memstats,
    ([]() {
      // The retail build still carries Neversoft's own heap reporting - the
      // "Debug: total unused memory" family of strings is right there in the
      // image. These dump to the log.
      thps::guest_call::Post([]() {
        for (const char* p : {"DumpMemStatistics", "DumpHavokMemStats",
                              "DumpCOIMEntries"}) {
          uint32_t v = 0;
          if (!thps::cheats::CallPredicateOnGuestThread(p, v))
            REXLOG_WARN("[cheat] {} unavailable", p);
        }
      });
      REXLOG_INFO("[cheat] memory dumps posted; output follows on the guest thread");
    }),
    "Cheats", "Dump the engine's own heap/Havok/COIM memory statistics to the log");

REXCVAR_DEFINE_BOOL(cheat_skip_intro, false, "Cheats",
                    "Unavailable diagnostic: retained for CLI compatibility; "
                    "the retail InFrontend oracle is unsafe during boot");

namespace thps::cheats {

// Retain the CLI surface but fail closed. The former watch called InFrontend
// repeatedly during boot. A Deck control proved that the retail lookup can
// take its authentic [0x0000000C] fallback in this phase and fault-loop, so a
// safe intro skip now requires a different recovered state boundary and action.
inline void StartIntroSkipWatch() {
  REXLOG_WARN("[cheat] skip-intro unavailable: Deck trace proved the retail "
              "InFrontend handler can fault through guest address 0000000C "
              "during boot; no guest call was queued");
}

}  // namespace thps::cheats
