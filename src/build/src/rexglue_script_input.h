// rexglue_script_input.h - portable scripted-input layer for ReXGlue recomps.
//
// Drop this header and the script_replay_clock/script_input_sequence helpers
// into an SDK app and wire it with two lines - no SDK modification, OS-level
// input injection, or virtual devices:
//
//   #include "rexglue_script_input.h"          // once, in the app TU
//   ...
//   void OnPreSetup(rex::RuntimeConfig& config) override {
//     rexglue_script_input::Install(config);
//   }
//
// The app then accepts (underscore cvar syntax, like every runtime flag):
//
//   --input_json='[{"action":"delay","value":14000},
//                  {"action":"button","value":"start"},
//                  {"action":"delay","value":1000},
//                  {"action":"button","value":"a","hold":250},
//                  {"action":"axis","value":"ly","position":-32768,"hold":3000}]'
//   --input_json_file=/path/to/script.json     (same content, from a file)
//
// Script model: a SEQUENTIAL timeline on virtual pad slot 0, starting when
// the runtime's input system is created (a few hundred ms after process
// launch). Entries:
//
//   {"action":"delay",  "value":MS}                          advance time
//   {"action":"button", "value":NAME, "hold":MS=150}         press+release
//   {"action":"axis",   "value":"lx|ly|rx|ry",
//                       "position":-32768..32767, "hold":MS=150}
//   {"action":"trigger","value":"lt|rt", "position":0..255, "hold":MS=150}
//   {"action":"command","value":"cheat_position"}      run project command
//
// Buttons: a b x y start back lb rb l3 r3 up down left right guide; a chord joins them with "+" ("lb+rb").
// Actions overlap only via explicit timing: each non-delay entry advances the
// cursor by its hold, so consecutive entries are sequential; use "at":MS to
// schedule an entry at an absolute time instead (does not advance the cursor).
// The scripted pad merges with real pads/keyboard through the SDK's normal
// multi-driver state merge by default. --input_script_exclusive=true isolates
// a fixture from physical pads and keyboard input; it requires a valid script.
// An action-array wait opts into state-aware sequential execution:
//   {"action":"wait","value":"frontend|skater|pose_ready","timeout":90000}
// Exact menu phases also accept intro, intro_movie, mainmenu, selectskater, freeskateready.
// Such arrays cannot contain "at". Every pulse and neutral release is sampled
// at least once; delays start after the preceding action, waits hold neutral,
// and their timeout uses host milliseconds. Only state polls advance this
// mode. A timed-out wait stops the sequence before any downstream event.
//
// ---------------------------------------------------------------- JSONL
//
// The same cvars also accept the streamed recording format written by
// rexglue_input_record.h - one JSON object per line, no enclosing array:
//
//   {"type":"header","format":"rexglue-input-jsonl","version":1, ...}
//   {"type":"s","t":1200,"b":0,"buttons":"","lx":0,...,"lt":0,"rt":0}
//   {"type":"s","t":1350,"b":4096,"buttons":"a",...}
//   {"type":"mark","t":12000,"name":"gameplay"}
//   {"type":"end","t":42000,"samples":317}
//
// A "s" line is an absolute-time *state snapshot* of pad slot 0 rather than an
// action: the pad holds that state from "t" until the next "s" line. "b" is
// the authoritative button mask and "buttons" the same bits spelled out for
// hand-editing (the loader prefers "b" when both are present, so delete "b"
// after editing names). Which format a file is in is sniffed from its first
// non-space character - '[' is the action array, '{' is JSONL - so .json
// fixtures and .jsonl recordings are interchangeable wherever a path is taken.
// Both share one timebase: Origin(), pinned when the input system is created.
// A malformed line is skipped with a warning rather than failing the load,
// which is what makes a recording truncated by SIGKILL still replayable.
//
// ---------------------------------------------------------------- marks
//
// A "mark" record names a moment on that same timebase:
//
//   {"type":"mark","t":12000,"name":"gameplay"}        (jsonl)
//   {"action":"mark","value":"gameplay"}               (action array)
//
// It contributes nothing to the pad. When the clock reaches it, the replay
// logs one line at info level:
//
//   script-input: mark 'gameplay' t=12000ms
//
// That is the whole point: a phase boundary someone observed by eye becomes a
// timestamped record that replays identically every run and can be read back
// out of the log by a tool. `rexglue_input_record.h` writes these live from a
// keybind, so a boundary can be marked while playing and is then carried by
// the recording into every replay of it. A reporting tool can then reconcile
// those marks against the per-frame counters in frames.csv.
//
// A file with marks and no pad input is not playable input; it still loads,
// and the marks still fire. Cost when a file has no marks is one relaxed
// atomic load per GetState.
//
// ------------------------------------------------------------- mark observers
//
// A mark is the one moment in a run that somebody already decided is worth
// looking at, which makes it the natural trigger for anything that wants to
// sample the run: a screenshot, a counter dump, a log fence. Rather than teach
// this header about any of those, SetMarkObserver() publishes the event and
// lets the app decide what a mark costs. `thps_p8_app.h` hangs the
// guest-output screenshot service off it, so every marked fixture yields one
// PNG per mark with no per-fixture wiring at all.
//
// The observer runs INLINE on whichever thread reached the mark - a guest input
// poll for a replayed mark, the UI thread for a live F9 press - so it must
// queue work rather than do it.
//
// ---------------------------------------------------------- command observers
//
// A command event is the control-plane counterpart to a mark:
//
//   {"action":"command","value":"cheat_teleport 1 2 3","at":62000}
//
// It is zero-duration, honours `at`, and never changes the input cursor. The
// portable input layer publishes the text through SetCommandObserver(); the
// title decides which command grammar receives it. If the observer is not yet
// installed, the event remains pending instead of being silently dropped.

#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "script_replay_clock.h"
#include "script_input_sequence.h"

#include <SDL3/SDL.h>

#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/virtual_key.h>

REXCVAR_DEFINE_STRING(input_json, "", "Input",
                      "JSON array of scripted pad inputs to play back on slot 0");
REXCVAR_DEFINE_BOOL(input_script_exclusive, false, "Input",
                    "Use only the scripted pad for a fixture run; requires a nonempty "
                    "script and excludes physical gamepad and keyboard input");
// Every run accepts the user's pad (owner's standing rule, 2026-10-20): when the real gamepad shows activity, the script stops injecting and lets the player drive; after a few idle
// seconds the script resumes. Both transitions are logged, so a takeover is visible in the run log rather than inferred.
REXCVAR_DEFINE_BOOL(input_script_yield_to_pad, true, "Input",
                    "Let the real gamepad take over from the input script: while a pad button is held or a stick is past the deadzone the script injects nothing (commands and marks "
                    "included), and injection resumes after input_script_yield_idle_ms of stillness.");
REXCVAR_DEFINE_UINT32(input_script_pad_deadzone, 8000, "Input", "Stick deflection (of 32767) that counts as the user driving the pad.");
REXCVAR_DEFINE_UINT32(input_script_yield_idle_ms, 3000, "Input", "How long the pad must be still before the input script resumes injecting.");

namespace thps::script_yield {
inline std::atomic<bool> g_yielded{false};
inline std::atomic<int64_t> g_resume_after_ms{0};

// Whether the real pad is being driven right now, as SDL reports it.
inline bool PadActive(std::uint32_t deadzone) {
  int count = 0;
  SDL_JoystickID* pads = SDL_GetGamepads(&count);
  bool active = false;
  for (int i = 0; i < count && !active; ++i) {
    SDL_Gamepad* pad = SDL_GetGamepadFromID(pads[i]);
    if (pad == nullptr) continue;
    for (int button = SDL_GAMEPAD_BUTTON_SOUTH; button < SDL_GAMEPAD_BUTTON_COUNT && !active; ++button)
      active = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(button));
    for (int axis = SDL_GAMEPAD_AXIS_LEFTX; axis <= SDL_GAMEPAD_AXIS_RIGHT_TRIGGER && !active; ++axis) {
      const int value = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(axis));
      active = std::abs(value) > int(deadzone);
    }
  }
  SDL_free(pads);
  return active;
}

