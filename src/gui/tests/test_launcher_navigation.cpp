#include "../src/launcher_navigation.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "launcher_navigation_test: " << message << '\n';
    std::exit(1);
  }
}

using namespace thps;

void ShellStartsOnPlayAndTabsWrap() {
  LauncherNavigation nav;
  nav.EnterShell();
  Check(nav.screen() == NavScreenId::Play && nav.tabs_active(),
        "the shell opens on Play with the ring active");

  const NavSection forward[] = {NavSection::Settings, NavSection::Profiles,
                                NavSection::Help, NavSection::Play};
  for (const NavSection expected : forward) {
    const NavResult r = nav.TabStep(+1, "tab_x");
    Check(r.event == NavEvent::SectionChanged && nav.section() == expected,
          "RB walks Play > Settings > Profiles > Help and wraps to Play");
  }
  const NavResult back = nav.TabStep(-1, "tab_play");
  Check(back.event == NavEvent::SectionChanged &&
            nav.section() == NavSection::Help,
        "LB from Play wraps to Help");
  Check(nav.TabStep(0, "").event == NavEvent::None &&
            nav.TabStep(2, "").event == NavEvent::None,
        "only +/-1 steps exist");
}

void UnavailableSectionsAreSkipped() {
  LauncherNavigation nav;
  nav.EnterShell();
  nav.SetSectionAvailable(NavSection::Profiles, false);
  Check(!nav.SectionAvailable(NavSection::Profiles), "profiles hidden");
  (void)nav.TabStep(+1, "");
  (void)nav.TabStep(+1, "");
  Check(nav.section() == NavSection::Help, "RB skips an absent Profiles tab");
  (void)nav.TabStep(-1, "");
  Check(nav.section() == NavSection::Settings, "LB skips it too");
  Check(nav.SelectSection(NavSection::Profiles, "").event == NavEvent::None,
        "an absent section cannot be selected directly");
  nav.SetSectionAvailable(NavSection::Play, false);
  Check(nav.SectionAvailable(NavSection::Play), "Play can never be removed");

  LauncherNavigation lone;
  lone.EnterShell();
  for (const NavSection s :
       {NavSection::Settings, NavSection::Profiles, NavSection::Help})
    lone.SetSectionAvailable(s, false);
  Check(lone.TabStep(+1, "").event == NavEvent::None &&
            lone.TabStep(-1, "").event == NavEvent::None,
        "a ring of one has nowhere to go");

  LauncherNavigation vanish;
  vanish.EnterShell(NavSection::Profiles);
  vanish.SetSectionAvailable(NavSection::Profiles, false);
  Check(vanish.section() == NavSection::Play,
        "losing the current section returns to Play");
}

void PushPopRestoresFocus() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Help);
  Check(nav.Push(NavPushed::SupportReport, "help_support").event ==
            NavEvent::ScreenPushed &&
            nav.screen() == NavScreenId::SupportReport &&
            nav.pushed_depth() == 1 && !nav.tabs_active(),
        "a pushed screen replaces the section and disables the ring");
  Check(nav.Push(NavPushed::Licences, "report_save").event ==
            NavEvent::ScreenPushed && nav.pushed_depth() == 2,
        "pushes stack");

  NavResult r = nav.Back(0);
  Check(r.event == NavEvent::ScreenPopped && r.focus == "report_save" &&
            nav.screen() == NavScreenId::SupportReport,
        "B pops one screen and restores the pusher's focus");
  r = nav.Back(0);
  Check(r.event == NavEvent::ScreenPopped && r.focus == "help_support" &&
            nav.screen() == NavScreenId::Help && nav.tabs_active(),
        "the second pop lands back on the section it came from");
}

void PushedScreensPageWithBumpers() {
  LauncherNavigation nav;
  nav.EnterShell();
  (void)nav.Push(NavPushed::Licences, "x");
  NavResult r = nav.TabStep(+1, "");
  Check(r.event == NavEvent::PageStep && r.page_delta == 1 &&
            nav.screen() == NavScreenId::Licences,
        "RB in a pushed screen is a page step, not a section change");
  r = nav.TabStep(-1, "");
  Check(r.event == NavEvent::PageStep && r.page_delta == -1, "LB pages back");
}

