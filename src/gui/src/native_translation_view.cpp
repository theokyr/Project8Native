#include "native_translation_view.h"

#include <cstdio>

namespace thps {

std::string PrepareBytesText(std::uint64_t bytes) {
  char buf[64];
  const double gb = double(bytes) / 1e9;
  if (gb >= 1.0) std::snprintf(buf, sizeof(buf), "%.1f GB", gb);
  else std::snprintf(buf, sizeof(buf), "%.0f MB", double(bytes) / 1e6);
  return buf;
}

std::string PrepareCountText(std::uint64_t value) {
  std::string digits = std::to_string(value), out;
  for (std::size_t i = 0; i < digits.size(); ++i) {
    if (i && (digits.size() - i) % 3 == 0) out.push_back(',');
    out.push_back(digits[i]);
  }
  return out;
}

const char* PlayPrepareNoticeKey(TranslationStatus status) noexcept {
  switch (status) {
    case TranslationStatus::Needed: return "launcher.play.prepare.needed";
    case TranslationStatus::Stale: return "launcher.play.prepare.stale";
    case TranslationStatus::Damaged: return "launcher.play.prepare.damaged";
    case TranslationStatus::Unavailable: return "launcher.play.prepare.unavailable";
    case TranslationStatus::Ready: break;
  }
  return "";
}

namespace {

std::string EtaText(const LocalizationCatalog& catalog, std::int64_t seconds) {
  if (seconds < 0) return catalog.Translate("launcher.prepare.eta.unknown");
  if (seconds < 90)
    return catalog.Format("launcher.prepare.eta.seconds",
                          {{"seconds", std::to_string(seconds < 5 ? 5 : seconds)}});
  return catalog.Format("launcher.prepare.eta.minutes",
                        {{"minutes", std::to_string((seconds + 30) / 60)}});
}

}  // namespace

PrepareView BuildPrepareView(const PrepareSnapshot& snapshot,
                             const TranslationEvaluation& evaluation,
                             std::uint64_t estimated_bytes,
                             const LocalizationCatalog& catalog,
                             const graphics_preflight::Result* preflight) {
  PrepareView view;
  const auto t = [&](const char* key) { return catalog.Translate(key); };
  view.back_label = t("launcher.prepare.button.back");
  view.stop_label = t("launcher.prepare.button.stop");

  if (snapshot.state == PrepareState::Running) {
    view.mode = PrepareView::Mode::Running;
    view.title = t("launcher.prepare.title.running");
    view.subtitle = t("launcher.prepare.subtitle.running");
    view.show_facts = false;
    view.show_progress = true;
    view.fraction = snapshot.fraction;
    const std::string& phase = snapshot.phase;
    if (phase == "translate" && snapshot.total > 0) {
      view.status = catalog.Format("launcher.prepare.status.translate",
                                   {{"done", PrepareCountText(snapshot.done)},
                                    {"total", PrepareCountText(snapshot.total)}});
      view.eta = EtaText(catalog, snapshot.eta_seconds);
    } else if (phase == "cook" && snapshot.total > 0) {
      view.status = catalog.Format("launcher.prepare.status.cook",
                                   {{"done", PrepareCountText(snapshot.done)},
                                    {"total", PrepareCountText(snapshot.total)}});
      view.eta = EtaText(catalog, snapshot.eta_seconds);
    } else if (phase == "cook") {
      view.status = t("launcher.prepare.status.cook_start");
    } else if (phase == "finish") {
      view.status = t("launcher.prepare.status.finish");
    } else if (phase == "generate") {
      view.status = t("launcher.prepare.status.generate");
    } else {
      view.status = t("launcher.prepare.status.read");
    }
    view.show_stop = true;
    return view;
  }

  // Consent-shaped screens share the three facts.
  view.title = t("launcher.prepare.title.consent");
  view.subtitle = t("launcher.prepare.subtitle.consent");
  view.facts[0] = {t("launcher.prepare.fact.what.label"), t("launcher.prepare.fact.what.value")};
  view.facts[1] = {t("launcher.prepare.fact.cost.label"),
                   catalog.Format("launcher.prepare.fact.cost.value",
                                  {{"space", PrepareBytesText(estimated_bytes)}})};
  view.facts[2] = {t("launcher.prepare.fact.privacy.label"),
                   t("launcher.prepare.fact.privacy.value")};

  // The device cannot run the native renderer: nothing to prepare or play.
  if (preflight && preflight->ran && !preflight->passed) {
    view.mode = PrepareView::Mode::Blocked;
    view.show_facts = false;
    view.title = t("launcher.graphics.title");
    view.subtitle = "";
    view.show_problem = true;
    view.problem_label = t("launcher.prepare.banner.problem");
    view.problem_body = graphics_preflight::ProblemText(*preflight, catalog);
    return view;
  }
  if (snapshot.state == PrepareState::Failed) {
    view.mode = PrepareView::Mode::Failed;
    // The reason replaces the facts: a message that names a folder would push
    // Try again / Not now off a 720-line screen.
    view.show_facts = false;
    view.show_problem = true;
    view.problem_label = t("launcher.prepare.banner.problem");
    const std::string key =
        std::string("launcher.prepare.fail.") + PrepareFailureName(snapshot.failure);
    if (snapshot.failure == PrepareFailure::NoSpace) {
      view.problem_body = catalog.Format(
          key, {{"needed", PrepareBytesText(snapshot.needed_bytes)},
                {"free", PrepareBytesText(snapshot.free_bytes)},
                {"folder", snapshot.space_folder.string()}});
    } else if (snapshot.failure == PrepareFailure::WriteError) {
      view.problem_body = catalog.Format(key, {{"folder", snapshot.space_folder.string()}});
    } else {
      view.problem_body = t(key.c_str());
    }
    view.show_start = true;
    view.start_label = t("launcher.prepare.button.retry");
    return view;
  }
  if (evaluation.status == TranslationStatus::Unavailable) {
    view.mode = PrepareView::Mode::Blocked;
    view.show_facts = false;
    view.title = t("launcher.prepare.title.blocked");
    view.subtitle = "";
    view.show_problem = true;
    view.problem_label = t("launcher.prepare.banner.problem");
    view.problem_body = t("launcher.prepare.fail.unavailable");
    return view;
  }
  view.mode = PrepareView::Mode::Consent;
  view.show_start = true;
  view.start_label = t("launcher.prepare.button.start");
  return view;
}

}  // namespace thps
