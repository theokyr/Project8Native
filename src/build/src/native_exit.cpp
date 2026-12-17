#include "native_exit.h"

#include "native_exit_qb.h"

#include <cstdio>

namespace thps::native_exit {

bool IsWatchedScript(std::uint32_t script) noexcept {
  return script == kMainOptionsCreateScript || script == kPauseOptionsCreateScript;
}

bool IsWatchedEvent(std::uint32_t event, std::uint32_t target) noexcept {
  const bool choose = event == kPadChooseEvent || event == kPadStartEvent;
  return (choose && (target == kQuitButtonId || target == kRowId || target == kNoButtonId)) ||
         (event == kPadBackEvent && target == kDialogVerticalMenu);
}

void Controller::Configure(bool enabled, const HostOps& host) noexcept {
  std::lock_guard lock(mutex_);
  host_ = host;
  state_ = {};
  state_.enabled = enabled;
  dialog_open_ = false;
  stop_requested_ = false;
}

void Controller::Log(const char* line) const noexcept {
  if (host_.log) host_.log(host_.context, line);
}

bool Controller::RegisterLocked(void* frame, const GuestOps& guest) noexcept {
  if (state_.registration == Registration::Registered) return true;
  if (state_.registration == Registration::Refused) return false;
  // One attempt per process: the parser relocates the buffer in place and links its entries into the live table, so a
  // second parse of anything is never safe. Every failure below leaves the feature off for this run.
  state_.registration = Registration::Refused;
  if (!guest.lookup || !guest.parse || !guest.run_script) {
    Log("native-exit: guest calls unavailable; no row this run");
    return false;
  }
  for (const std::uint32_t key : kAuthoredScripts) {
    if (guest.lookup(guest.context, key).state != SymbolLookup::State::Missing) {
      char line[96];
      std::snprintf(line, sizeof line, "native-exit: symbol %08X already defined or unreadable; no row this run", key);
      Log(line);
      return false;
    }
  }
  const auto buffer = guest.parse(guest.context, frame);
  if (!buffer) {
    Log("native-exit: QB parse did not run; no row this run");
    return false;
  }
  const std::uint32_t end = *buffer + static_cast<std::uint32_t>(kQb.size());
  for (const std::uint32_t key : kAuthoredScripts) {
    const auto found = guest.lookup(guest.context, key);
    if (found.state != SymbolLookup::State::Found || found.type != kScriptSymbolType || found.node < *buffer ||
        found.node >= end) {
      char line[112];
      std::snprintf(line, sizeof line, "native-exit: script %08X not registered after the parse (state=%u type=%u); no row this run",
                    key, static_cast<unsigned>(found.state), static_cast<unsigned>(found.type));
      Log(line);
      return false;
    }
  }
  state_.registration = Registration::Registered;
  char line[96];
  std::snprintf(line, sizeof line, "native-exit: %zu scripts registered from %zu bytes at %08X", kAuthoredScripts.size(),
                kQb.size(), *buffer);
  Log(line);
  return true;
}

void Controller::AfterScript(std::uint32_t script, void* frame, const GuestOps& guest) noexcept {
  if (!IsWatchedScript(script)) return;
  std::lock_guard lock(mutex_);
  if (!state_.enabled || stop_requested_ || !RegisterLocked(frame, guest)) return;
  const bool main = script == kMainOptionsCreateScript;
  // A new page closes whatever dialog the last one had.
  dialog_open_ = false;
  const bool ran = guest.run_script(guest.context, frame, main ? kAppendRowScript : kAppendPauseRowScript);
  if (!ran) {
    ++state_.append_failures;
    Log("native-exit: append script call failed");
    return;
  }
  ++(main ? state_.main_options_appends : state_.pause_options_appends);
  char line[80];
  std::snprintf(line, sizeof line, "native-exit: %s page built; row append ran",
                main ? "title OPTIONS" : "shared OPTIONS");
  Log(line);
}

void Controller::AfterEvent(std::uint32_t event, std::uint32_t target) noexcept {
  if (!IsWatchedEvent(event, target)) return;
  std::lock_guard lock(mutex_);
  if (!state_.enabled || state_.registration != Registration::Registered) return;
  const bool choose = event == kPadChooseEvent || event == kPadStartEvent;
  if (choose && target == kRowId) {
    dialog_open_ = true;
    ++state_.dialogs_opened;
    Log("native-exit: QUIT TO DESKTOP chosen; confirmation open");
    return;
  }
  if (choose && target == kQuitButtonId) {
    // The button exists only inside this dialog, so its event is the player's QUIT whatever else was observed.
    dialog_open_ = false;
    ++state_.confirms;
    if (stop_requested_) return;
    if (host_.request_stop && host_.request_stop(host_.context)) {
      stop_requested_ = true;
      ++state_.stop_requests;
      Log("native-exit: QUIT confirmed; orderly stop requested");
    } else {
      ++state_.stop_refusals;
      Log("native-exit: QUIT confirmed but the orderly stop is unavailable; the game keeps running");
    }
    return;
  }
  // CANCEL (retail no_button) and Back on a dialog are shared with every retail dialog: count them only for ours.
  if (dialog_open_) {
    dialog_open_ = false;
    ++state_.cancels;
    Log("native-exit: confirmation canceled");
  }
}

Snapshot Controller::snapshot() const noexcept {
  std::lock_guard lock(mutex_);
  return state_;
}

Controller& Instance() noexcept {
  static Controller controller;
  return controller;
}

}  // namespace thps::native_exit