void ModalTrapsEverythingBeneathIt() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Settings);
  Check(nav.OpenModal(NavModal::ResetSettings, "row_3").event ==
            NavEvent::ModalOpened &&
            nav.screen() == NavScreenId::Modal,
        "a modal takes the screen");
  Check(nav.TabStep(+1, "").event == NavEvent::None &&
            nav.TabStep(-1, "").event == NavEvent::None &&
            nav.section() == NavSection::Settings,
        "bumpers do nothing under a modal");
  Check(nav.SelectSection(NavSection::Help, "").event == NavEvent::None,
        "a tab click cannot reach through a modal");
  Check(nav.Push(NavPushed::Licences, "").event == NavEvent::None &&
            nav.pushed_depth() == 0,
        "nothing can be pushed under a modal");
  Check(nav.OpenModal(NavModal::ResetSettings, "").event == NavEvent::None &&
            nav.modal_depth() == 1,
        "the same modal does not stack on itself");

  const NavResult r = nav.Back(0);
  Check(r.event == NavEvent::ModalClosed && !r.confirmed &&
            r.modal == NavModal::ResetSettings && r.focus == "row_3" &&
            nav.screen() == NavScreenId::Settings,
        "B closes the modal as a cancel and restores focus; the screen "
        "beneath is untouched");
}

void ModalsStackAndUnwindOneAtATime() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Profiles);
  (void)nav.Push(NavPushed::ProfileDetail, "p1");
  (void)nav.OpenModal(NavModal::SwitchProfile, "switch");
  (void)nav.OpenModal(NavModal::LaunchProblem, "inner");
  Check(nav.modal_depth() == 2 && nav.modal() == NavModal::LaunchProblem,
        "modals stack");
  NavResult r = nav.Back(0);
  Check(r.event == NavEvent::ModalClosed && r.modal == NavModal::LaunchProblem &&
            nav.modal() == NavModal::SwitchProfile && nav.pushed_depth() == 1,
        "B unwinds only the top modal");
  r = nav.Back(0);
  Check(r.event == NavEvent::ModalClosed && nav.pushed_depth() == 1 &&
            nav.screen() == NavScreenId::ProfileDetail,
        "and then the next, never the pushed screen beneath");
  r = nav.Back(0);
  Check(r.event == NavEvent::ScreenPopped, "only then does B pop the screen");
}

void ModalDepthIsBounded() {
  LauncherNavigation nav;
  nav.EnterShell();
  const NavModal kinds[] = {NavModal::StopCopying,   NavModal::SwitchProfile,
                            NavModal::StopGame,      NavModal::ResetSettings,
                            NavModal::LaunchProblem, NavModal::ShaderConsent};
  for (std::size_t i = 0; i < 20; ++i)
    (void)nav.OpenModal(kinds[i % 6], "");
  Check(nav.modal_depth() <= LauncherNavigation::kMaxDepth,
        "a runaway modal loop cannot grow the stack without bound");
}

