#include "setup_flow.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace thps {

SetupCause CauseForVerdict(DiscVerdict verdict) noexcept {
  switch (verdict) {
    case DiscVerdict::WrongBuild: return SetupCause::WrongBuild;
    case DiscVerdict::NotThisGame: return SetupCause::NotThisGame;
    case DiscVerdict::NotADisc: return SetupCause::NotADisc;
    case DiscVerdict::Exact:  // not a failure; callers never ask
    case DiscVerdict::Unreadable: break;
  }
  return SetupCause::Io;
}

FailurePlan PlanForCause(SetupCause cause) {
  switch (cause) {
    case SetupCause::NotADisc:
    case SetupCause::WrongBuild:
    case SetupCause::NotThisGame:
      return {FailureAction::ChooseAnother, {FailureAction::Back}};
    case SetupCause::NoSpace:
      return {FailureAction::CheckAgain,
              {FailureAction::ChooseAnother, FailureAction::Back}};
    case SetupCause::Io:
      return {FailureAction::TryAgain, {FailureAction::ChooseAnother}};
    case SetupCause::Stopped:
      return {FailureAction::StartOver, {FailureAction::NotNow}};
  }
  return {};
}

const char* SetupCauseName(SetupCause cause) noexcept {
  switch (cause) {
    case SetupCause::NotADisc: return "not_a_disc";
    case SetupCause::WrongBuild: return "wrong_build";
    case SetupCause::NotThisGame: return "not_this_game";
    case SetupCause::NoSpace: return "no_space";
    case SetupCause::Io: return "io";
    case SetupCause::Stopped: return "stopped";
  }
  return "?";
}

const char* FailureActionName(FailureAction action) noexcept {
  switch (action) {
    case FailureAction::ChooseAnother: return "choose_another";
    case FailureAction::Back: return "back";
    case FailureAction::CheckAgain: return "check_again";
    case FailureAction::TryAgain: return "try_again";
    case FailureAction::StartOver: return "start_over";
    case FailureAction::NotNow: return "not_now";
  }
  return "?";
}

const char* SetupPhaseName(SetupPhase phase) noexcept {
  switch (phase) {
    case SetupPhase::Welcome: return "welcome";
    case SetupPhase::Browse: return "browse";
    case SetupPhase::Verifying: return "verifying";
    case SetupPhase::Copying: return "copying";
    case SetupPhase::Graphics: return "graphics";
    case SetupPhase::Ready: return "ready";
    case SetupPhase::Failed: return "failed";
  }
  return "?";
}

SpaceVerdict JudgeSpace(std::uint64_t disc_bytes, std::uint64_t available,
                        std::uint64_t headroom) noexcept {
  SpaceVerdict verdict;
  verdict.needed = disc_bytes + headroom;
  verdict.available = available;
  // 0 is "could not ask", never "full": refuse only on a real measurement.
  verdict.ok = available == 0 || available >= verdict.needed;
  return verdict;
}

// ------------------------------------------------------------------- flow ----

void SetupFlow::Restart() {
  phase_ = SetupPhase::Welcome;
  disc_bytes_ = 0;
  space_ = {};
}

bool SetupFlow::OpenBrowser() {
  if (phase_ != SetupPhase::Welcome && phase_ != SetupPhase::Failed) return false;
  phase_ = SetupPhase::Browse;
  return true;
}

bool SetupFlow::CloseBrowser() {
  if (phase_ != SetupPhase::Browse) return false;
  phase_ = SetupPhase::Welcome;
  return true;
}

bool SetupFlow::BeginVerify(const std::string& path) {
  if (phase_ != SetupPhase::Welcome && phase_ != SetupPhase::Browse &&
      phase_ != SetupPhase::Failed)
    return false;
  phase_ = SetupPhase::Verifying;
  disc_path_ = path;
  disc_bytes_ = 0;
  space_ = {};
  return true;
}

void SetupFlow::Fail(SetupCause cause) {
  failed_in_ = phase_;
  phase_ = SetupPhase::Failed;
  cause_ = cause;
}