// The script's gate: true while the user's pad owns the input.
inline bool ShouldYield(int64_t now_ms) {
  if (!REXCVAR_GET(input_script_yield_to_pad)) return false;
  if (PadActive(REXCVAR_GET(input_script_pad_deadzone))) {
    g_resume_after_ms.store(now_ms + int64_t(REXCVAR_GET(input_script_yield_idle_ms)), std::memory_order_relaxed);
    if (!g_yielded.exchange(true, std::memory_order_relaxed)) REXLOG_INFO("script-input: the pad is driving - script injection paused at {} ms", now_ms);
    return true;
  }
  if (g_yielded.load(std::memory_order_relaxed)) {
    if (now_ms < g_resume_after_ms.load(std::memory_order_relaxed)) return true;
    g_yielded.store(false, std::memory_order_relaxed);
    REXLOG_INFO("script-input: the pad is idle again - script injection resumed at {} ms", now_ms);
  }
  return false;
}
}  // namespace thps::script_yield

REXCVAR_DEFINE_BOOL(input_poll_clock, false, "Input",
                    "Drive the replay from a per-poll virtual clock instead of host wall time, "
                    "so every entry lands on the same guest frame in every run "
                    "(reproducible benchmarks)");
REXCVAR_DEFINE_INT32(input_poll_clock_after_ms, 18000, "Input",
                     "Wall-clock time on the INPUT timebase at which input_poll_clock hands "
                     "over from wall time to poll time. Must be after the fixture reaches "
                     "gameplay: menus stay on the wall clock because the poll rate is not "
                     "frame-locked while loading, and handing over early stretches the menu "
                     "inputs - at 12000 this fixture walked into the create-a-skater screen. "
                     "freeskate-fast marks 'gameplay' at 17065 ms, hence 18000. Note the input "
                     "timebase runs ~5.8 s ahead of the frames.csv clock");
REXCVAR_DEFINE_INT32(input_poll_hz, 120, "Input",
                     "Polls per virtual second for input_poll_clock. This title polls pad 0 "
                     "twice per rendered frame, so 120 makes the virtual clock match wall time "
                     "at a locked 60 fps");

REXCVAR_DEFINE_STRING(input_json_file, "", "Input",
                      "Path to a file holding the same JSON as --input_json");

namespace rexglue_script_input {

// The SDK's X_ERROR_* / X_STATUS_SUCCESS macros expand to casts naming the
// unqualified types, so alias them into this namespace.
using X_RESULT = rex::X_RESULT;
using X_STATUS = rex::X_STATUS;

// Shared zero for every timeline in the process, scripted or recorded: the
// first call, which Install()'s factory makes before it constructs a driver -
// i.e. when the runtime creates the input system, a few hundred ms into the
// process. Recording and replay therefore measure "t" from the same event,
// which is the whole reason a recording replays where it was recorded.
inline std::chrono::steady_clock::time_point Origin() {
  static const std::chrono::steady_clock::time_point t0 =
      std::chrono::steady_clock::now();
  return t0;
}

inline int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - Origin())
      .count();
}

// One absolute-time snapshot of pad slot 0 - the JSONL "s" line, and the unit
// both the recorder writes and the replay path holds between samples.
struct Sample {
  int64_t t_ms = 0;
  uint16_t buttons = 0;
  int16_t axes[4] = {0, 0, 0, 0};  // lx ly rx ry
  uint8_t triggers[2] = {0, 0};    // lt rt

  bool SameState(const Sample& o) const {
    return buttons == o.buttons && axes[0] == o.axes[0] && axes[1] == o.axes[1] &&
           axes[2] == o.axes[2] && axes[3] == o.axes[3] &&
           triggers[0] == o.triggers[0] && triggers[1] == o.triggers[1];
  }
  bool IsNeutral() const { return SameState(Sample{}); }
};

// A named moment on the shared timebase. Carries no pad state - it exists so
// that "this is where gameplay started" survives as data instead of as a
// number someone wrote down while watching.
struct Mark {
  int64_t t_ms = 0;
  std::string name;
};

struct Command {
  int64_t t_ms = 0;
  std::string text;
};

struct Keystroke {
  int64_t t_ms = 0;
  uint16_t virtual_key = 0;
  uint16_t flags = 0;
};

// Called once per mark, by whichever thread reached it. Arguments are the
// 1-based ordinal within the run, the sanitized name, and the mark's time on
// the shared input timebase. See the "mark observers" note at the top: this
// runs inline on a guest polling thread, so it must not block.
using MarkObserver =
    std::function<void(size_t ordinal, const std::string& name, int64_t t_ms)>;
using CommandObserver =
    std::function<void(size_t ordinal, const std::string& text, int64_t t_ms)>;
using PollObserver = std::function<void()>;
// Called on a guest state-poll thread. Read a bounded cached/proven state or
// post a request; never block, inject input or recursively poll the input API.
using ConditionObserver = std::function<bool(std::string_view)>;

namespace detail {

// One observer per process, guarded by a mutex that is only ever taken when a
// mark actually fires (a handful of times per run). The atomic is what the
// no-observer path pays: one acquire load, and only once a mark is due.
struct ObserverState {
  std::mutex mutex;
  MarkObserver fn;
  std::atomic<bool> present{false};
};

inline ObserverState& mark_observer() {
  static ObserverState state;
  return state;
}

struct CommandObserverState {
  std::mutex mutex;
  CommandObserver fn;
  std::atomic<bool> present{false};
};

inline CommandObserverState& command_observer() {
  static CommandObserverState state;
  return state;
}

struct ConditionObserverState {
  std::mutex mutex;
  ConditionObserver fn;
};

inline ConditionObserverState& condition_observer() {
  static ConditionObserverState state;
  return state;
}

}  // namespace detail

// Install (or, with an empty function, remove) the process mark observer.
// Removal is what shutdown needs: the observer captures app state that dies
// before the input system does.
inline void SetMarkObserver(MarkObserver fn) {
  detail::ObserverState& state = detail::mark_observer();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.fn = std::move(fn);
  state.present.store(bool(state.fn), std::memory_order_release);
}

// Fire the observer for one mark. Called by the replay driver when the clock
// reaches a mark, and by rexglue_input_record.h when a live F9 stamps one, so
// a mark means the same thing whether it is being recorded or replayed.
inline void NotifyMark(size_t ordinal, const std::string& name, int64_t t_ms) {
  detail::ObserverState& state = detail::mark_observer();
  if (!state.present.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.fn) state.fn(ordinal, name, t_ms);
}

inline void SetCommandObserver(CommandObserver fn) {
  detail::CommandObserverState& state = detail::command_observer();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.fn = std::move(fn);
  state.present.store(bool(state.fn), std::memory_order_release);
}

inline void SetConditionObserver(ConditionObserver fn) {
  auto& state = detail::condition_observer();
  std::lock_guard lock(state.mutex);
  state.fn = std::move(fn);
}

inline bool ObserveCondition(std::string_view condition) {
  auto& state = detail::condition_observer();
  std::lock_guard lock(state.mutex);
  return state.fn && state.fn(condition);
}

// False means there is no consumer yet. The driver deliberately does not
// claim the event in that case, so an early poll during startup cannot lose a
// command before the title's command layer is installed.
inline bool NotifyCommand(size_t ordinal, const std::string& command, int64_t t_ms) {
  detail::CommandObserverState& state = detail::command_observer();
  if (!state.present.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.fn) return false;
  state.fn(ordinal, command, t_ms);
  return true;
}

struct Effect {
  int64_t start_ms = 0;
  int64_t end_ms = 0;
  uint16_t buttons = 0;   // OR'd while active
  int axis = -1;          // 0=lx 1=ly 2=rx 3=ry, -1 none
  int16_t axis_value = 0;
  int trigger = -1;       // 0=lt 1=rt, -1 none
  uint8_t trigger_value = 0;
};