void BackIsNeverDestructive() {
  // Setup > Copy: B must ask, never answer.
  LauncherNavigation nav;
  nav.EnterSetup(NavSetupStep::Copy);
  NavResult r = nav.Back(0, "cancel_extract");
  Check(r.event == NavEvent::ModalOpened && r.modal == NavModal::StopCopying &&
            !r.confirmed && nav.screen() == NavScreenId::Modal,
        "B during the disc copy opens the Stop-copying confirmation");
  // Back again is a cancel of that question, not a confirmation of it.
  r = nav.Back(1);
  Check(r.event == NavEvent::ModalClosed && !r.confirmed &&
            r.modal == NavModal::StopCopying && r.focus == "cancel_extract" &&
            nav.setup_step() == NavSetupStep::Copy,
        "B on the confirmation keeps copying and returns focus to Cancel");

  // No sequence of Back presses can ever produce a confirmation.
  for (const NavMode mode : {NavMode::Setup, NavMode::Shell}) {
    LauncherNavigation sweep;
    if (mode == NavMode::Setup)
      sweep.EnterSetup(NavSetupStep::Copy);
    else
      sweep.EnterShell(NavSection::Settings);
    (void)sweep.OpenModal(NavModal::StopGame, "g");
    (void)sweep.OpenModal(NavModal::ResetSettings, "r");
    for (std::int64_t t = 0; t < 40; ++t) {
      const NavResult each = sweep.Back(t * 10);
      Check(!each.confirmed, "Back never confirms a modal");
      Check(each.event != NavEvent::QuitConfirmed || sweep.modal_depth() == 0,
            "Back cannot quit while a modal is open");
    }
  }

  // Only an explicit ResolveModal(true) confirms.
  LauncherNavigation explicit_confirm;
  explicit_confirm.EnterSetup(NavSetupStep::Copy);
  (void)explicit_confirm.Back(0);
  r = explicit_confirm.ResolveModal(true);
  Check(r.event == NavEvent::ModalClosed && r.confirmed,
        "A on the danger choice is the only way to confirm");
  Check(explicit_confirm.ResolveModal(true).event == NavEvent::None,
        "with nothing open there is nothing to confirm");
}

void SetupBackWalksBackThenQuitsOnTheFirstStep() {
  LauncherNavigation nav;
  nav.EnterSetup(NavSetupStep::ChooseDisc);
  Check(!nav.tabs_active() && nav.screen() == NavScreenId::SetupChooseDisc,
        "setup has no tab ring");
  Check(nav.TabStep(+1, "").event == NavEvent::None &&
            nav.SelectSection(NavSection::Help, "").event == NavEvent::None,
        "bumpers do nothing in setup");
  NavResult r = nav.Back(0);
  Check(r.event == NavEvent::SetupStepChanged &&
            nav.setup_step() == NavSetupStep::Welcome,
        "B on Choose disc goes back to Welcome");
  r = nav.Back(100);
  Check(r.event == NavEvent::QuitArmed, "B on Welcome arms the quit");
  r = nav.Back(200);
  Check(r.event == NavEvent::QuitConfirmed, "a second B inside the window quits");
}

void BackFromSectionGoesHomeNotOut() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Settings);
  const NavResult r = nav.Back(0, "row_1");
  Check(r.event == NavEvent::SectionChanged && nav.section() == NavSection::Play,
        "B on Settings goes home to Play (it does not start the quit window)");
  Check(!nav.quit_armed(0), "going home never arms the quit");
}

void DoubleBackQuitWindow() {
  LauncherNavigation nav;
  nav.EnterShell();
  Check(!nav.quit_armed(0), "nothing is armed at rest");
  NavResult r = nav.Back(1000);
  Check(r.event == NavEvent::QuitArmed && nav.quit_armed(1000) &&
            nav.quit_armed(1000 + LauncherNavigation::kQuitWindowMs),
        "the first B on Play arms for the window");
  Check(!nav.quit_armed(1000 + LauncherNavigation::kQuitWindowMs + 1),
        "and the arm lapses after it");
  r = nav.Back(1000 + LauncherNavigation::kQuitWindowMs + 1);
  Check(r.event == NavEvent::QuitArmed,
        "a B after the window re-arms instead of quitting");
  r = nav.Back(1000 + LauncherNavigation::kQuitWindowMs + 500);
  Check(r.event == NavEvent::QuitConfirmed, "a B inside the new window quits");

  LauncherNavigation edge;
  edge.EnterShell();
  (void)edge.Back(0);
  Check(edge.Back(LauncherNavigation::kQuitWindowMs).event ==
            NavEvent::QuitConfirmed,
        "the window is inclusive of its last millisecond");

  LauncherNavigation clock;
  clock.EnterShell();
  (void)clock.Back(5000);
  Check(clock.Back(4000).event == NavEvent::QuitArmed,
        "a clock that goes backwards cannot confirm a quit");
}