SetupCommand SetupFlow::OnVerified(DiscVerdict verdict, std::uint64_t disc_bytes) {
  if (phase_ != SetupPhase::Verifying) return SetupCommand::None;
  if (verdict == DiscVerdict::Exact) {
    disc_bytes_ = disc_bytes;
    return SetupCommand::CheckSpace;
  }
  Fail(CauseForVerdict(verdict));
  return SetupCommand::None;
}

bool SetupFlow::OnSpace(const SpaceVerdict& space) {
  const bool asked_again = phase_ == SetupPhase::Failed && cause_ == SetupCause::NoSpace;
  if (phase_ != SetupPhase::Verifying && !asked_again) return false;
  space_ = space;
  if (space.ok) {
    phase_ = SetupPhase::Copying;
    return true;
  }
  failed_in_ = SetupPhase::Verifying;
  phase_ = SetupPhase::Failed;
  cause_ = SetupCause::NoSpace;
  return false;
}

bool SetupFlow::OnCopyResult(CopyOutcome outcome) {
  if (phase_ != SetupPhase::Copying) return false;
  switch (outcome) {
    case CopyOutcome::Succeeded:
      phase_ = graphics_step_ ? SetupPhase::Graphics : SetupPhase::Ready;
      return true;
    case CopyOutcome::Failed: Fail(SetupCause::Io); return false;
    case CopyOutcome::Stopped: Fail(SetupCause::Stopped); return false;
  }
  return false;
}

bool SetupFlow::OnGraphicsDone() {
  if (phase_ != SetupPhase::Graphics) return false;
  phase_ = SetupPhase::Ready;
  return true;
}

SetupCommand SetupFlow::Apply(FailureAction action) {
  if (phase_ != SetupPhase::Failed) return SetupCommand::None;
  const FailurePlan plan = PlanForCause(cause_);
  const bool offered =
      action == plan.primary ||
      std::find(plan.secondary.begin(), plan.secondary.end(), action) !=
          plan.secondary.end();
  if (!offered) return SetupCommand::None;
  switch (action) {
    case FailureAction::ChooseAnother:
      phase_ = SetupPhase::Browse;
      return SetupCommand::ShowBrowser;
    case FailureAction::Back:
    case FailureAction::StartOver:
      Restart();
      return SetupCommand::ShowWelcome;
    case FailureAction::TryAgain:
      return SetupCommand::Verify;  // the adapter calls BeginVerify(disc_path())
    case FailureAction::CheckAgain:
      return SetupCommand::CheckSpace;  // the adapter calls OnSpace with the answer
    case FailureAction::NotNow:
      return SetupCommand::Quit;
  }
  return SetupCommand::None;
}

std::vector<SetupFlow::Step> SetupFlow::Steps() const {
  // Index of the active step: 0 disc, 1 check, 2 copy, 3 graphics.
  int active = 0;
  switch (phase_) {
    case SetupPhase::Welcome:
    case SetupPhase::Browse: active = 0; break;
    case SetupPhase::Verifying: active = 1; break;
    case SetupPhase::Copying: active = 2; break;
    case SetupPhase::Graphics: active = 3; break;
    case SetupPhase::Ready: active = 4; break;  // everything done
    case SetupPhase::Failed:
      switch (failed_in_) {
        case SetupPhase::Copying: active = 2; break;
        case SetupPhase::Verifying: active = 1; break;
        default: active = 1; break;
      }
      break;
  }
  static constexpr const char* kKeys[] = {"disc", "check", "copy", "graphics"};
  std::vector<Step> steps;
  const int count = StepCount();
  for (int i = 0; i < count; ++i) {
    StepState state = i < active ? StepState::Done
                      : i == active ? StepState::Active : StepState::Pending;
    if (phase_ == SetupPhase::Failed && i == active) state = StepState::Failed;
    steps.push_back({kKeys[i], state});
  }
  return steps;
}

