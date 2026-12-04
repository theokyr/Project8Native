#include "troubleshooting.h"

namespace thps {

std::vector<TroubleRow> BuildTroubleRows(const TroubleContext& context) {
  std::vector<TroubleRow> rows;
  if (context.graphics_step) {
    const bool missing = context.graphics == TranslationStatus::Needed ||
                         context.graphics == TranslationStatus::Damaged ||
                         context.graphics == TranslationStatus::Unavailable;
    rows.push_back({"ts_prepare", "prepare", TroubleAction::PrepareGraphics,
                    missing});
    rows.push_back({"ts_stale", "stale", TroubleAction::PrepareGraphics,
                    context.graphics == TranslationStatus::Stale});
  }
  rows.push_back({"ts_start", "start", TroubleAction::SupportReport, false});
  rows.push_back({"ts_perf", "perf", TroubleAction::FramePacing, false});
  rows.push_back({"ts_reset", "reset", TroubleAction::ResetSettings, false});
  return rows;
}

}  // namespace thps