namespace detail {

inline uint16_t ButtonMask(const std::string& name) {
  using namespace rex::input;
  // A chord, "lb+rb": every named button held together for the entry's hold (the title's dismount, which also stops the camera recentring).
  // An unknown member makes the whole chord unknown.
  if (const auto plus = name.find('+'); plus != std::string::npos && plus > 0) {
    const uint16_t first = ButtonMask(name.substr(0, plus)), rest = ButtonMask(name.substr(plus + 1));
    return first && rest ? uint16_t(first | rest) : uint16_t(0);
  }
  if (name == "a") return X_INPUT_GAMEPAD_A;
  if (name == "b") return X_INPUT_GAMEPAD_B;
  if (name == "x") return X_INPUT_GAMEPAD_X;
  if (name == "y") return X_INPUT_GAMEPAD_Y;
  if (name == "start") return X_INPUT_GAMEPAD_START;
  if (name == "back") return X_INPUT_GAMEPAD_BACK;
  if (name == "lb") return X_INPUT_GAMEPAD_LEFT_SHOULDER;
  if (name == "rb") return X_INPUT_GAMEPAD_RIGHT_SHOULDER;
  if (name == "l3") return X_INPUT_GAMEPAD_LEFT_THUMB;
  if (name == "r3") return X_INPUT_GAMEPAD_RIGHT_THUMB;
  if (name == "up") return X_INPUT_GAMEPAD_DPAD_UP;
  if (name == "down") return X_INPUT_GAMEPAD_DPAD_DOWN;
  if (name == "left") return X_INPUT_GAMEPAD_DPAD_LEFT;
  if (name == "right") return X_INPUT_GAMEPAD_DPAD_RIGHT;
  if (name == "guide") return X_INPUT_GAMEPAD_GUIDE;
  return 0;
}

inline uint16_t ButtonVirtualKey(uint16_t button) {
  using rex::ui::VirtualKey;
  switch (button) {
    case rex::input::X_INPUT_GAMEPAD_A: return uint16_t(VirtualKey::kXInputPadA);
    case rex::input::X_INPUT_GAMEPAD_B: return uint16_t(VirtualKey::kXInputPadB);
    case rex::input::X_INPUT_GAMEPAD_X: return uint16_t(VirtualKey::kXInputPadX);
    case rex::input::X_INPUT_GAMEPAD_Y: return uint16_t(VirtualKey::kXInputPadY);
    case rex::input::X_INPUT_GAMEPAD_START: return uint16_t(VirtualKey::kXInputPadStart);
    case rex::input::X_INPUT_GAMEPAD_BACK: return uint16_t(VirtualKey::kXInputPadBack);
    case rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER: return uint16_t(VirtualKey::kXInputPadLShoulder);
    case rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER: return uint16_t(VirtualKey::kXInputPadRShoulder);
    case rex::input::X_INPUT_GAMEPAD_LEFT_THUMB: return uint16_t(VirtualKey::kXInputPadLThumbPress);
    case rex::input::X_INPUT_GAMEPAD_RIGHT_THUMB: return uint16_t(VirtualKey::kXInputPadRThumbPress);
#if defined(THPS_P8_SDK_UPSTREAM)
    case rex::input::X_INPUT_GAMEPAD_DPAD_UP: return uint16_t(VirtualKey::kXInputPadDPadUp);
    case rex::input::X_INPUT_GAMEPAD_DPAD_DOWN: return uint16_t(VirtualKey::kXInputPadDPadDown);
    case rex::input::X_INPUT_GAMEPAD_DPAD_LEFT: return uint16_t(VirtualKey::kXInputPadDPadLeft);
    case rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT: return uint16_t(VirtualKey::kXInputPadDPadRight);
#else
    case rex::input::X_INPUT_GAMEPAD_DPAD_UP: return uint16_t(VirtualKey::kXInputPadDpadUp);
    case rex::input::X_INPUT_GAMEPAD_DPAD_DOWN: return uint16_t(VirtualKey::kXInputPadDpadDown);
    case rex::input::X_INPUT_GAMEPAD_DPAD_LEFT: return uint16_t(VirtualKey::kXInputPadDpadLeft);
    case rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT: return uint16_t(VirtualKey::kXInputPadDpadRight);
#endif
    default: return 0;
  }
}

// Inverse of ButtonMask, for the recorder's human-readable "buttons" field.
// Bits with no name (the 360 pad leaves 0x0800 and 0x8?? unassigned) are
// dropped here and survive only in the authoritative "b" mask.
inline std::string ButtonNames(uint16_t mask) {
  static const std::pair<uint16_t, const char*> kNames[] = {
      {rex::input::X_INPUT_GAMEPAD_A, "a"},
      {rex::input::X_INPUT_GAMEPAD_B, "b"},
      {rex::input::X_INPUT_GAMEPAD_X, "x"},
      {rex::input::X_INPUT_GAMEPAD_Y, "y"},
      {rex::input::X_INPUT_GAMEPAD_START, "start"},
      {rex::input::X_INPUT_GAMEPAD_BACK, "back"},
      {rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER, "lb"},
      {rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER, "rb"},
      {rex::input::X_INPUT_GAMEPAD_LEFT_THUMB, "l3"},
      {rex::input::X_INPUT_GAMEPAD_RIGHT_THUMB, "r3"},
      {rex::input::X_INPUT_GAMEPAD_DPAD_UP, "up"},
      {rex::input::X_INPUT_GAMEPAD_DPAD_DOWN, "down"},
      {rex::input::X_INPUT_GAMEPAD_DPAD_LEFT, "left"},
      {rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT, "right"},
      {rex::input::X_INPUT_GAMEPAD_GUIDE, "guide"},
  };
  std::string out;
  for (const auto& [bit, name] : kNames) {
    if (!(mask & bit)) continue;
    if (!out.empty()) out.push_back(' ');
    out += name;
  }
  return out;
}

// Minimal parser for exactly this schema: an array of flat objects whose
// values are double-quoted strings or integers. Unknown keys are ignored;
// malformed input logs and yields an empty timeline rather than crashing.
struct FlatObject {
  std::vector<std::pair<std::string, std::string>> fields;
  const std::string* find(const char* k) const {
    for (auto& [key, val] : fields)
      if (key == k) return &val;
    return nullptr;
  }
};

inline bool ParseFlatJson(const std::string& text, std::vector<FlatObject>& out,
                          std::string& err) {
  size_t i = 0;
  auto skip = [&] { while (i < text.size() && std::isspace(uint8_t(text[i]))) ++i; };
  auto fail = [&](const char* what) {
    std::ostringstream os;
    os << what << " at offset " << i;
    err = os.str();
    return false;
  };
  skip();
  if (i >= text.size() || text[i] != '[') return fail("expected '['");
  ++i; skip();
  if (i < text.size() && text[i] == ']') return true;
  while (true) {
    skip();
    if (i >= text.size() || text[i] != '{') return fail("expected '{'");
    ++i;
    FlatObject obj;
    while (true) {
      skip();
      if (i < text.size() && text[i] == '}') { ++i; break; }
      if (i >= text.size() || text[i] != '"') return fail("expected key quote");
      size_t k0 = ++i;
      while (i < text.size() && text[i] != '"') ++i;
      if (i >= text.size()) return fail("unterminated key");
      std::string key = text.substr(k0, i - k0);
      ++i; skip();
      if (i >= text.size() || text[i] != ':') return fail("expected ':'");
      ++i; skip();
      std::string value;
      if (i < text.size() && text[i] == '"') {
        size_t v0 = ++i;
        while (i < text.size() && text[i] != '"') ++i;
        if (i >= text.size()) return fail("unterminated string");
        value = text.substr(v0, i - v0);
        ++i;
      } else {
        size_t v0 = i;
        if (i < text.size() && (text[i] == '-' || text[i] == '+')) ++i;
        while (i < text.size() && std::isdigit(uint8_t(text[i]))) ++i;
        if (i == v0) return fail("expected value");
        value = text.substr(v0, i - v0);
      }
      obj.fields.emplace_back(std::move(key), std::move(value));
      skip();
      if (i < text.size() && text[i] == ',') { ++i; continue; }
    }
    out.push_back(std::move(obj));
    skip();
    if (i < text.size() && text[i] == ',') { ++i; continue; }
    if (i < text.size() && text[i] == ']') return true;
    return fail("expected ',' or ']'");
  }
}

// Mark names end up inside a JSON string literal written by the recorder with
// snprintf and read back by a parser that has no escape handling, so the
// vocabulary is restricted at both ends rather than escaped: letters, digits,
// '_', '-' and '.'. Anything else becomes '_'. Shared with
// rexglue_input_record.h so a name cannot be written that cannot be read.
inline std::string SanitizeMarkName(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    out.push_back((std::isalnum(c) || c == '_' || c == '-' || c == '.')
                      ? char(c)
                      : '_');
  }
  if (out.empty()) out = "mark";
  if (out.size() > 64) out.resize(64);
  return out;
}

