// The v1 launcher's navigation core (plan §2.2/§2.3, milestone M2).
//
// Pure: no RmlUi, no SDL, no clock of its own. It owns *where the player is*
// (setup step or section, a stack of pushed screens, a stack of modals), what
// Back means there, the tab ring, the focus each pusher gets back, and the
// abstract button actions a screen offers (which launcher_prompts turns into
// glyphs and words).
//
// Two rules are enforced here rather than left to each screen:
//   * Back is never destructive. It pops, closes, or opens a confirmation;
//     the only thing it can ever "do" is ask. Confirming is a separate,
//     explicit ResolveModal(true) that Back can never produce.
//   * A modal traps the whole input domain: while one is open nothing beneath
//     it (tabs, pushes, Back) changes.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace thps {

enum class NavSection : std::uint8_t { Play = 0, Settings, Profiles, Help };
inline constexpr std::size_t kNavSectionCount = 4;

enum class NavSetupStep : std::uint8_t { Welcome = 0, ChooseDisc, Copy };

enum class NavPushed : std::uint8_t {
  SupportReport = 0,
  Licences,
  ProfileDetail,
  DiscBrowser,
  ShaderReview,
  HelpTopic,  // Help > controls and "what does this do"
  Files,           // Help > Where are my files?
  Troubleshooting, // Help > Troubleshooting
};

enum class NavModal : std::uint8_t {
  StopCopying = 0,
  SwitchProfile,
  StopGame,
  ResetSettings,
  LaunchProblem,
  ShaderConsent,
  ValuePicker,  // Settings: pick one value of a row from a list
  StopPreparing,  // the graphics preparation is running; B asks, never stops
  QuitLauncher,   // "Not now" on the welcome step asks before it leaves
  RemoveOldGraphics,  // Where are my files? > Old graphics files: Remove asks first
};

// Recovery is the pre-title settings incident: no tabs, nothing to
// push, and Back is not a way out of it.
enum class NavMode : std::uint8_t { Setup = 0, Shell, Recovery };

// Every distinct screen the prompt bar can describe.
enum class NavScreenId : std::uint8_t {
  SetupWelcome = 0,
  SetupChooseDisc,
  SetupCopy,
  Play,
  Settings,
  Profiles,
  Help,
  SupportReport,
  Licences,
  ProfileDetail,
  DiscBrowser,
  ShaderReview,
  Modal,
  HelpTopic,
  Recovery,
  Files,
  Troubleshooting,
};
inline constexpr std::size_t kNavScreenCount = 17;

// What the focused element is, for the prompt bar (plan §2.3).
enum class PromptRole : std::uint8_t {
  Button = 0,
  RowCycle,
  RowToggle,
  ListItem,
  Scroller,
  ModalSafe,
  ModalDanger,
};
inline constexpr std::size_t kPromptRoleCount = 7;

// Physical inputs a prompt can name. launcher_prompts draws them.
enum class PromptButton : std::uint8_t {
  A = 0,
  B,
  X,
  Y,
  LB,
  RB,
  DpadHorizontal,  // change a value
  RightStick,      // scroll
};

// What a prompt says. launcher_prompts maps each to a catalog key.
enum class PromptLabel : std::uint8_t {
  Select = 0,
  Open,
  Toggle,
  Confirm,
  Cancel,
  Back,
  Quit,
  QuitAgain,
  StopCopying,
  Change,
  Reset,
  Help,
  Details,
  Scroll,
  Sections,
};

struct PromptAction {
  PromptButton button = PromptButton::A;
  PromptLabel label = PromptLabel::Select;
  // LB and RB are one prompt ("LB RB  Sections"); the second button rides here.
  std::optional<PromptButton> pair;

  friend bool operator==(const PromptAction&, const PromptAction&) = default;
};

enum class NavEvent : std::uint8_t {
  None = 0,
  SectionChanged,
  ScreenPushed,
  ScreenPopped,
  ModalOpened,
  ModalClosed,
  SetupStepChanged,
  QuitArmed,
  QuitConfirmed,
  PageStep,
};

