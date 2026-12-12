#include "launcher_navigation.h"

#include <utility>

namespace thps {
namespace {

constexpr std::size_t Index(NavSection section) {
  return static_cast<std::size_t>(section);
}

bool IsSectionScreen(NavScreenId screen) {
  return screen == NavScreenId::Play || screen == NavScreenId::Settings ||
         screen == NavScreenId::Profiles || screen == NavScreenId::Help;
}

}  // namespace

void LauncherNavigation::EnterSetup(NavSetupStep step) {
  mode_ = NavMode::Setup;
  step_ = step;
  pushed_.clear();
  pushed_frames_.clear();
  modals_.clear();
  modal_frames_.clear();
  quit_armed_at_.reset();
}

void LauncherNavigation::EnterShell(NavSection section) {
  mode_ = NavMode::Shell;
  section_ = SectionAvailable(section) ? section : NavSection::Play;
  pushed_.clear();
  pushed_frames_.clear();
  modals_.clear();
  modal_frames_.clear();
  quit_armed_at_.reset();
}

void LauncherNavigation::EnterRecovery() {
  mode_ = NavMode::Recovery;
  pushed_.clear();
  pushed_frames_.clear();
  modals_.clear();
  modal_frames_.clear();
  quit_armed_at_.reset();
}

void LauncherNavigation::SetSetupStep(NavSetupStep step) {
  if (mode_ != NavMode::Setup) return;
  step_ = step;
  quit_armed_at_.reset();
}

void LauncherNavigation::SetSectionAvailable(NavSection section,
                                             bool available) {
  if (section == NavSection::Play) return;  // Play is the root; always there
  available_[Index(section)] = available;
  if (!available && section_ == section) section_ = NavSection::Play;
}

bool LauncherNavigation::SectionAvailable(NavSection section) const {
  return available_[Index(section)];
}

std::optional<NavModal> LauncherNavigation::modal() const {
  if (modals_.empty()) return std::nullopt;
  return modals_.back();
}

std::optional<NavPushed> LauncherNavigation::top_pushed() const {
  if (pushed_.empty()) return std::nullopt;
  return pushed_.back();
}

bool LauncherNavigation::tabs_active() const {
  return mode_ == NavMode::Shell && modals_.empty() && pushed_.empty();
}

NavScreenId LauncherNavigation::screen() const {
  if (!modals_.empty()) return NavScreenId::Modal;
  if (mode_ == NavMode::Recovery) return NavScreenId::Recovery;
  if (mode_ == NavMode::Setup) {
    switch (step_) {
      case NavSetupStep::Welcome: return NavScreenId::SetupWelcome;
      case NavSetupStep::ChooseDisc: return NavScreenId::SetupChooseDisc;
      case NavSetupStep::Copy: return NavScreenId::SetupCopy;
    }
    return NavScreenId::SetupWelcome;
  }
  if (!pushed_.empty()) {
    switch (pushed_.back()) {
      case NavPushed::SupportReport: return NavScreenId::SupportReport;
      case NavPushed::Licences: return NavScreenId::Licences;
      case NavPushed::ProfileDetail: return NavScreenId::ProfileDetail;
      case NavPushed::DiscBrowser: return NavScreenId::DiscBrowser;
      case NavPushed::ShaderReview: return NavScreenId::ShaderReview;
      case NavPushed::HelpTopic: return NavScreenId::HelpTopic;
      case NavPushed::Files: return NavScreenId::Files;
      case NavPushed::Troubleshooting: return NavScreenId::Troubleshooting;
    }
  }
  switch (section_) {
    case NavSection::Play: return NavScreenId::Play;
    case NavSection::Settings: return NavScreenId::Settings;
    case NavSection::Profiles: return NavScreenId::Profiles;
    case NavSection::Help: return NavScreenId::Help;
  }
  return NavScreenId::Play;
}

bool LauncherNavigation::quit_armed(std::int64_t now_ms) const {
  return quit_armed_at_ && now_ms - *quit_armed_at_ <= kQuitWindowMs &&
         now_ms >= *quit_armed_at_;
}

void LauncherNavigation::NoteOtherInput() { quit_armed_at_.reset(); }

NavResult LauncherNavigation::Back(std::int64_t now_ms,
                                   const std::string& current_focus) {
  // 1. A modal owns Back: it cancels the modal and nothing else.
  if (!modals_.empty()) {
    quit_armed_at_.reset();
    return ResolveModal(false);
  }
  // 1b. The settings incident is not something B can leave: the adapter shows
  //     "choose an option" instead.
  if (mode_ == NavMode::Recovery) return {};
  // 2. A pushed screen pops, restoring what the pusher had focused.
  if (!pushed_.empty()) {
    quit_armed_at_.reset();
    NavResult result{NavEvent::ScreenPopped, std::move(pushed_frames_.back().focus)};
    pushed_.pop_back();
    pushed_frames_.pop_back();
    return result;
  }
  // 3. Setup: the copy asks first; the earlier steps go back; the first quits.
  if (mode_ == NavMode::Setup) {
    if (step_ == NavSetupStep::Copy) {
      quit_armed_at_.reset();
      return OpenModal(NavModal::StopCopying, current_focus);
    }
    if (step_ == NavSetupStep::ChooseDisc) {
      quit_armed_at_.reset();
      step_ = NavSetupStep::Welcome;
      return {NavEvent::SetupStepChanged, {}};
    }
  } else if (section_ != NavSection::Play) {
    // 4. A non-Play section goes home to Play.
    quit_armed_at_.reset();
    return SelectSection(NavSection::Play, current_focus);
  }
  // 5. The root: the first B arms, a second inside the window quits.
  if (quit_armed(now_ms)) {
    quit_armed_at_.reset();
    return {NavEvent::QuitConfirmed, {}};
  }
  quit_armed_at_ = now_ms;
  return {NavEvent::QuitArmed, {}};
}

NavResult LauncherNavigation::SelectSection(NavSection section,
                                            const std::string& current_focus) {
  if (!tabs_active() || section == section_ || !SectionAvailable(section))
    return {};
  quit_armed_at_.reset();
  section_focus_[Index(section_)] = current_focus;
  section_ = section;
  return {NavEvent::SectionChanged, section_focus_[Index(section_)]};
}

NavResult LauncherNavigation::TabStep(int delta,
                                      const std::string& current_focus) {
  if (delta != -1 && delta != 1) return {};
  if (mode_ == NavMode::Shell && modals_.empty() && !pushed_.empty()) {
    quit_armed_at_.reset();
    NavResult result;
    result.event = NavEvent::PageStep;
    result.page_delta = delta;
    return result;
  }
  if (!tabs_active()) return {};
  // Walk the ring, skipping absent sections; at most one full lap.
  int index = static_cast<int>(section_);
  for (std::size_t tried = 0; tried < kNavSectionCount; ++tried) {
    index = (index + delta + static_cast<int>(kNavSectionCount)) %
            static_cast<int>(kNavSectionCount);
    const auto candidate = static_cast<NavSection>(index);
    if (candidate == section_) break;
    if (SectionAvailable(candidate))
      return SelectSection(candidate, current_focus);
  }
  return {};
}

NavResult LauncherNavigation::Push(NavPushed screen,
                                   const std::string& pusher_focus) {
  if (mode_ != NavMode::Shell || !modals_.empty() || pushed_.size() >= kMaxDepth)
    return {};
  quit_armed_at_.reset();
  pushed_.push_back(screen);
  pushed_frames_.push_back({pusher_focus});
  return {NavEvent::ScreenPushed, {}};
}

NavResult LauncherNavigation::OpenModal(NavModal modal,
                                        const std::string& pusher_focus) {
  if (modals_.size() >= kMaxDepth) return {};
  if (!modals_.empty() && modals_.back() == modal) return {};
  quit_armed_at_.reset();
  modals_.push_back(modal);
  modal_frames_.push_back({pusher_focus});
  NavResult result;
  result.event = NavEvent::ModalOpened;
  result.modal = modal;
  return result;
}

NavResult LauncherNavigation::ResolveModal(bool confirmed) {
  if (modals_.empty()) return {};
  NavResult result;
  result.event = NavEvent::ModalClosed;
  result.modal = modals_.back();
  result.confirmed = confirmed;
  result.focus = std::move(modal_frames_.back().focus);
  modals_.pop_back();
  modal_frames_.pop_back();
  return result;
}

const char* NavSectionName(NavSection section) noexcept {
  switch (section) {
    case NavSection::Play: return "play";
    case NavSection::Settings: return "settings";
    case NavSection::Profiles: return "profiles";
    case NavSection::Help: return "help";
  }
  return "?";
}

const char* NavModalName(NavModal modal) noexcept {
  switch (modal) {
    case NavModal::StopCopying: return "stop_copying";
    case NavModal::SwitchProfile: return "switch_profile";
    case NavModal::StopGame: return "stop_game";
    case NavModal::ResetSettings: return "reset_settings";
    case NavModal::LaunchProblem: return "launch_problem";
    case NavModal::ShaderConsent: return "shader_consent";
    case NavModal::StopPreparing: return "stop_preparing";
    case NavModal::ValuePicker: return "value_picker";
    case NavModal::QuitLauncher: return "quit_launcher";
    case NavModal::RemoveOldGraphics: return "remove_old_graphics";
  }
  return "?";
}

const char* NavScreenName(NavScreenId screen) noexcept {
  switch (screen) {
    case NavScreenId::SetupWelcome: return "setup_welcome";
    case NavScreenId::SetupChooseDisc: return "setup_choose_disc";
    case NavScreenId::SetupCopy: return "setup_copy";
    case NavScreenId::Play: return "play";
    case NavScreenId::Settings: return "settings";
    case NavScreenId::Profiles: return "profiles";
    case NavScreenId::Help: return "help";
    case NavScreenId::SupportReport: return "support_report";
    case NavScreenId::Licences: return "licences";
    case NavScreenId::ProfileDetail: return "profile_detail";
    case NavScreenId::DiscBrowser: return "disc_browser";
    case NavScreenId::ShaderReview: return "shader_review";
    case NavScreenId::Modal: return "modal";
    case NavScreenId::HelpTopic: return "help_topic";
    case NavScreenId::Recovery: return "recovery";
    case NavScreenId::Files: return "files";
    case NavScreenId::Troubleshooting: return "troubleshooting";
  }
  return "?";
}

bool BackQuits(NavScreenId screen) noexcept {
  return screen == NavScreenId::Play || screen == NavScreenId::SetupWelcome;
}

std::vector<PromptAction> PromptActionsFor(NavScreenId screen, PromptRole role,
                                           bool quit_armed) {
  std::vector<PromptAction> actions;
  if (screen == NavScreenId::Modal) {
    // A modal is a closed question: A answers the focused choice, B always
    // means "no, leave things as they were".
    const bool danger = role == PromptRole::ModalDanger;
    actions.push_back({PromptButton::A,
                       danger ? PromptLabel::Confirm : PromptLabel::Select,
                       std::nullopt});
    actions.push_back({PromptButton::B, PromptLabel::Cancel, std::nullopt});
    return actions;
  }

  if (screen == NavScreenId::Recovery) {
    // One recommended action, Y opens the technical details. B is not offered:
    // there is nothing to go back to before settings are resolved.
    actions.push_back({PromptButton::A, PromptLabel::Select, std::nullopt});
    actions.push_back({PromptButton::Y, PromptLabel::Details, std::nullopt});
    return actions;
  }

  switch (role) {
    case PromptRole::Button:
    case PromptRole::ModalSafe:
    case PromptRole::ModalDanger:
      actions.push_back({PromptButton::A, PromptLabel::Select, std::nullopt});
      break;
    case PromptRole::RowCycle:
      actions.push_back({PromptButton::DpadHorizontal, PromptLabel::Change,
                         std::nullopt});
      actions.push_back({PromptButton::A, PromptLabel::Open, std::nullopt});
      break;
    case PromptRole::RowToggle:
      actions.push_back({PromptButton::A, PromptLabel::Toggle, std::nullopt});
      break;
    case PromptRole::ListItem:
      actions.push_back({PromptButton::A, PromptLabel::Open, std::nullopt});
      break;
    case PromptRole::Scroller:
      actions.push_back({PromptButton::RightStick, PromptLabel::Scroll,
                         std::nullopt});
      break;
  }

  const bool value_row =
      role == PromptRole::RowCycle || role == PromptRole::RowToggle;
  if (screen == NavScreenId::Settings && value_row) {
    actions.push_back({PromptButton::X, PromptLabel::Reset, std::nullopt});
    actions.push_back({PromptButton::Y, PromptLabel::Help, std::nullopt});
  }
  // Profiles and Help explain themselves on Y.
  if (screen == NavScreenId::Profiles || screen == NavScreenId::Help)
    actions.push_back({PromptButton::Y, PromptLabel::Help, std::nullopt});

  if (IsSectionScreen(screen))
    actions.push_back({PromptButton::LB, PromptLabel::Sections,
                       PromptButton::RB});

  PromptLabel back = PromptLabel::Back;
  if (BackQuits(screen))
    back = quit_armed ? PromptLabel::QuitAgain : PromptLabel::Quit;
  else if (screen == NavScreenId::SetupCopy)
    back = PromptLabel::StopCopying;
  actions.push_back({PromptButton::B, back, std::nullopt});
  return actions;
}

}  // namespace thps
