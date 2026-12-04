// Setup flow model (plan M5): step transitions, per-cause failure mapping, the
// copy's smoothed rate/ETA and the words, all without a window.

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

#include "../src/launcher_localization.h"
#include "../src/setup_flow.h"

namespace {

using namespace thps;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

bool Near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

constexpr std::uint64_t kDisc = 4'700'000'000ull;
constexpr std::uint64_t kHeadroom = 512'000'000ull;
constexpr SpaceVerdict kRoomy{true, kDisc + kHeadroom, 40'000'000'000ull};

void TestHappyPath() {
  SetupFlow flow(/*graphics_step=*/false);
  Check(flow.phase() == SetupPhase::Welcome, "starts at the welcome step");
  Check(flow.StepCount() == 3 && flow.StepNumber() == 1, "three steps without graphics");
  Check(flow.OnVerified(DiscVerdict::Exact, kDisc) == SetupCommand::None, "late verdict is ignored");
  Check(flow.OpenBrowser() && flow.phase() == SetupPhase::Browse, "welcome opens the browser");
  Check(!flow.OpenBrowser(), "opening twice does nothing");
  Check(flow.CloseBrowser() && flow.phase() == SetupPhase::Welcome, "back leaves the browser");
  Check(flow.BeginVerify("a.iso") && flow.phase() == SetupPhase::Verifying,
        "a pick starts the check");
  Check(flow.StepNumber() == 2, "the check is step two");
  Check(flow.OnVerified(DiscVerdict::Exact, kDisc) == SetupCommand::CheckSpace,
        "an exact disc asks about space next");
  Check(flow.phase() == SetupPhase::Verifying && flow.disc_bytes() == kDisc,
        "the phase holds until the space answer");
  Check(flow.OnSpace(kRoomy) && flow.phase() == SetupPhase::Copying, "room: copying");
  Check(flow.StepNumber() == 3, "the copy is step three");
  Check(flow.OnCopyResult(CopyOutcome::Succeeded) && flow.phase() == SetupPhase::Ready,
        "no graphics step: the copy ends setup");
  for (const auto& step : flow.Steps())
    Check(step.state == SetupFlow::StepState::Done, "every step done at Ready");
}

void TestGraphicsStep() {
  SetupFlow flow(true);
  Check(flow.StepCount() == 4, "four steps with graphics");
  Check(flow.BeginVerify("a.iso"), "verify");
  (void)flow.OnVerified(DiscVerdict::Exact, kDisc);
  Check(flow.OnSpace(kRoomy), "space");
  Check(flow.OnCopyResult(CopyOutcome::Succeeded) && flow.phase() == SetupPhase::Graphics,
        "the copy chains into the graphics step");
  const auto steps = flow.Steps();
  Check(steps.size() == 4 && steps[2].state == SetupFlow::StepState::Done &&
            steps[3].state == SetupFlow::StepState::Active && flow.StepNumber() == 4,
        "graphics is the active fourth step");
  Check(!flow.OnCopyResult(CopyOutcome::Succeeded), "a second copy result is ignored");
  Check(flow.OnGraphicsDone() && flow.phase() == SetupPhase::Ready, "graphics done: ready");
}

void TestCauseMapping() {
  Check(CauseForVerdict(DiscVerdict::WrongBuild) == SetupCause::WrongBuild, "wrong build");
  Check(CauseForVerdict(DiscVerdict::NotThisGame) == SetupCause::NotThisGame, "other game");
  Check(CauseForVerdict(DiscVerdict::NotADisc) == SetupCause::NotADisc, "not a disc");
  Check(CauseForVerdict(DiscVerdict::Unreadable) == SetupCause::Io, "unreadable is io");

  for (const SetupCause cause :
       {SetupCause::NotADisc, SetupCause::WrongBuild, SetupCause::NotThisGame}) {
    const FailurePlan plan = PlanForCause(cause);
    Check(plan.primary == FailureAction::ChooseAnother && plan.secondary.size() == 1 &&
              plan.secondary[0] == FailureAction::Back,
          "wrong-file causes: Choose another file, then Back");
  }
  const FailurePlan space = PlanForCause(SetupCause::NoSpace);
  Check(space.primary == FailureAction::CheckAgain && space.secondary.size() == 2 &&
            space.secondary[0] == FailureAction::ChooseAnother &&
            space.secondary[1] == FailureAction::Back,
        "no space: Check again first");
  const FailurePlan io = PlanForCause(SetupCause::Io);
  Check(io.primary == FailureAction::TryAgain && io.secondary.size() == 1 &&
            io.secondary[0] == FailureAction::ChooseAnother,
        "io: Try again (same file), Choose another");
  const FailurePlan stopped = PlanForCause(SetupCause::Stopped);
  Check(stopped.primary == FailureAction::StartOver && stopped.secondary.size() == 1 &&
            stopped.secondary[0] == FailureAction::NotNow,
        "stopped: Start over, Not now");
}

void TestFailureWalks() {
  // Not a disc -> Choose another -> browser; Back -> welcome.
  SetupFlow flow(false);
  (void)flow.BeginVerify("x.iso");
  Check(flow.OnVerified(DiscVerdict::NotADisc, 0) == SetupCommand::None &&
            flow.phase() == SetupPhase::Failed && flow.cause() == SetupCause::NotADisc,
        "verdict fails the flow");
  Check(flow.Apply(FailureAction::CheckAgain) == SetupCommand::None,
        "an action the cause does not offer is refused");
  Check(flow.Apply(FailureAction::ChooseAnother) == SetupCommand::ShowBrowser &&
            flow.phase() == SetupPhase::Browse,
        "choose another opens the browser");
  (void)flow.BeginVerify("y.iso");
  (void)flow.OnVerified(DiscVerdict::WrongBuild, 0);
  Check(flow.Apply(FailureAction::Back) == SetupCommand::ShowWelcome &&
            flow.phase() == SetupPhase::Welcome,
        "back returns to the welcome step");

  // No space -> Check again with more room -> copying. The numbers are kept.
  (void)flow.BeginVerify("z.iso");
  Check(flow.OnVerified(DiscVerdict::Exact, kDisc) == SetupCommand::CheckSpace, "exact");
  const SpaceVerdict full = JudgeSpace(kDisc, 3'000'000'000ull, kHeadroom);
  Check(!full.ok && full.needed == kDisc + kHeadroom && full.available == 3'000'000'000ull,
        "judged short");
  Check(!flow.OnSpace(full) && flow.phase() == SetupPhase::Failed &&
            flow.cause() == SetupCause::NoSpace && flow.space().available == full.available,
        "no room fails with the measured numbers");
  Check(flow.Apply(FailureAction::CheckAgain) == SetupCommand::CheckSpace,
        "check again asks the volume again");
  Check(!flow.OnSpace(full) && flow.phase() == SetupPhase::Failed,
        "still full: stays failed");
  Check(flow.OnSpace(kRoomy) && flow.phase() == SetupPhase::Copying,
        "room freed: copying resumes without choosing the disc again");
  Check(flow.disc_path() == "z.iso" && flow.disc_bytes() == kDisc, "the disc is remembered");

  // Copy failure -> Try again re-verifies the same file; stop -> Start over / Not now.
  Check(!flow.OnCopyResult(CopyOutcome::Failed) && flow.cause() == SetupCause::Io, "io");
  const auto failed_steps = flow.Steps();
  Check(failed_steps[2].state == SetupFlow::StepState::Failed &&
            failed_steps[1].state == SetupFlow::StepState::Done,
        "the stepper marks the copy as the failed step");
  Check(flow.Apply(FailureAction::TryAgain) == SetupCommand::Verify, "try again verifies");
  Check(flow.BeginVerify(flow.disc_path()), "and may begin again from the failure");
  (void)flow.OnVerified(DiscVerdict::Exact, kDisc);
  Check(flow.OnSpace(kRoomy), "space");
  Check(!flow.OnCopyResult(CopyOutcome::Stopped) && flow.cause() == SetupCause::Stopped,
        "stopped");
  Check(flow.Apply(FailureAction::NotNow) == SetupCommand::Quit, "not now quits");
  Check(flow.Apply(FailureAction::StartOver) == SetupCommand::ShowWelcome &&
            flow.phase() == SetupPhase::Welcome,
        "start over returns to the welcome step");
}

void TestSpaceJudgement() {
  Check(JudgeSpace(kDisc, 0, kHeadroom).ok, "unknown free space never refuses");
  Check(JudgeSpace(kDisc, kDisc + kHeadroom, kHeadroom).ok, "exactly enough is enough");
  Check(!JudgeSpace(kDisc, kDisc + kHeadroom - 1, kHeadroom).ok, "one byte short refuses");
}

void TestEstimator() {
  EtaEstimator eta;
  Check(eta.EtaSeconds(kDisc) == -1 && eta.BytesPerSecond() == 0.0, "nothing before samples");
  eta.AddSample(0, 0);
  // 40 MB/s, one sample every 500 ms.
  for (int i = 1; i <= 4; ++i) eta.AddSample(i * 500, std::uint64_t(i) * 20'000'000ull);
  Check(Near(eta.BytesPerSecond(), 40e6, 1e5), "steady rate is read directly");
  Check(eta.EtaSeconds(kDisc) == -1, "no estimate before three seconds are observed");
  for (int i = 5; i <= 24; ++i) eta.AddSample(i * 500, std::uint64_t(i) * 20'000'000ull);
  Check(Near(eta.BytesPerSecond(), 40e6, 1e5), "still steady");
  const std::int64_t left = eta.EtaSeconds(kDisc);
  // 12 s in = 480 MB done; 4.22 GB left at 40 MB/s = 105.5 s.
  Check(left >= 105 && left <= 107, "eta is bytes left over the smoothed rate");

  // The rate drops to 10 MB/s. After ~tau (10 s) the average has moved about 63%
  // of the way: smoothed, not jumped.
  std::uint64_t done = 24ull * 20'000'000ull;
  for (int i = 1; i <= 20; ++i) {
    done += 5'000'000ull;
    eta.AddSample(12000 + i * 500, done);
  }
  const double after_tau = eta.BytesPerSecond();
  Check(after_tau > 10e6 + 0.3 * 30e6 && after_tau < 10e6 + 0.45 * 30e6,
        "after one time constant the rate has moved ~63% of the way to the new speed");
  for (int i = 21; i <= 100; ++i) {
    done += 5'000'000ull;
    eta.AddSample(12000 + i * 500, done);
  }
  Check(Near(eta.BytesPerSecond(), 10e6, 0.5e6), "eventually converges to the new rate");

  // A burst of lines inside one frame cannot spike it.
  EtaEstimator burst;
  burst.AddSample(0, 0);
  burst.AddSample(1000, 10'000'000ull);
  burst.AddSample(1010, 900'000'000ull);  // too close: folded, not averaged in
  Check(Near(burst.BytesPerSecond(), 10e6, 1.0), "samples closer than 250 ms are folded");
  burst.AddSample(1500, 910'000'000ull);
  Check(burst.BytesPerSecond() > 10e6, "the folded bytes count in the next full sample");

  // A new copy (the counter goes backwards) starts a fresh estimate.
  burst.AddSample(2000, 0);
  Check(burst.BytesPerSecond() == 0.0 && burst.EtaSeconds(kDisc) == -1, "counter reset");
  // Done: nothing left.
  EtaEstimator finishing;
  finishing.AddSample(0, 0);
  for (int i = 1; i <= 10; ++i) finishing.AddSample(i * 500, std::uint64_t(i) * 1'000'000ull);
  Check(finishing.EtaSeconds(10'000'000ull) == 0, "no bytes left: zero seconds");
}

void TestWords() {
  LocalizationCatalog catalog(LauncherEnglishCatalog());

  SetupFlow flow(true);
  SetupView welcome = BuildSetupView(flow, {}, 38'200'000'000ull, "", catalog);
  Check(welcome.panel == SetupPanel::Welcome && welcome.title == "Set up your game" &&
            welcome.caption == "Step 1 of 4" && welcome.steps.size() == 4,
        "welcome headline and stepper");
  Check(welcome.need_space.find("38.2 GB free") != std::string::npos &&
            welcome.need_space.find("5.0 GB") != std::string::npos,
        "free space is shown before the pick, next to the requirement");
  Check(BuildSetupView(flow, {}, 0, "", catalog).need_space.find("free on") == std::string::npos,
        "unknown free space is not invented");

  (void)flow.BeginVerify("/mnt/usb/THPS8.iso");
  SetupView checking = BuildSetupView(flow, {}, 0, "THPS8.iso", catalog);
  Check(checking.panel == SetupPanel::Checking &&
            checking.checking_body == "Checking THPS8.iso…" && checking.caption == "Step 2 of 4",
        "the check names the file");
  (void)flow.OnVerified(DiscVerdict::Exact, kDisc);
  Check(flow.OnSpace(kRoomy), "space");

  CopyProgress progress;
  progress.done = 2'500'000'000ull;
  progress.total = kDisc;
  progress.fraction = 0.53;
  progress.bytes_per_second = 38'000'000.0;
  progress.eta_seconds = 58;
  SetupView copy = BuildSetupView(flow, progress, 0, "THPS8.iso", catalog);
  Check(copy.panel == SetupPanel::Copy && copy.copy_percent == "53%" &&
            copy.copy_detail == "2.5 GB of 4.7 GB · 38 MB/s · about 58 seconds left",
        "copy line: bytes, rate, eta");
  progress.eta_seconds = 100;
  Check(BuildSetupView(flow, progress, 0, "", catalog).copy_detail.find("about 2 min left") !=
            std::string::npos,
        "minutes past 90 seconds");
  progress.bytes_per_second = 0;
  progress.eta_seconds = -1;
  Check(BuildSetupView(flow, progress, 0, "", catalog).copy_detail ==
            "2.5 GB of 4.7 GB · Estimating time…",
        "unknown rate says so");
  progress.fraction = 0.999;
  Check(BuildSetupView(flow, progress, 0, "", catalog).copy_status == "Finishing up…",
        "the last stretch says finishing");

  // Failure copy.
  SetupFlow broken(false);
  (void)broken.BeginVerify("a.iso");
  (void)broken.OnVerified(DiscVerdict::Exact, kDisc);
  (void)broken.OnSpace(JudgeSpace(kDisc, 3'000'000'000ull, kHeadroom));
  SetupView fail = BuildSetupView(broken, {}, 0, "", catalog);
  Check(fail.panel == SetupPanel::Failed && fail.fail_title == "Not enough room" &&
            fail.fail_body.find("5.2 GB") != std::string::npos &&
            fail.fail_body.find("3.0 GB") != std::string::npos &&
            fail.primary.label == "Check again" && fail.secondary.size() == 2 &&
            fail.secondary[0].label == "Choose another file" &&
            fail.secondary[1].label == "Back",
        "no-space copy carries needed and free, and Check again leads");
  SetupFlow wrong(false);
  (void)wrong.BeginVerify("a.iso");
  (void)wrong.OnVerified(DiscVerdict::WrongBuild, 0);
  Check(BuildSetupView(wrong, {}, 0, "", catalog).fail_body ==
            "This is a different release of the game. Only the 2006 retail disc is supported.",
        "wrong-release copy matches the plan");

  // Every key the view can ask for exists.
  for (const SetupCause cause : {SetupCause::NotADisc, SetupCause::WrongBuild,
                                 SetupCause::NotThisGame, SetupCause::NoSpace,
                                 SetupCause::Io, SetupCause::Stopped}) {
    const std::string stem = std::string("launcher.setup.fail.") + SetupCauseName(cause);
    Check(!catalog.Translate(stem + ".title").starts_with("#") &&
              !catalog.Translate(stem + ".body").starts_with("#"),
          "every failure cause has a title and a body");
    const FailurePlan plan = PlanForCause(cause);
    Check(!catalog.Translate(FailureActionCatalogKey(plan.primary)).starts_with("#"),
          "every action has a label");
    for (const FailureAction action : plan.secondary)
      Check(!catalog.Translate(FailureActionCatalogKey(action)).starts_with("#"),
            "every secondary action has a label");
  }
}

}  // namespace

int main() {
  TestHappyPath();
  TestGraphicsStep();
  TestCauseMapping();
  TestFailureWalks();
  TestSpaceJudgement();
  TestEstimator();
  TestWords();
  return 0;
}
