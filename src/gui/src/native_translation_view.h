// What the "Prepare graphics" screens say, as data (first-launch translation
// plan, M5). Pure: a snapshot of the session and the catalog go in, strings and
// a few flags come out, so the v1 shell and the legacy panel render the same
// words and a test can check them without a window.

#pragma once

#include <cstdint>
#include <string>

#include "graphics_preflight.h"
#include "localization_catalog.h"
#include "native_translation_session.h"

namespace thps {

struct PrepareView {
  enum class Mode : std::uint8_t {
    Consent,  // what it does, what it costs, [Prepare] [Not now]
    Running,  // progress, [Stop preparing]
    Failed,   // the title and the reason (no facts), [Try again] [Not now]
    Blocked,  // the install or the graphics device cannot prepare at all: reason, [Back]
  };
  Mode mode = Mode::Consent;
  std::string title;
  std::string subtitle;
  struct Fact {
    std::string label, value;
  };
  Fact facts[3];
  bool show_facts = true;
  bool show_progress = false;
  double fraction = 0.0;
  std::string status;  // "Building shaders 1,200 of 4,466"
  std::string eta;     // "About 20 seconds left" / "Estimating time..."
  bool show_problem = false;
  std::string problem_label;
  std::string problem_body;
  bool show_start = false;
  std::string start_label;
  bool show_stop = false;
  std::string stop_label;
  std::string back_label;
};

[[nodiscard]] PrepareView BuildPrepareView(const PrepareSnapshot& snapshot,
                                           const TranslationEvaluation& evaluation,
                                           std::uint64_t estimated_bytes,
                                           const LocalizationCatalog& catalog,
                                           const graphics_preflight::Result* preflight = nullptr);

// "130 MB" / "1.2 GB", decimal units to match what a file manager shows.
[[nodiscard]] std::string PrepareBytesText(std::uint64_t bytes);
// "1,234" with a thousands separator.
[[nodiscard]] std::string PrepareCountText(std::uint64_t value);
// Catalog key of the notice the Play section shows when the step is needed.
[[nodiscard]] const char* PlayPrepareNoticeKey(TranslationStatus status) noexcept;

}  // namespace thps