int SetupFlow::StepNumber() const {
  int number = 1;
  const auto steps = Steps();
  for (std::size_t i = 0; i < steps.size(); ++i)
    if (steps[i].state == StepState::Active || steps[i].state == StepState::Failed)
      number = int(i) + 1;
  if (phase_ == SetupPhase::Ready) number = StepCount();
  return number;
}

// -------------------------------------------------------------- estimator ----

void EtaEstimator::Reset() { *this = EtaEstimator{}; }

void EtaEstimator::AddSample(std::int64_t now_ms, std::uint64_t done_bytes) {
  if (!have_anchor_ || done_bytes < last_done_ || now_ms < last_ms_) {
    // First sample, or the counter went backwards (a new copy): start over.
    *this = EtaEstimator{};
    have_anchor_ = true;
    first_ms_ = last_ms_ = now_ms;
    last_done_ = latest_done_ = done_bytes;
    return;
  }
  latest_done_ = done_bytes;
  const std::int64_t dt_ms = now_ms - last_ms_;
  if (dt_ms < kMinSampleMs) return;
  const double instantaneous =
      double(done_bytes - last_done_) / (double(dt_ms) / 1000.0);
  if (!have_rate_) {
    rate_ = instantaneous;
    have_rate_ = true;
  } else {
    // Irregular sample spacing: the weight of a sample grows with the time it
    // covers, so the average really is "over the last ~10 seconds".
    const double alpha = 1.0 - std::exp(-(double(dt_ms) / 1000.0) / kTauSeconds);
    rate_ += alpha * (instantaneous - rate_);
  }
  last_ms_ = now_ms;
  last_done_ = done_bytes;
}

std::int64_t EtaEstimator::EtaSeconds(std::uint64_t total) const {
  if (!have_rate_ || rate_ <= 1.0) return -1;
  if (last_ms_ - first_ms_ < kMinObservedMs) return -1;
  if (total <= latest_done_) return 0;
  return std::int64_t(std::ceil(double(total - latest_done_) / rate_));
}

// ------------------------------------------------------------------ words ----

SetupPanel PanelFor(SetupPhase phase) noexcept {
  switch (phase) {
    case SetupPhase::Welcome: return SetupPanel::Welcome;
    case SetupPhase::Browse: return SetupPanel::Browser;
    case SetupPhase::Verifying: return SetupPanel::Checking;
    case SetupPhase::Copying: return SetupPanel::Copy;
    case SetupPhase::Failed: return SetupPanel::Failed;
    // Graphics and Ready are not setup panels: the prepare screen and the Play
    // section own them. Keep the last one the player saw.
    case SetupPhase::Graphics:
    case SetupPhase::Ready: return SetupPanel::Copy;
  }
  return SetupPanel::Welcome;
}

std::string SetupBytesText(std::uint64_t bytes) {
  char buf[64];
  const double gb = double(bytes) / 1e9;
  if (gb >= 1.0) std::snprintf(buf, sizeof(buf), "%.1f GB", gb);
  else std::snprintf(buf, sizeof(buf), "%.0f MB", double(bytes) / 1e6);
  return buf;
}

std::string SetupEtaText(std::int64_t seconds, const LocalizationCatalog& catalog) {
  if (seconds < 0) return catalog.Translate("launcher.setup.eta.unknown");
  if (seconds < 90)
    return catalog.Format("launcher.setup.eta.seconds",
                          {{"seconds", std::to_string(seconds < 5 ? 5 : seconds)}});
  return catalog.Format("launcher.setup.eta.minutes",
                        {{"minutes", std::to_string((seconds + 30) / 60)}});
}

const char* FailureActionCatalogKey(FailureAction action) noexcept {
  switch (action) {
    case FailureAction::ChooseAnother: return "launcher.setup.action.choose_another";
    case FailureAction::Back: return "launcher.setup.action.back";
    case FailureAction::CheckAgain: return "launcher.setup.action.check_again";
    case FailureAction::TryAgain: return "launcher.setup.action.try_again";
    case FailureAction::StartOver: return "launcher.setup.action.start_over";
    case FailureAction::NotNow: return "launcher.setup.action.not_now";
  }
  return "";
}