inline int64_t ToInt(const std::string* s, int64_t fallback) {
  if (!s) return fallback;
  try {
    return std::stoll(*s);
  } catch (...) {
    return fallback;
  }
}

inline std::vector<Effect> CompileTimeline(const std::string& text,
                                           std::vector<Mark>* marks,
                                           std::vector<Command>* commands,
                                           std::vector<Keystroke>* keystrokes) {
  std::vector<Effect> timeline;
  std::vector<FlatObject> objs;
  std::string err;
  if (!ParseFlatJson(text, objs, err)) {
    REXLOG_ERROR("script-input: bad --input_json ({}); ignoring script", err);
    return timeline;
  }
  int64_t cursor = 0;
  for (auto& obj : objs) {
    const std::string* action = obj.find("action");
    if (!action) continue;
    if (*action == "delay") {
      cursor += ToInt(obj.find("value"), 0);
      continue;
    }
    if (*action == "mark") {
      // Zero-duration: it names the cursor rather than occupying it, so a mark
      // between two entries does not shift the input that follows it.
      if (marks) {
        const std::string* at = obj.find("at");
        const std::string* value = obj.find("value");
        marks->push_back(Mark{at ? ToInt(at, cursor) : cursor,
                              SanitizeMarkName(value ? *value : "")});
      }
      continue;
    }
    if (*action == "command") {
      // Like a mark, a command names an instant rather than occupying one.
      if (commands) {
        const std::string* at = obj.find("at");
        const std::string* value = obj.find("value");
        if (!value || value->empty()) {
          REXLOG_WARN("script-input: ignoring empty command event");
        } else {
          commands->push_back(Command{at ? ToInt(at, cursor) : cursor, *value});
        }
      }
      continue;
    }
    Effect fx;
    int64_t hold = ToInt(obj.find("hold"), 150);
    const std::string* at = obj.find("at");
    fx.start_ms = at ? ToInt(at, cursor) : cursor;
    fx.end_ms = fx.start_ms + std::max<int64_t>(hold, 1);
    const std::string* value = obj.find("value");
    std::string v = value ? *value : "";
    std::transform(v.begin(), v.end(), v.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (*action == "button") {
      fx.buttons = ButtonMask(v);
      if (!fx.buttons) {
        REXLOG_WARN("script-input: unknown button '{}'", v);
        continue;
      }
      const uint16_t virtual_key = ButtonVirtualKey(fx.buttons);
      if (keystrokes && virtual_key) {
        keystrokes->push_back(Keystroke{fx.start_ms, virtual_key,
            rex::input::X_INPUT_KEYSTROKE_KEYDOWN});
        keystrokes->push_back(Keystroke{fx.end_ms, virtual_key,
            rex::input::X_INPUT_KEYSTROKE_KEYUP});
      }
    } else if (*action == "axis") {
      fx.axis = v == "lx" ? 0 : v == "ly" ? 1 : v == "rx" ? 2 : v == "ry" ? 3 : -1;
      if (fx.axis < 0) continue;
      fx.axis_value = int16_t(std::clamp<int64_t>(
          ToInt(obj.find("position"), 0), -32768, 32767));
    } else if (*action == "trigger") {
      fx.trigger = v == "lt" ? 0 : v == "rt" ? 1 : -1;
      if (fx.trigger < 0) continue;
      fx.trigger_value = uint8_t(std::clamp<int64_t>(
          ToInt(obj.find("position"), 255), 0, 255));
    } else {
      REXLOG_WARN("script-input: unknown action '{}'", *action);
      continue;
    }
    timeline.push_back(fx);
    if (!at) cursor = fx.end_ms;
  }
  return timeline;
}

// The JSONL half. Reuses ParseFlatJson by wrapping each line in the array
// brackets it expects, so both formats go through one tested parser.
inline bool ParseJsonlLine(const std::string& line, FlatObject& out) {
  std::vector<FlatObject> objs;
  std::string err;
  if (!ParseFlatJson("[" + line + "]", objs, err) || objs.size() != 1) {
    return false;
  }
  out = std::move(objs[0]);
  return true;
}

inline std::vector<Sample> ParseJsonl(const std::string& text,
                                      std::vector<Mark>* marks,
                                      std::vector<Command>* commands) {
  std::vector<Sample> samples;
  std::istringstream in(text);
  std::string line;
  size_t lineno = 0, bad = 0;
  bool saw_header = false;
  while (std::getline(in, line)) {
    ++lineno;
    // Tolerate CRLF and blank separators.
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty()) continue;
    FlatObject obj;
    if (!ParseJsonlLine(line, obj)) {
      // A truncated tail is the expected shape of a hard-killed recording:
      // note it and keep every complete line before it.
      ++bad;
      continue;
    }
    const std::string* type = obj.find("type");
    std::string t = type ? *type : "s";
    if (t == "header") {
      saw_header = true;
      int64_t version = ToInt(obj.find("version"), 1);
      if (version != 1) {
        REXLOG_WARN("script-input: recording format version {} is newer than this "
                    "build understands (1); reading it anyway",
                    version);
      }
      continue;
    }
    if (t == "end") continue;
    if (t == "mark") {
      if (marks) {
        const std::string* name = obj.find("name");
        marks->push_back(Mark{ToInt(obj.find("t"), 0),
                              SanitizeMarkName(name ? *name : "")});
      }
      continue;
    }
    if (t == "command") {
      if (commands) {
        const std::string* value = obj.find("value");
        if (!value) value = obj.find("command");
        if (!value || value->empty()) {
          REXLOG_WARN("script-input: ignoring empty command record on line {}", lineno);
        } else {
          commands->push_back(Command{ToInt(obj.find("t"), 0), *value});
        }
      }
      continue;
    }
    if (t != "s" && t != "sample") {
      REXLOG_WARN("script-input: unknown jsonl record type '{}' on line {}", t, lineno);
      continue;
    }
    Sample s;
    s.t_ms = ToInt(obj.find("t"), 0);
    const std::string* mask = obj.find("b");
    if (mask) {
      s.buttons = uint16_t(std::clamp<int64_t>(ToInt(mask, 0), 0, 0xFFFF));
    } else if (const std::string* names = obj.find("buttons")) {
      // Hand-edited line: names win when the machine mask was deleted.
      std::istringstream ns(*names);
      std::string name;
      while (ns >> name) {
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        uint16_t bit = ButtonMask(name);
        if (!bit) {
          REXLOG_WARN("script-input: unknown button '{}' on line {}", name, lineno);
          continue;
        }
        s.buttons |= bit;
      }
    }
    static const char* kAxisKeys[4] = {"lx", "ly", "rx", "ry"};
    for (int i = 0; i < 4; ++i) {
      s.axes[i] = int16_t(
          std::clamp<int64_t>(ToInt(obj.find(kAxisKeys[i]), 0), -32768, 32767));
    }
    s.triggers[0] = uint8_t(std::clamp<int64_t>(ToInt(obj.find("lt"), 0), 0, 255));
    s.triggers[1] = uint8_t(std::clamp<int64_t>(ToInt(obj.find("rt"), 0), 0, 255));
    samples.push_back(s);
  }
  if (!saw_header) {
    REXLOG_WARN("script-input: jsonl recording has no header line; assuming v1");
  }
  if (bad) {
    REXLOG_WARN("script-input: skipped {} malformed jsonl line(s) (a truncated "
                "tail is normal for a hard-killed recording)",
                bad);
  }
  std::stable_sort(samples.begin(), samples.end(),
                   [](const Sample& a, const Sample& b) { return a.t_ms < b.t_ms; });
  return samples;
}

}  // namespace detail

