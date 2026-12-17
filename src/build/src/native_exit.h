// Native exit: a QUIT TO DESKTOP row in the title's Options page and the in-game pause OPTIONS page, with a retail-style
// confirmation dialog; QUIT ends the process through the same orderly stop as SIGTERM.
//
// Retail has no quit command, so the row and dialog are a few authored QB scripts (native_exit_qb.h, generated)
// parsed from guest memory by the title's own QB parser the first time an options page
// is built. They use only the retail menu primitives the stock pages use. The host does three things:
//   * after the title's RunScript of ui_create_mainoptions / ui_create_pauseoptions returns, it runs the matching
//     append script. The script puts the row directly above the page's DONE row (DONE stays last, every other row keeps
//     its place) and only when the page has none (the guest's own screenelementexists), so the row is there once per
//     page instance whatever the host saw of earlier pages; the pause variant adds nothing in the frontend, where the
//     shared options state is the title's OPTIONS > GAME SETTINGS sub-page;
//   * it watches the menu event seam for pad_choose / pad_start on the dialog's QUIT button and asks the app for the
//     orderly stop once;
//   * nothing else: CANCEL and Back are QB-only (close the dialog, focus back on the row).
// The controller below is the host logic without the guest: the title bridge supplies GuestOps.
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>

namespace thps::native_exit {

inline constexpr std::uint32_t kMainOptionsCreateScript = 0xA70D9A1Du;   // ui_create_mainoptions (UIstate_mainoptions)
inline constexpr std::uint32_t kPauseOptionsCreateScript = 0x8075D1AAu;  // ui_create_pauseoptions (uistate_pauseoptions)
inline constexpr std::uint32_t kPadChooseEvent = 0x1E3E253Bu;
inline constexpr std::uint32_t kPadStartEvent = 0x2E6EF8E7u;
inline constexpr std::uint32_t kPadBackEvent = 0x7EE0FD2Au;
inline constexpr std::uint32_t kNoButtonId = 0xDAC597B0u;               // the dialog's CANCEL button (retail no_button)
inline constexpr std::uint32_t kDialogVerticalMenu = 0x57074860u;       // dialog_box_vmenu (Back on any dialog)

// One symbol-table entry as the title's QB parser left it (global table at 0x8274A4B4, chained by key & 0x7FFF).
struct SymbolLookup {
  enum class State : std::uint8_t { Missing, Found, Unreadable };
  State state = State::Missing;
  std::uint8_t type = 0;      // 7 = script
  std::uint32_t node = 0;     // the entry's guest address (the parser links entries in place in the QB buffer)
};
inline constexpr std::uint8_t kScriptSymbolType = 7;

// The guest side. `frame` is the running hook's guest call frame, valid only during the call.
struct GuestOps {
  void* context = nullptr;
  SymbolLookup (*lookup)(void* context, std::uint32_t key) = nullptr;
  // Copies native_exit_qb.h's bytes into a guest allocation that is never freed and parses them in place; returns the
  // buffer's guest address, nullopt when the parse could not be run.
  std::optional<std::uint32_t> (*parse)(void* context, void* frame) = nullptr;
  bool (*run_script)(void* context, void* frame, std::uint32_t script) = nullptr;
};

struct HostOps {
  void* context = nullptr;
  // The orderly stop (the SIGTERM path). True when one is on its way.
  bool (*request_stop)(void* context) = nullptr;
  void (*log)(void* context, const char* line) = nullptr;
};

enum class Registration : std::uint8_t { NotAttempted, Registered, Refused };

struct Snapshot {
  bool enabled = false;
  Registration registration = Registration::NotAttempted;
  std::uint32_t main_options_appends = 0;
  std::uint32_t pause_options_appends = 0;
  std::uint32_t append_failures = 0;
  std::uint32_t dialogs_opened = 0;
  std::uint32_t cancels = 0;
  std::uint32_t confirms = 0;
  std::uint32_t stop_requests = 0;
  std::uint32_t stop_refusals = 0;
};

// True for the RunScript keys and menu events the bridges hand to the controller (cheap, no lock).
[[nodiscard]] bool IsWatchedScript(std::uint32_t script) noexcept;
[[nodiscard]] bool IsWatchedEvent(std::uint32_t event, std::uint32_t target) noexcept;

class Controller {
 public:
  // Called once by the app before the title runs. Disabled (the cvar off) the controller never touches the guest.
  void Configure(bool enabled, const HostOps& host) noexcept;

  // After the title's RunScript of `script` returned, on the guest thread that ran it.
  void AfterScript(std::uint32_t script, void* frame, const GuestOps& guest) noexcept;

  // After the title's menu event dispatch for (event, target).
  void AfterEvent(std::uint32_t event, std::uint32_t target) noexcept;

  [[nodiscard]] Snapshot snapshot() const noexcept;

 private:
  bool RegisterLocked(void* frame, const GuestOps& guest) noexcept;
  void Log(const char* line) const noexcept;

  mutable std::mutex mutex_;
  HostOps host_{};
  Snapshot state_{};
  bool dialog_open_ = false;
  bool stop_requested_ = false;
};

Controller& Instance() noexcept;

}  // namespace thps::native_exit