SetupView BuildSetupView(const SetupFlow& flow, const CopyProgress& copy,
                         std::uint64_t free_bytes, const std::string& file_name,
                         const LocalizationCatalog& catalog) {
  const auto t = [&](const char* key) { return catalog.Translate(key); };
  SetupView view;
  view.panel = PanelFor(flow.phase());

  for (const SetupFlow::Step& step : flow.Steps())
    view.steps.push_back(
        {t((std::string("launcher.setup.step.") + step.key).c_str()), step.state});
  view.caption = catalog.Format("launcher.setup.caption",
                                {{"n", std::to_string(flow.StepNumber())},
                                 {"total", std::to_string(flow.StepCount())}});

  switch (view.panel) {
    case SetupPanel::Welcome: {
      view.title = t("launcher.setup.title.welcome");
      view.need_heading = t("launcher.setup.need.heading");
      view.need_disc = t("launcher.setup.need.disc");
      const std::string size = SetupBytesText(kNominalInstallBytes + 300'000'000ull);
      view.need_space =
          free_bytes
              ? catalog.Format("launcher.setup.need.space_free",
                               {{"size", size}, {"free", SetupBytesText(free_bytes)}})
              : catalog.Format("launcher.setup.need.space", {{"size", size}});
      view.privacy = t("launcher.setup.privacy");
      break;
    }
    case SetupPanel::Browser:
      view.title = t("launcher.setup.title.choose");
      break;
    case SetupPanel::Checking:
      view.title = t("launcher.setup.title.check");
      view.checking_body =
          catalog.Format("launcher.setup.check.body", {{"filename", file_name}});
      view.checking_note = t("launcher.setup.check.note");
      break;
    case SetupPanel::Copy: {
      view.title = t("launcher.setup.title.copy");
      view.copy_fraction = std::clamp(copy.fraction, 0.0, 1.0);
      view.copy_status = t(view.copy_fraction >= 0.995 ? "launcher.setup.copy.finishing"
                                                       : "launcher.setup.copy.status");
      view.copy_percent = catalog.Format(
          "launcher.progress.percent",
          {{"percent", std::to_string(int(view.copy_fraction * 100.0))}});
      const std::string eta = SetupEtaText(copy.eta_seconds, catalog);
      if (copy.total > 0 && copy.bytes_per_second > 0.0) {
        view.copy_detail = catalog.Format(
            "launcher.setup.copy.detail",
            {{"done", SetupBytesText(copy.done)}, {"total", SetupBytesText(copy.total)},
             {"rate", SetupBytesText(std::uint64_t(copy.bytes_per_second))},
             {"eta", eta}});
      } else if (copy.total > 0) {
        view.copy_detail = catalog.Format(
            "launcher.setup.copy.detail_unknown",
            {{"done", SetupBytesText(copy.done)}, {"total", SetupBytesText(copy.total)},
             {"eta", eta}});
      } else {
        view.copy_detail = eta;
      }
      view.copy_note = t("launcher.setup.copy.note");
      view.copy_stop = t("launcher.setup.copy.stop");
      break;
    }
    case SetupPanel::Failed: {
      const std::string stem =
          std::string("launcher.setup.fail.") + SetupCauseName(flow.cause());
      view.title = t("launcher.setup.title.failed");
      view.fail_label = t("launcher.setup.fail.label");
      view.fail_title = t((stem + ".title").c_str());
      if (flow.cause() == SetupCause::NoSpace) {
        view.fail_body = catalog.Format(
            (stem + ".body").c_str(),
            {{"needed", SetupBytesText(flow.space().needed)},
             {"free", SetupBytesText(flow.space().available)}});
      } else {
        view.fail_body = t((stem + ".body").c_str());
      }
      const FailurePlan plan = PlanForCause(flow.cause());
      view.primary = {plan.primary, t(FailureActionCatalogKey(plan.primary))};
      for (const FailureAction action : plan.secondary)
        view.secondary.push_back({action, t(FailureActionCatalogKey(action))});
      break;
    }
  }
  return view;
}

}  // namespace thps