// What a loaded input file compiles to: an action timeline (the .json array
// format), a state track (the .jsonl recording format), or - if someone
// concatenates them - both, which merge exactly like two pads would.
struct Program {
  std::vector<Effect> timeline;
  std::vector<Sample> samples;
  std::vector<Mark> marks;
  std::vector<Command> commands;
  std::vector<Keystroke> keystrokes;
  std::vector<SequenceStep> sequence;
  bool sequence_mode = false;

  // Marks are annotation, not input: a file of nothing but marks is still
  // "no playable input" and says so, while the marks themselves still fire.
  bool empty() const {
    return timeline.empty() && samples.empty() &&
        std::none_of(sequence.begin(), sequence.end(), [](const auto& step) {
          return step.kind == SequenceStepKind::State;
        });
  }
  size_t action_count() const {
    return timeline.size() + static_cast<size_t>(std::count_if(
        sequence.begin(), sequence.end(), [](const auto& step) {
          return step.kind == SequenceStepKind::State;
        }));
  }
  int64_t end_ms() const {
    if (sequence_mode) {
      int64_t end = 0;
      for (const auto& step : sequence) {
        if (step.kind == SequenceStepKind::State ||
            step.kind == SequenceStepKind::Delay) end += step.duration_ms;
      }
      return end;
    }
    int64_t end = 0;
    for (const auto& fx : timeline) end = std::max(end, fx.end_ms);
    if (!samples.empty()) end = std::max(end, samples.back().t_ms);
    if (!marks.empty()) end = std::max(end, marks.back().t_ms);
    if (!commands.empty()) end = std::max(end, commands.back().t_ms);
    return end;
  }
};

inline void CompileSequence(const std::vector<detail::FlatObject>& objects,
                            Program& program) {
  program.sequence_mode = true;
  int64_t cursor = 0;
  const auto integer = [](const detail::FlatObject& object, const char* key,
                          int64_t fallback, int64_t minimum) {
    const auto* value = object.find(key);
    int64_t result = fallback;
    if (value) {
      try {
        size_t consumed = 0;
        result = std::stoll(*value, &consumed);
        if (consumed != value->size()) throw std::invalid_argument("trailing text");
      } catch (...) {
        throw std::runtime_error(std::string("script-input: invalid sequence ") + key);
      }
    }
    if (result < minimum)
      throw std::runtime_error(std::string("script-input: out-of-range sequence ") + key);
    return result;
  };
  for (const auto& object : objects) {
    if (object.find("at"))
      throw std::runtime_error("script-input: wait sequences cannot contain absolute 'at' times");
    const auto* action = object.find("action");
    const auto* value = object.find("value");
    if (!action) throw std::runtime_error("script-input: sequence entry lacks action");
    SequenceStep step;
    if (*action == "wait") {
      if (!value || (*value != "frontend" && *value != "skater" && *value != "pose_ready" &&
                     *value != "intro" && *value != "intro_movie" &&
                     *value != "mainmenu" && *value != "selectskater" &&
                     *value != "freeskateready"))
        throw std::runtime_error("script-input: unknown wait condition");
      step.kind = SequenceStepKind::Wait;
      step.value = *value;
      step.duration_ms = integer(object, "timeout", 0, 1);
    } else if (*action == "delay") {
      step.kind = SequenceStepKind::Delay;
      step.duration_ms = integer(object, "value", 0, 0);
    } else if (*action == "mark") {
      if (!value || value->empty()) throw std::runtime_error("script-input: empty sequence mark");
      step.kind = SequenceStepKind::Mark;
      step.value = detail::SanitizeMarkName(*value);
      program.marks.push_back({cursor, step.value});
      step.ordinal = program.marks.size();
    } else if (*action == "command") {
      if (!value || value->empty()) throw std::runtime_error("script-input: empty sequence command");
      step.kind = SequenceStepKind::Command;
      step.value = *value;
      program.commands.push_back({cursor, step.value});
      step.ordinal = program.commands.size();
    } else if (*action == "button" || *action == "axis" || *action == "trigger") {
      if (!value) throw std::runtime_error("script-input: sequence input lacks value");
      std::string name = *value;
      std::transform(name.begin(), name.end(), name.begin(),
                     [](unsigned char c) { return std::tolower(c); });
      step.kind = SequenceStepKind::State;
      step.duration_ms = integer(object, "hold", 150, 1);
      if (*action == "button") {
        step.pad.buttons = detail::ButtonMask(name);
        if (!step.pad.buttons) throw std::runtime_error("script-input: unknown sequence button");
        step.pad.virtual_key = detail::ButtonVirtualKey(step.pad.buttons);
      } else if (*action == "axis") {
        const int axis = name == "lx" ? 0 : name == "ly" ? 1 : name == "rx" ? 2 : name == "ry" ? 3 : -1;
        if (axis < 0) throw std::runtime_error("script-input: unknown sequence axis");
        step.pad.axes[axis] = static_cast<int16_t>(std::clamp<int64_t>(
            integer(object, "position", 0, -32768), -32768, 32767));
      } else {
        const int trigger = name == "lt" ? 0 : name == "rt" ? 1 : -1;
        if (trigger < 0) throw std::runtime_error("script-input: unknown sequence trigger");
        step.pad.triggers[trigger] = static_cast<uint8_t>(std::clamp<int64_t>(
            integer(object, "position", 255, 0), 0, 255));
      }
    } else {
      throw std::runtime_error("script-input: unsupported action in wait sequence");
    }
    if (step.kind == SequenceStepKind::Delay || step.kind == SequenceStepKind::State) {
      if (step.duration_ms > std::numeric_limits<int64_t>::max() - cursor)
        throw std::runtime_error("script-input: sequence duration overflow");
      cursor += step.duration_ms;
    }
    program.sequence.push_back(std::move(step));
  }
}

// Sniffs the format from the first non-space character: '[' is the action
// array, anything else is treated as JSONL.
inline Program Compile(const std::string& text) {
  Program program;
  size_t i = 0;
  while (i < text.size() && std::isspace(uint8_t(text[i]))) ++i;
  if (i < text.size() && text[i] == '[') {
    std::vector<detail::FlatObject> objects;
    std::string error;
    const bool parsed = detail::ParseFlatJson(text, objects, error);
    const bool sequence = parsed && std::any_of(objects.begin(), objects.end(),
        [](const auto& object) {
          const auto* action = object.find("action");
          return action && *action == "wait";
        });
    if (sequence) {
      CompileSequence(objects, program);
    } else {
      program.timeline = detail::CompileTimeline(text, &program.marks,
                                               &program.commands,
                                               &program.keystrokes);
    }
  } else if (i < text.size()) {
    program.samples = detail::ParseJsonl(text, &program.marks,
                                         &program.commands);
  }
  // The driver fires marks by walking a cursor forward, so they have to be in
  // time order regardless of where they sat in the file.
  std::stable_sort(program.marks.begin(), program.marks.end(),
                   [](const Mark& a, const Mark& b) { return a.t_ms < b.t_ms; });
  std::stable_sort(program.commands.begin(), program.commands.end(),
                   [](const Command& a, const Command& b) {
                     return a.t_ms < b.t_ms;
                   });
  std::stable_sort(program.keystrokes.begin(), program.keystrokes.end(),
                   [](const Keystroke& a, const Keystroke& b) {
                     return a.t_ms < b.t_ms;
                   });
  return program;
}

