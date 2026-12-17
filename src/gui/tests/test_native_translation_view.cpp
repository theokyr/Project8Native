// The graphics-preparation screens' copy: every mode, every failure, the pseudo
// locales, and the ETA/size wording. Pure; uses the real English catalog.

#include "../src/native_translation_view.h"

#include <iostream>
#include <string>

#include "../src/launcher_localization.h"

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

bool Resolved(const std::string& text) {
  // A missing key renders as the key itself (MissingKeyMode::Visible).
  return !text.empty() && text.find("launcher.") == std::string::npos &&
         text.find('{') == std::string::npos;
}

using namespace thps;

void TestModes(const LocalizationCatalog& catalog, const std::string& locale) {
  const std::string at = " [" + locale + "]";
  TranslationEvaluation needed;
  needed.status = TranslationStatus::Needed;

  PrepareSnapshot review;
  review.state = PrepareState::Review;
  PrepareView v = BuildPrepareView(review, needed, 510'000'000, catalog);
  Check(v.mode == PrepareView::Mode::Consent && v.show_facts && v.show_start && !v.show_stop &&
            !v.show_progress && !v.show_problem,
        "consent shape" + at);
  Check(Resolved(v.title) && Resolved(v.subtitle) && Resolved(v.start_label) && Resolved(v.back_label),
        "consent copy resolves" + at);
  for (const auto& f : v.facts) Check(Resolved(f.label) && Resolved(f.value), "facts resolve" + at);
  if (locale == "en") {
    Check(v.facts[1].value.find("510 MB") != std::string::npos, "space is named: " + v.facts[1].value);
    Check(v.facts[2].value.find("Nothing is uploaded") != std::string::npos, "privacy statement");
    Check(v.title == "Prepare graphics for this device", "consent title");
  }

  PrepareSnapshot running;
  running.state = PrepareState::Running;
  running.phase = "translate";
  running.done = 1200;
  running.total = 4466;
  running.fraction = 0.3;
  running.eta_seconds = 20;
  v = BuildPrepareView(running, needed, 0, catalog);
  Check(v.mode == PrepareView::Mode::Running && v.show_progress && v.show_stop && !v.show_start && !v.show_facts,
        "running shape" + at);
  Check(Resolved(v.status) && Resolved(v.eta) && Resolved(v.stop_label), "running copy resolves" + at);
  if (locale == "en") {
    Check(v.status == "Building shaders: 1,200 of 4,466", "progress text: " + v.status);
    Check(v.eta == "About 20 seconds left", "eta text: " + v.eta);
  }
  running.eta_seconds = -1;
  Check(Resolved(BuildPrepareView(running, needed, 0, catalog).eta), "unknown eta resolves" + at);
  running.eta_seconds = 200;
  if (locale == "en")
    Check(BuildPrepareView(running, needed, 0, catalog).eta == "About 3 min left", "minutes eta");
  for (const char* phase : {"check", "read", "generate", "finish", "cook"}) {
    running.phase = phase;
    Check(Resolved(BuildPrepareView(running, needed, 0, catalog).status), std::string("phase ") + phase + at);
  }

  for (const PrepareFailure failure :
       {PrepareFailure::NoSpace, PrepareFailure::Busy, PrepareFailure::Unavailable,
        PrepareFailure::ToolMissing, PrepareFailure::BadInput, PrepareFailure::Refused,
        PrepareFailure::WriteError, PrepareFailure::ToolFailed, PrepareFailure::PublishConflict,
        PrepareFailure::Internal, PrepareFailure::CookFailed}) {
    PrepareSnapshot failed;
    failed.state = PrepareState::Failed;
    failed.failure = failure;
    failed.needed_bytes = 510'000'000;
    failed.free_bytes = 10'000'000;
    failed.space_folder = "/data/project8native/native-translations";
    v = BuildPrepareView(failed, needed, 0, catalog);
    Check(v.mode == PrepareView::Mode::Failed && v.show_problem && v.show_start && !v.show_facts && Resolved(v.problem_body) &&
              Resolved(v.problem_label) && Resolved(v.start_label),
          std::string("failure ") + PrepareFailureName(failure) + at);
  }
  PrepareSnapshot no_space;
  no_space.state = PrepareState::Failed;
  no_space.failure = PrepareFailure::NoSpace;
  no_space.needed_bytes = 510'000'000;
  no_space.free_bytes = 10'000'000;
  no_space.space_folder = "/data/project8native/native-pipelines";
  v = BuildPrepareView(no_space, needed, 0, catalog);
  if (locale == "en") {
    Check(v.problem_body.find("510 MB") != std::string::npos && v.problem_body.find("10 MB") != std::string::npos,
          "no-space names both numbers: " + v.problem_body);
    Check(v.problem_body.find("not enough disk space in /data/project8native/native-pipelines") !=
              std::string::npos,
          "no-space says disk space and names the folder: " + v.problem_body);
  }
  // A write failure (the tool's exit 4) names the folder and the full disk too.
  PrepareSnapshot write_error = no_space;
  write_error.failure = PrepareFailure::WriteError;
  v = BuildPrepareView(write_error, needed, 0, catalog);
  if (locale == "en")
    Check(v.problem_body.find("/data/project8native/native-pipelines") != std::string::npos &&
              v.problem_body.find("disk is full") != std::string::npos,
          "write error names the folder and the disk: " + v.problem_body);

  // Graphics preflight: a device without what the renderer needs is blocked,
  // whatever the set's state, and the text names each missing requirement.
  {
    const auto caps = graphics_preflight::FakeCapabilities("missing:scalar_block_layout,depth_format");
    Check(caps.has_value(), "fake capabilities parse");
    const graphics_preflight::Result failed = graphics_preflight::Evaluate(*caps, false);
    for (const PrepareState state : {PrepareState::Review, PrepareState::Idle, PrepareState::Failed}) {
      PrepareSnapshot snap;
      snap.state = state;
      v = BuildPrepareView(snap, needed, 510'000'000, catalog, &failed);
      Check(v.mode == PrepareView::Mode::Blocked && !v.show_start && v.show_problem && !v.show_facts &&
                Resolved(v.title) && Resolved(v.problem_body),
            "graphics blocked shape" + at);
    }
    if (locale == "en") {
      Check(v.title == "This graphics device cannot run the game", "graphics title: " + v.title);
      Check(v.problem_body.find("scalar block layout") != std::string::npos &&
                v.problem_body.find("D32_SFLOAT_S8_UINT") != std::string::npos &&
                v.problem_body.find("Test GPU") != std::string::npos &&
                v.problem_body.find("Update your graphics driver") != std::string::npos,
            "graphics body names what is missing: " + v.problem_body);
    }
    const graphics_preflight::Result passed =
        graphics_preflight::Evaluate(*graphics_preflight::FakeCapabilities("pass"), false);
    v = BuildPrepareView(review, needed, 510'000'000, catalog, &passed);
    Check(v.mode == PrepareView::Mode::Consent, "a passing preflight leaves the consent screen" + at);
    Check(Resolved(catalog.Translate("launcher.play.graphics.label")) &&
              Resolved(catalog.Translate("launcher.play.graphics.body")),
          "graphics play notice resolves" + at);
  }

  TranslationEvaluation unavailable;
  unavailable.status = TranslationStatus::Unavailable;
  v = BuildPrepareView(review, unavailable, 0, catalog);
  Check(v.mode == PrepareView::Mode::Blocked && !v.show_start && v.show_problem && !v.show_facts &&
            Resolved(v.title) && Resolved(v.problem_body),
        "blocked shape" + at);

  for (const TranslationStatus status : {TranslationStatus::Needed, TranslationStatus::Stale,
                                         TranslationStatus::Damaged, TranslationStatus::Unavailable})
    Check(Resolved(catalog.Translate(PlayPrepareNoticeKey(status))), "play notice resolves" + at);
  Check(std::string(PlayPrepareNoticeKey(TranslationStatus::Ready)).empty(), "no notice when ready");
  Check(Resolved(catalog.Translate("launcher.play.prepare.label")), "notice label" + at);
  for (const char* key : {"title", "body", "keep", "stop"})
    Check(Resolved(catalog.Translate(std::string("launcher.modal.stop_prepare.") + key)), std::string("modal ") + key + at);
}

}  // namespace

int main() {
  LocalizationCatalog catalog(LauncherEnglishCatalog());
  TestModes(catalog, "en");
  for (const char* pseudo : {"qps-ploc", "qps-plocm"}) {
    catalog.SetLocale(pseudo);
    TestModes(catalog, pseudo);
  }
  Check(PrepareBytesText(130'000'000) == "130 MB" && PrepareBytesText(1'250'000'000) == "1.2 GB", "bytes text");
  Check(PrepareCountText(4466) == "4,466" && PrepareCountText(12) == "12" && PrepareCountText(1000000) == "1,000,000",
        "count text");
  if (g_failures) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "native_translation_view: ok\n";
  return 0;
}