void OtherInputDisarmsTheQuit() {
  LauncherNavigation nav;
  nav.EnterShell();
  (void)nav.Back(0);
  nav.NoteOtherInput();
  Check(!nav.quit_armed(1) && nav.Back(2).event == NavEvent::QuitArmed,
        "any other input ends the armed window");
  (void)nav.TabStep(+1, "");
  (void)nav.TabStep(-1, "");
  Check(!nav.quit_armed(3), "changing section disarms too");
  (void)nav.Back(10);
  (void)nav.Push(NavPushed::Licences, "");
  Check(!nav.quit_armed(11), "pushing a screen disarms");
}

void FocusMemoIsPerSection() {
  LauncherNavigation nav;
  nav.EnterShell();
  NavResult r = nav.SelectSection(NavSection::Settings, "play_hero");
  Check(r.event == NavEvent::SectionChanged && r.focus.empty(),
        "a section never visited has no remembered focus");
  r = nav.SelectSection(NavSection::Help, "settings_row_5");
  Check(r.focus.empty(), "Help has none either");
  r = nav.SelectSection(NavSection::Settings, "help_licences");
  Check(r.focus == "settings_row_5",
        "returning to Settings restores the row that was focused when it left");
  r = nav.SelectSection(NavSection::Play, "settings_row_2");
  Check(r.focus == "play_hero", "and Play remembers its own");
  Check(nav.SelectSection(NavSection::Play, "x").event == NavEvent::None,
        "selecting the current section is not a change");
}

void ModeChangesClearTransientState() {
  LauncherNavigation nav;
  nav.EnterShell();
  (void)nav.Push(NavPushed::Licences, "");
  (void)nav.OpenModal(NavModal::StopGame, "");
  (void)nav.Back(0);  // closes the modal
  (void)nav.OpenModal(NavModal::StopGame, "");
  nav.EnterSetup(NavSetupStep::Welcome);
  Check(nav.pushed_depth() == 0 && nav.modal_depth() == 0 &&
            nav.screen() == NavScreenId::SetupWelcome,
        "entering setup clears pushed screens and modals");
  nav.EnterShell(NavSection::Help);
  Check(nav.screen() == NavScreenId::Help && nav.tabs_active(),
        "entering the shell lands on the requested section");
  nav.SetSetupStep(NavSetupStep::Copy);
  Check(nav.screen() == NavScreenId::Help,
        "setup steps are ignored while in the shell");
}

void NamesAreExhaustive() {
  for (std::size_t i = 0; i < kNavScreenCount; ++i)
    Check(std::string(NavScreenName(static_cast<NavScreenId>(i))) != "?",
          "every screen has a name");
  for (std::size_t i = 0; i < kNavSectionCount; ++i)
    Check(std::string(NavSectionName(static_cast<NavSection>(i))) != "?",
          "every section has a name");
  for (int i = 0; i <= static_cast<int>(NavModal::RemoveOldGraphics); ++i)
    Check(std::string(NavModalName(static_cast<NavModal>(i))) != "?",
          "every modal has a name");
}

// M6: the settings incident is its own mode; Back is not a way out of it.
void RecoveryModeHasNoWayOutByBack() {
  LauncherNavigation nav;
  nav.EnterShell();
  (void)nav.Push(NavPushed::SupportReport, "x");
  nav.EnterRecovery();
  Check(nav.mode() == NavMode::Recovery && nav.screen() == NavScreenId::Recovery,
        "entering recovery names the recovery screen");
  Check(nav.pushed_depth() == 0 && nav.modal_depth() == 0,
        "entering recovery clears pushed screens and modals");
  Check(nav.Back(0).event == NavEvent::None && nav.Back(1).event == NavEvent::None,
        "Back never quits or leaves the incident, however often it is pressed");
  Check(!nav.tabs_active() && nav.TabStep(1, "").event == NavEvent::None &&
            nav.SelectSection(NavSection::Help, "").event == NavEvent::None,
        "tabs do not move while the incident is up");
  Check(nav.Push(NavPushed::Licences, "").event == NavEvent::None,
        "nothing can be pushed over the incident");
  nav.EnterShell(NavSection::Help);
  Check(nav.screen() == NavScreenId::Help, "resolving returns to the shell");
}