// What this process loaded and how far through it is. Published so a UI can
// read it without reaching into the driver, which lives inside the input
// system and is not addressable from the app.
//
// Fixture metadata is published once by Install() before the driver exists.
// Event counts are relaxed display counters; sequential progress is copied
// under its own mutex so readers see a complete step/wait/failure snapshot.
struct ReplayStatus {
  bool loaded = false;
  size_t actions = 0;
  size_t samples = 0;
  size_t marks_fired = 0;
  size_t commands_fired = 0;
  int64_t end_ms = 0;
  bool sequence_mode = false;
  SequenceStatus sequence;
  std::string source;
  const std::vector<Mark>* marks = nullptr;  // null unless loaded
  const std::vector<Command>* commands = nullptr;  // null unless loaded
};

namespace detail {

struct StatusState {
  std::atomic<bool> loaded{false};
  std::atomic<size_t> marks_fired{0};
  std::atomic<size_t> commands_fired{0};
  std::mutex sequence_mutex;
  SequenceStatus sequence;
  // Immutable once `loaded` is set.
  size_t actions = 0;
  size_t samples = 0;
  int64_t end_ms = 0;
  bool sequence_mode = false;
  std::string source;
  std::vector<Mark> marks;
  std::vector<Command> commands;
};

inline StatusState& status() {
  static StatusState s;
  return s;
}

}  // namespace detail

inline ReplayStatus GetStatus() {
  detail::StatusState& s = detail::status();
  ReplayStatus out;
  if (!s.loaded.load(std::memory_order_acquire)) return out;
  out.loaded = true;
  out.actions = s.actions;
  out.samples = s.samples;
  out.end_ms = s.end_ms;
  out.sequence_mode = s.sequence_mode;
  if (out.sequence_mode) {
    std::lock_guard lock(s.sequence_mutex);
    out.sequence = s.sequence;
  }
  out.source = s.source;
  out.marks = &s.marks;
  out.commands = &s.commands;
  out.marks_fired = s.marks_fired.load(std::memory_order_relaxed);
  out.commands_fired = s.commands_fired.load(std::memory_order_relaxed);
  return out;
}

class ScriptInputDriver : public rex::input::InputDriver {
 public:
  explicit ScriptInputDriver(Program program)
      : rex::input::InputDriver(nullptr, 0),
        program_(std::move(program)),
        t0_(Origin()),
        sequence_(program_.sequence) {}