struct NavResult {
  NavEvent event = NavEvent::None;
  // The focus id the adapter should restore (empty: use the screen's initial
  // focus). Set for SectionChanged / ScreenPopped / ModalClosed.
  std::string focus;
  std::optional<NavModal> modal;  // ModalOpened / ModalClosed
  bool confirmed = false;         // ModalClosed: true only from ResolveModal(true)
  int page_delta = 0;             // PageStep: -1 / +1

  friend bool operator==(const NavResult&, const NavResult&) = default;
};

class LauncherNavigation final {
 public:
  // A second B within this window of an armed first B quits the launcher.
  static constexpr std::int64_t kQuitWindowMs = 2000;
  static constexpr std::size_t kMaxDepth = 8;

  void EnterSetup(NavSetupStep step = NavSetupStep::Welcome);
  void EnterShell(NavSection section = NavSection::Play);
  void EnterRecovery();
  void SetSetupStep(NavSetupStep step);

  // Sections can be absent (Profiles when no catalog); the ring skips them.
  // Play is always available.
  void SetSectionAvailable(NavSection section, bool available);
  [[nodiscard]] bool SectionAvailable(NavSection section) const;

  // The three semantic inputs. `now_ms` is any monotonic millisecond clock.
  [[nodiscard]] NavResult Back(std::int64_t now_ms,
                               const std::string& current_focus = {});
  // LB (-1) / RB (+1). In the shell root: moves the ring. In a pushed screen:
  // a page step for the screen to interpret. In setup or under a modal: nothing.
  [[nodiscard]] NavResult TabStep(int delta, const std::string& current_focus);
  [[nodiscard]] NavResult SelectSection(NavSection section,
                                        const std::string& current_focus);

  [[nodiscard]] NavResult Push(NavPushed screen,
                               const std::string& pusher_focus);
  [[nodiscard]] NavResult OpenModal(NavModal modal,
                                    const std::string& pusher_focus);
  // Closes the top modal. `confirmed` is the player's explicit A on the
  // danger choice; the adapter then performs the action the modal named.
  [[nodiscard]] NavResult ResolveModal(bool confirmed);

  // Any input other than Back disarms the double-B quit.
  void NoteOtherInput();
  [[nodiscard]] bool quit_armed(std::int64_t now_ms) const;

  [[nodiscard]] NavMode mode() const { return mode_; }
  [[nodiscard]] NavSetupStep setup_step() const { return step_; }
  [[nodiscard]] NavSection section() const { return section_; }
  [[nodiscard]] std::size_t pushed_depth() const { return pushed_.size(); }
  [[nodiscard]] std::size_t modal_depth() const { return modals_.size(); }
  [[nodiscard]] std::optional<NavModal> modal() const;
  [[nodiscard]] std::optional<NavPushed> top_pushed() const;
  [[nodiscard]] NavScreenId screen() const;
  // True when LB/RB would move the section ring right now.
  [[nodiscard]] bool tabs_active() const;

 private:
  struct Frame {
    std::string focus;  // what the pusher had focused
  };

  NavMode mode_ = NavMode::Shell;
  NavSetupStep step_ = NavSetupStep::Welcome;
  NavSection section_ = NavSection::Play;
  std::array<bool, kNavSectionCount> available_{true, true, true, true};
  std::array<std::string, kNavSectionCount> section_focus_;
  std::vector<NavPushed> pushed_;
  std::vector<Frame> pushed_frames_;
  std::vector<NavModal> modals_;
  std::vector<Frame> modal_frames_;
  std::optional<std::int64_t> quit_armed_at_;
};

[[nodiscard]] const char* NavSectionName(NavSection section) noexcept;
[[nodiscard]] const char* NavModalName(NavModal modal) noexcept;
[[nodiscard]] const char* NavScreenName(NavScreenId screen) noexcept;

// The buttons a screen offers for a focused element role, in prompt-bar order.
// Pure data: the same list is rendered for every input source. `quit_armed`
// swaps the Back prompt for "press again to quit" on the screens where Back
// is the double-press quit.
[[nodiscard]] std::vector<PromptAction> PromptActionsFor(NavScreenId screen,
                                                         PromptRole role,
                                                         bool quit_armed);

// True when B on this screen would quit (rather than go back or ask).
[[nodiscard]] bool BackQuits(NavScreenId screen) noexcept;

}  // namespace thps