// The two Help screens that finish M6: pushed, no tab ring, Back returns to the
// Help item that opened them, and a screen opened from Troubleshooting stacks.
void FilesAndTroubleshootingArePushedScreens() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Help);
  (void)nav.Push(NavPushed::Files, "help_files");
  Check(nav.screen() == NavScreenId::Files && !nav.tabs_active(),
        "Where are my files is a pushed screen with no tab ring");
  const NavResult back = nav.Back(0);
  Check(back.event == NavEvent::ScreenPopped && back.focus == "help_files" &&
            nav.screen() == NavScreenId::Help,
        "Back from Where are my files returns to its Help item");
  (void)nav.Push(NavPushed::Troubleshooting, "help_trouble");
  (void)nav.Push(NavPushed::SupportReport, "ts_start");
  Check(nav.screen() == NavScreenId::SupportReport && nav.pushed_depth() == 2,
        "the support report stacks on Troubleshooting");
  const NavResult popped = nav.Back(0);
  Check(popped.focus == "ts_start" && nav.screen() == NavScreenId::Troubleshooting,
        "Back returns to the problem that opened the report");
  nav.EnterShell(NavSection::Settings);
  Check(nav.pushed_depth() == 0 && nav.screen() == NavScreenId::Settings,
        "entering a section clears the Help stack (the frame pacing action)");
}

// M6: the text screens are pushed screens; Back pops to the section that
// opened them and the quit-launcher confirm is a real, cancellable modal.
void TextScreensPopAndQuitConfirmIsAModal() {
  LauncherNavigation nav;
  nav.EnterShell(NavSection::Help);
  (void)nav.Push(NavPushed::HelpTopic, "help_controls");
  Check(nav.screen() == NavScreenId::HelpTopic && !nav.tabs_active(),
        "the controls screen is a pushed screen with no tab ring");
  const NavResult page = nav.TabStep(1, "x");
  Check(page.event == NavEvent::PageStep && page.page_delta == 1,
        "LB/RB page the text of a pushed screen");
  const NavResult popped = nav.Back(0);
  Check(popped.event == NavEvent::ScreenPopped && popped.focus == "help_controls" &&
            nav.screen() == NavScreenId::Help,
        "Back returns to the item that opened it");
  nav.EnterSetup(NavSetupStep::Welcome);
  const NavResult open = nav.OpenModal(NavModal::QuitLauncher, "setup_not_now");
  Check(open.event == NavEvent::ModalOpened && open.modal == NavModal::QuitLauncher,
        "Not now opens the quit confirm");
  const NavResult closed = nav.Back(0);
  Check(closed.event == NavEvent::ModalClosed && !closed.confirmed &&
            closed.focus == "setup_not_now" && nav.screen() == NavScreenId::SetupWelcome,
        "B cancels the quit confirm and restores focus to Not now");
}

}  // namespace

int main() {
  RecoveryModeHasNoWayOutByBack();
  TextScreensPopAndQuitConfirmIsAModal();
  FilesAndTroubleshootingArePushedScreens();
  ShellStartsOnPlayAndTabsWrap();
  UnavailableSectionsAreSkipped();
  PushPopRestoresFocus();
  PushedScreensPageWithBumpers();
  ModalTrapsEverythingBeneathIt();
  ModalsStackAndUnwindOneAtATime();
  ModalDepthIsBounded();
  BackIsNeverDestructive();
  SetupBackWalksBackThenQuitsOnTheFirstStep();
  BackFromSectionGoesHomeNotOut();
  DoubleBackQuitWindow();
  OtherInputDisarmsTheQuit();
  FocusMemoIsPerSection();
  ModeChangesClearTransientState();
  NamesAreExhaustive();
  return 0;
}