  // Never called in practice: InputSystem::Setup() does not walk its drivers -
  // the SDK sets its own up before AddDriver. Install() logs what it loaded
  // instead, so a scripted or replayed run always leaves evidence in the log.
  rex::X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    rex::input::DeviceInfo info;
    info.id = kDeviceId;
    info.name = "THP8 scripted input";
    info.synthetic = true;
    out.push_back(std::move(info));
  }

  rex::X_RESULT GetDeviceCapabilities(
      rex::input::DeviceId id, uint32_t /*flags*/,
      rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (id != kDeviceId) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->gamepad.buttons = 0xFFFF;
      out_caps->gamepad.left_trigger = 0xFF;
      out_caps->gamepad.right_trigger = 0xFF;
      out_caps->gamepad.thumb_lx = int16_t(0xFFFFu);
      out_caps->gamepad.thumb_ly = int16_t(0xFFFFu);
      out_caps->gamepad.thumb_rx = int16_t(0xFFFFu);
      out_caps->gamepad.thumb_ry = int16_t(0xFFFFu);
    }
    return X_ERROR_SUCCESS;
  }

  rex::X_RESULT GetDeviceState(
      rex::input::DeviceId id,
      rex::input::X_INPUT_STATE* out_state) override {
    if (id != kDeviceId) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (!out_state) return X_ERROR_SUCCESS;
    if (program_.sequence_mode) return GetSequenceState(out_state);
    // The replay clock. Two of them, and which one runs decides whether a
    // measured run is reproducible.
    //
    // Wall clock (default): entries fire at host steady_clock times. A press
    // therefore lands on guest frame N or N+1 depending on sub-frame
    // alignment, and in this title a one-frame difference in an ollie ends the
    // run somewhere else entirely. Measured: two runs of the same fixture,
    // same binary, same flags, tracked to within 1% through t=15 s and then
    // diverged to a 2.6x difference in draw calls per frame by t=25 s, which
    // dragged effective fps from 59.9 to 41.3 and read exactly like a
    // performance regression.
    //
    // Poll clock (input_poll_clock=true): entries fire on a virtual clock that
    // advances one tick per GetState poll. The guest polls pad 0 exactly twice
    // per rendered frame in gameplay (measured: a flat 120 polls/s against
    // 60 fps, and a rate that tracks frames rather than wall time during
    // loading), so this pins every entry to a fixed guest frame. The same
    // fixture then applies the same input on the same frame regardless of how
    // fast the host ran.
    const ReplayClockSample clock = ReadClock(true);
    const uint64_t poll_index = clock.polls;
    const int64_t now = clock.time_ms;
    const bool poll_clock = REXCVAR_GET(input_poll_clock);
    // The user's pad wins: while it is being driven the script injects nothing at all (no buttons, axes, commands or marks).
    const bool yielded_to_pad = thps::script_yield::ShouldYield(now);
    if (clock.engaged_now) {
      REXLOG_INFO("script-input: poll clock engaged at {} ms, poll {}", now, poll_index);
    }
    {
      static std::atomic<int64_t> next_report{1000};
      int64_t due = next_report.load(std::memory_order_relaxed);
      if (now >= due &&
          next_report.compare_exchange_strong(due, now + 1000, std::memory_order_relaxed)) {
        static std::atomic<uint64_t> last_n{0};
        const uint64_t previous = last_n.exchange(poll_index,
                                                  std::memory_order_relaxed);
        REXLOG_INFO("script-input: {} GetState polls in the last second ({} total, {} clock)",
                    poll_index - previous, poll_index, poll_clock ? "poll" : "wall");
      }
    }
    // Commands are posted before marks at the same timestamp. A fixture that
    // needs the guest-side effect to precede a screenshot should still leave a
    // few presented frames between the two: command callbacks may defer work
    // to the guest frame pump.
    if (!yielded_to_pad) {
      FireDueCommands(now);
      FireDueMarks(now);
    }
    uint16_t buttons = 0;
    int16_t axes[4] = {0, 0, 0, 0};
    uint8_t triggers[2] = {0, 0};
    for (const auto& fx : program_.timeline) {
      if (now < fx.start_ms || now >= fx.end_ms) continue;
      buttons |= fx.buttons;
      if (fx.axis >= 0 &&
          std::abs(int(fx.axis_value)) >= std::abs(int(axes[fx.axis]))) {
        axes[fx.axis] = fx.axis_value;
      }
      if (fx.trigger >= 0) {
        triggers[fx.trigger] = std::max(triggers[fx.trigger], fx.trigger_value);
      }
    }
    // A state track holds each sample until the next one. Binary search rather
    // than a cached cursor: GetState is polled from guest threads and a
    // stateless lookup needs no lock to stay correct. Before the first sample
    // the pad is neutral; after the last it holds - the recorder writes a
    // neutral sample at close so a complete recording ends with hands off.
    if (!program_.samples.empty()) {
      auto it = std::upper_bound(program_.samples.begin(), program_.samples.end(), now,
                                 [](int64_t t, const Sample& s) { return t < s.t_ms; });
      if (it != program_.samples.begin()) {
        const Sample& s = *(it - 1);
        buttons |= s.buttons;
        for (int i = 0; i < 4; ++i) {
          if (std::abs(int(s.axes[i])) >= std::abs(int(axes[i]))) axes[i] = s.axes[i];
        }
        triggers[0] = std::max(triggers[0], s.triggers[0]);
        triggers[1] = std::max(triggers[1], s.triggers[1]);
      }
    }
    // The user's pad wins: while it is being driven the script's state is neutral, so a takeover is never fought by the script.
    if (yielded_to_pad) {
      buttons = 0;
      axes[0] = axes[1] = axes[2] = axes[3] = 0;
      triggers[0] = triggers[1] = 0;
    }
    std::memset(out_state, 0, sizeof(*out_state));
    // Coarse monotonic packet id; changes at least every 8 ms, which is finer
    // than any scripted transition worth observing.
    out_state->packet_number = uint32_t(now / 8 + 1);
    out_state->gamepad.buttons = buttons;
    out_state->gamepad.thumb_lx = axes[0];
    out_state->gamepad.thumb_ly = axes[1];
    out_state->gamepad.thumb_rx = axes[2];
    out_state->gamepad.thumb_ry = axes[3];
    out_state->gamepad.left_trigger = triggers[0];
    out_state->gamepad.right_trigger = triggers[1];
    return X_ERROR_SUCCESS;
  }

  rex::X_RESULT SetDeviceVibration(
      rex::input::DeviceId id,
      rex::input::X_INPUT_VIBRATION* /*vibration*/) override {
    return id == kDeviceId ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }

  rex::X_RESULT GetDeviceKeystroke(
      rex::input::DeviceId id, uint32_t /*flags*/,
      rex::input::X_INPUT_KEYSTROKE* out) override {
    if (id != kDeviceId) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (program_.sequence_mode) {
      // Reading key edges is deliberately side-effect-free for the sequence
      // clock. Only states actually offered to the guest enqueue these edges.
      std::lock_guard lock(sequence_mutex_);
      if (sequence_keys_.empty()) return X_ERROR_EMPTY;
      const auto key = sequence_keys_.front();
      sequence_keys_.pop_front();
      if (out) {
        std::memset(out, 0, sizeof(*out));
        out->virtual_key = key.virtual_key;
        out->flags = key.flags;
        out->user_index = 0;
      }
      return X_ERROR_SUCCESS;
    }
    // Keystrokes share the pad/command/mark clock. A guest which polls this
    // API during a slow frame must not fast-forward events using wall time.
    const int64_t now = ReadClock(false).time_ms;
    FireDueCommands(now);
    FireDueMarks(now);
    size_t next = next_keystroke_.load(std::memory_order_relaxed);
    while (next < program_.keystrokes.size() &&
           now >= program_.keystrokes[next].t_ms) {
      if (!next_keystroke_.compare_exchange_weak(
              next, next + 1, std::memory_order_relaxed)) {
        continue;
      }
      if (out) {
        std::memset(out, 0, sizeof(*out));
        out->virtual_key = program_.keystrokes[next].virtual_key;
        out->flags = program_.keystrokes[next].flags;
        out->user_index = 0;
      }
      return X_ERROR_SUCCESS;
    }
    return X_ERROR_EMPTY;
  }

 private:
  static constexpr rex::input::DeviceId kDeviceId =
      static_cast<rex::input::DeviceId>(0x5448503853435250ull);

  int64_t WallMs() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0_)
                             .count();
  }

  ReplayClockSample ReadClock(bool advance_poll) {
    return replay_clock_.Sample(WallMs(), advance_poll,
        {.poll_clock = REXCVAR_GET(input_poll_clock),
         .handover_ms = REXCVAR_GET(input_poll_clock_after_ms),
         .polls_per_second = REXCVAR_GET(input_poll_hz)});
  }

  rex::X_RESULT GetSequenceState(rex::input::X_INPUT_STATE* out_state) {
    std::lock_guard lock(sequence_mutex_);
    const bool was_completed = sequence_.status().completed;
    const auto clock = ReadClock(true);
    if (clock.engaged_now)
      REXLOG_INFO("script-input: poll clock engaged at {} ms, poll {}", clock.time_ms, clock.polls);
    const auto result = sequence_.Poll(WallMs(), clock.time_ms, &ObserveCondition,
        detail::command_observer().present.load(std::memory_order_acquire));
    const auto now = result.status.logical_time_ms;
    if (result.pressed_key)
      sequence_keys_.push_back({now, result.pressed_key, rex::input::X_INPUT_KEYSTROKE_KEYDOWN});
    if (result.released_key)
      sequence_keys_.push_back({now, result.released_key, rex::input::X_INPUT_KEYSTROKE_KEYUP});
    {
      auto& status = detail::status();
      std::lock_guard status_lock(status.sequence_mutex);
      status.sequence = result.status;
    }
    if (result.wait_started)
      REXLOG_INFO("script-input: wait-start condition={} t={}ms", result.wait_condition, now);
    if (result.wait_ready)
      REXLOG_INFO("script-input: wait-ready condition={} elapsed={}ms t={}ms",
                  result.wait_condition, result.wait_elapsed_ms, now);
    if (result.wait_timeout)
      REXLOG_ERROR("script-input: wait-timeout condition={} elapsed={}ms t={}ms; sequence aborted",
                   result.wait_condition, result.wait_elapsed_ms, now);
    if (result.control) {
      const auto& event = *result.control;
      if (event.kind == SequenceStepKind::Command) {
        if (NotifyCommand(event.ordinal, event.value, now)) {
          REXLOG_INFO("script-input: command {} t={}ms: {}", event.ordinal, now, event.value);
          detail::status().commands_fired.fetch_add(1, std::memory_order_relaxed);
        } else {
          REXLOG_WARN("script-input: sequence command lost its observer during shutdown");
        }
      } else {
        REXLOG_INFO("script-input: mark '{}' t={}ms", event.value, now);
        detail::status().marks_fired.fetch_add(1, std::memory_order_relaxed);
        NotifyMark(event.ordinal, event.value, now);
      }
    }
    if (result.status.completed && !was_completed)
      REXLOG_INFO("script-input: sequence-complete t={}ms polls={}", now, clock.polls);
    std::memset(out_state, 0, sizeof(*out_state));
    out_state->packet_number = static_cast<uint32_t>(clock.polls);
    out_state->gamepad.buttons = result.pad.buttons;
    out_state->gamepad.thumb_lx = result.pad.axes[0];
    out_state->gamepad.thumb_ly = result.pad.axes[1];
    out_state->gamepad.thumb_rx = result.pad.axes[2];
    out_state->gamepad.thumb_ry = result.pad.axes[3];
    out_state->gamepad.left_trigger = result.pad.triggers[0];
    out_state->gamepad.right_trigger = result.pad.triggers[1];
    return X_ERROR_SUCCESS;
  }

  void FireDueCommands(int64_t now) {
    const auto& commands = program_.commands;
    size_t next = next_command_.load(std::memory_order_relaxed);
    while (next < commands.size() && now >= commands[next].t_ms) {
      // Do not claim an event until a consumer exists. OnPostSetup installs the
      // title observer; this closes the startup race without moving execution
      // onto the input thread permanently.
      if (!detail::command_observer().present.load(std::memory_order_acquire)) {
        bool expected = false;
        if (command_observer_warned_.compare_exchange_strong(
                expected, true, std::memory_order_relaxed)) {
          REXLOG_WARN("script-input: command due at {}ms but no command observer "
                      "is installed; keeping it pending", commands[next].t_ms);
        }
        return;
      }
      if (next_command_.compare_exchange_weak(next, next + 1,
                                              std::memory_order_relaxed)) {
        if (!NotifyCommand(next + 1, commands[next].text, commands[next].t_ms)) {
          // Observer removal raced the claim. This only happens during
          // shutdown; make the loss explicit rather than pretending it ran.
          REXLOG_WARN("script-input: command {} lost its observer during shutdown",
                      next + 1);
        } else {
          REXLOG_INFO("script-input: command {} t={}ms: {}", next + 1,
                      commands[next].t_ms, commands[next].text);
          detail::status().commands_fired.fetch_add(1,
                                                    std::memory_order_relaxed);
        }
        ++next;
      }
    }
  }

  // Logs every mark whose time has passed, exactly once each. GetState is
  // polled from several guest threads with no lock, so the cursor is claimed
  // with a CAS: whichever thread wins the slot is the one that logs it, and a
  // mark can therefore never be doubled or dropped. With no marks loaded this
  // is one relaxed load against a size and nothing else.
  void FireDueMarks(int64_t now) {
    const auto& marks = program_.marks;
    size_t next = next_mark_.load(std::memory_order_relaxed);
    while (next < marks.size() && now >= marks[next].t_ms) {
      // On success the CAS leaves `next` alone, so it still names the mark
      // this thread just claimed; on failure it reloads `next` and the loop
      // re-tests against the winner's progress.
      if (next_mark_.compare_exchange_weak(next, next + 1,
                                           std::memory_order_relaxed)) {
        REXLOG_INFO("script-input: mark '{}' t={}ms", marks[next].name,
                    marks[next].t_ms);
        detail::status().marks_fired.fetch_add(1, std::memory_order_relaxed);
        // Ordinal is the mark's position in the file, not a count of what has
        // fired, so the Nth mark of a fixture carries the same number in every
        // replay of it - which is what lets two runs' artefacts be paired.
        NotifyMark(next + 1, marks[next].name, marks[next].t_ms);
        ++next;
      }
    }
  }

  Program program_;
  std::chrono::steady_clock::time_point t0_;
  ScriptReplayClock replay_clock_;
  std::mutex sequence_mutex_;
  ScriptInputSequence sequence_;
  std::deque<Keystroke> sequence_keys_;
  std::atomic<size_t> next_mark_{0};
  std::atomic<size_t> next_command_{0};
  std::atomic<size_t> next_keystroke_{0};
  std::atomic<bool> command_observer_warned_{false};
};

