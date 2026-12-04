// Launcher-owned presentation data for settings rows (plan M4).
//
// settings/launcher-presentation.tsv is keyed by stable_id and says only how a
// row is SHOWN: which catalog keys carry its label / help / detail / effect
// words, whether A toggles or opens a picker, and whether the native renderer
// uses it. It never says what a row IS: owner, scope, lifecycle and
// capability stay in the authority tables (settings/product-settings*.tsv,
// setting_schema.cpp). A row with no presentation entry does not appear.
//
// The TSV is the single source: CMake embeds it into a generated header, so the
// shipped binary needs no data file beside it, and tests/test_launcher_presentation.py
// checks the TSV against the authority tables and the English catalog.
//
// A future enum row (for example "Frame pacing": FIFO default, MAILBOX option)
// is one schema row + one adapter + one line here + its catalog keys; nothing
// in this file or the view changes shape.

#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// Whether a setting changes anything when the stage runs the native renderer.
// "Inert" rows are hidden by default (plan M4 / release gap B2): the player is
// never shown a control that does nothing. Flip the TSV cell to `used` when a
// native consumer lands.
// "Only" rows exist solely for the native renderer and are hidden on the
// emulated-GPU stage.
enum class NativeStageUse { Used, Inert, Only };

// How A treats a row: Toggle steps to the next value (two states), Choice opens
// the value picker.
enum class SettingInteraction { Toggle, Choice };

struct SettingPresentation {
  std::string stable_id;
  std::string label_key;
  std::string help_key;
  std::string detail_key;
  std::string effect_key;
  std::string dependency_key;  // empty: no dependency note
  SettingInteraction interaction = SettingInteraction::Choice;
  NativeStageUse native_stage = NativeStageUse::Used;
};

struct PresentationParse {
  std::vector<SettingPresentation> rows;
  std::string error;
  [[nodiscard]] bool ok() const { return error.empty(); }
};

// Strict: exact header, eight columns per row, known enum words, no duplicate
// stable_id, every key non-empty except dependency_key.
[[nodiscard]] PresentationParse ParseLauncherPresentation(std::string_view tsv);

// The embedded table, parsed once.
[[nodiscard]] std::span<const SettingPresentation> LauncherPresentation();
[[nodiscard]] const SettingPresentation* FindSettingPresentation(
    std::string_view stable_id);

// True when the stage beside the launcher carries a launch.args file: the
// native build's launch contract (recomp/build/src/launcher/stage_arguments.h).
// The supervisor reads the same file from the directory of the game binary,
// which is the directory of thps_p8_launch, which is the launcher's program root.
[[nodiscard]] bool IsNativeStage(const std::filesystem::path& program_root);

}  // namespace thps
