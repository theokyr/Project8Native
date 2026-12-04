// The Troubleshooting list (plan M6, Help section): the common problems from
// KNOWN_ISSUES.md / REPORTING.md, each with exactly one action. Pure: what the
// launcher knows goes in, an ordered list of rows comes out; the app maps an
// action to the screen or modal that already does that job.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "native_translation_session.h"

namespace thps {

enum class TroubleAction : std::uint8_t {
  PrepareGraphics = 0,  // opens the same review screen Play uses
  SupportReport,        // opens the support report preview
  FramePacing,          // Settings, on the Frame pacing row
  ResetSettings,        // the same confirm Settings > Reset all uses
};

struct TroubleRow {
  std::string id;         // element id: ts_prepare, ts_stale, ts_start, ts_perf, ts_reset
  std::string stem;       // catalog: launcher.trouble.<stem>.label / .sub / .now
  TroubleAction action = TroubleAction::SupportReport;
  bool applies_now = false;  // the launcher can see this problem right now
};

struct TroubleContext {
  bool graphics_step = false;  // this build prepares graphics at all (native stage)
  TranslationStatus graphics = TranslationStatus::Ready;
};

[[nodiscard]] std::vector<TroubleRow> BuildTroubleRows(const TroubleContext& context);

}  // namespace thps