// A side-effect-only driver. InputSystem calls every driver and merges only
// successful states, so DEVICE_NOT_CONNECTED makes this invisible to the pad
// while still providing a known guest input thread for bounded observer work.
class PollObserverDriver : public rex::input::InputDriver {
 public:
  explicit PollObserverDriver(PollObserver observer)
      : rex::input::InputDriver(nullptr, 0), observer_(std::move(observer)) {}

  rex::X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    rex::input::DeviceInfo info;
    info.id = kDeviceId;
    info.name = "THP8 guest-thread observer";
    info.synthetic = true;
    out.push_back(std::move(info));
  }

  rex::X_RESULT GetDeviceCapabilities(
      rex::input::DeviceId, uint32_t,
      rex::input::X_INPUT_CAPABILITIES*) override {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  rex::X_RESULT GetDeviceState(
      rex::input::DeviceId id, rex::input::X_INPUT_STATE*) override {
    if (id == kDeviceId && observer_) observer_();
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  rex::X_RESULT SetDeviceVibration(
      rex::input::DeviceId, rex::input::X_INPUT_VIBRATION*) override {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  rex::X_RESULT GetDeviceKeystroke(
      rex::input::DeviceId, uint32_t,
      rex::input::X_INPUT_KEYSTROKE*) override {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

 private:
  static constexpr rex::input::DeviceId kDeviceId =
      static_cast<rex::input::DeviceId>(0x544850384F425356ull);
  PollObserver observer_;
};

// Reads --input_json / --input_json_file into raw text. Empty when neither is
// set. Shared with rexglue_input_record.h, which needs the same answer to
// decide whether a recording run also has a script to play.
inline std::string LoadScriptText() {
  std::string script = REXCVAR_QUERY(std::string, input_json);
  std::string script_file = REXCVAR_QUERY(std::string, input_json_file);
  if (script.empty() && !script_file.empty()) {
    std::ifstream in(script_file);
    if (in) {
      std::ostringstream buf;
      buf << in.rdbuf();
      script = buf.str();
    } else {
      REXLOG_ERROR("script-input: cannot read --input_json_file={}", script_file);
    }
  }
  return script;
}

// Compiles --input_json / --input_json_file into the scripted driver, logs what it loaded and publishes the status
// the debug panel reads. Null when no script is set. Throws on an exclusive run whose script is unusable.
inline std::unique_ptr<rex::input::InputDriver> LoadScriptDriver(const std::string& script, bool exclusive) {
  if (script.empty()) return nullptr;
  Program program = Compile(script);
  if (exclusive && program.empty() && program.marks.empty() &&
      program.commands.empty() && program.keystrokes.empty() &&
      program.sequence.empty()) {
    throw std::runtime_error(
        "script-input: exclusive script contains no usable events");
  }
  std::string source = REXCVAR_QUERY(std::string, input_json_file);
  if (source.empty()) source = "--input_json";
  if (program.empty() && !program.sequence_mode) {
    REXLOG_ERROR("script-input: {} produced no playable input; slot 0 is idle",
                 source);
  } else {
    REXLOG_INFO("script-input: playing {} actions + {} recorded samples + {} "
                "commands over {} ms on slot 0, from {}",
                program.action_count(), program.samples.size(),
                program.commands.size(), program.end_ms(), source);
  }
  if (program.sequence_mode)
    REXLOG_INFO("script-input: state-aware sequence; steps={} logical-duration={}ms; waits use host time",
                program.sequence.size(), program.end_ms());
#if defined(THPS_P8_SDK_UPSTREAM)
  // Upstream's input system makes keystrokes from pad edges itself (rex::hid::InputSystem::GetKeystroke); a
  // driver has no keystroke call, so a script's explicit keystroke entries cannot be played.
  if (!program.keystrokes.empty())
    REXLOG_WARN("script-input: {} explicit keystroke entries are not played on the upstream SDK (pad edges still make "
                "keystrokes)", program.keystrokes.size());
#endif
  // Listed up front as well as fired in place, so a run's phase boundaries
  // are readable from the log without waiting for the run to reach them.
  if (!program.marks.empty()) {
    std::string listed;
    for (const auto& mark : program.marks) {
      if (!listed.empty()) listed += ", ";
      listed += mark.name + "@" + std::to_string(mark.t_ms) + "ms";
    }
    REXLOG_INFO("script-input: {} mark(s): {}", program.marks.size(), listed);
  }
  {
    detail::StatusState& s = detail::status();
    s.actions = program.action_count();
    s.samples = program.samples.size();
    s.end_ms = program.end_ms();
    s.sequence_mode = program.sequence_mode;
    s.source = source;
    s.marks = program.marks;
    s.commands = program.commands;
    s.loaded.store(true, std::memory_order_release);
  }
  return std::make_unique<ScriptInputDriver>(std::move(program));
}

inline std::unique_ptr<rex::input::InputDriver> MakePollObserverDriver(PollObserver observer) {
  return observer ? std::make_unique<PollObserverDriver>(std::move(observer)) : nullptr;
}

#if !defined(THPS_P8_SDK_UPSTREAM)
// Wraps config.input_factory so the scripted driver is registered alongside
// the default drivers when --input_json/--input_json_file is set. An optional
// poll observer is appended after scripted input; without either feature this
// returns the original factory untouched.
inline void Install(rex::RuntimeConfig& config, PollObserver poll_observer = {}) {
  auto prev = config.input_factory;
  config.input_factory =
      [prev, poll_observer = std::move(poll_observer)](
          bool tool_mode) -> std::unique_ptr<rex::system::IInputSystem> {
    // Pin the shared timebase before any driver exists, so a scripted timeline
    // and a recording taken in the same run agree on t=0.
    (void)Origin();
    std::string script = LoadScriptText();
    const bool exclusive = REXCVAR_GET(input_script_exclusive);
    if (exclusive && script.empty()) {
      throw std::runtime_error(
          "script-input: exclusive mode requires a readable nonempty script");
    }
    if (script.empty() && !poll_observer) {
      return prev ? prev(tool_mode)
                  : rex::input::CreateDefaultInputSystem(tool_mode);
    }
    // Build the concrete default system so AddDriver is reachable without
    // touching the SDK. If a custom factory was installed upstream we cannot
    // safely extend it; the script wins and says so.
    if (prev && !script.empty()) {
      REXLOG_WARN("script-input: replacing custom input_factory for scripted run");
    }
    auto system = exclusive
        ? std::make_unique<rex::input::InputSystem>(nullptr)
        : rex::input::CreateDefaultInputSystem(tool_mode);
    if (exclusive) {
      system->SetDeviceAssignment(std::make_unique<rex::input::SlotAssignment>());
      REXLOG_INFO("script-input: exclusive fixture input; physical pads and keyboard excluded");
    }
    if (auto driver = LoadScriptDriver(script, exclusive)) system->AddDriver(std::move(driver));
    if (poll_observer) {
      system->AddDriver(std::make_unique<PollObserverDriver>(poll_observer));
    }
    return system;
  };
}
#endif

}  // namespace rexglue_script_input
