// The v1 Settings view model and its RML (plan M4). Pure: no RmlUi, no SDL, no
// clock. It joins four things the launcher already owns -
//
//   * the composed schema rows (ComposeLauncherSettingsRows: which rows exist
//     and their element ids),
//   * the requested state (LauncherSettingsModel),
//   * the launcher-owned presentation table (launcher_presentation),
//   * the message catalog,
//
// - into rows that say what the player sees: label, the value chip with
// "Game default" resolved into words, a changed marker, and the detail pane's
// facts. It also decides which rows the native renderer makes pointless and
// removes them (release gap B2): the player is never shown a setting that does
// nothing.

#pragma once

#include <string>
#include <vector>

#include "launcher_presentation.h"
#include "launcher_settings_model.h"
#include "launcher_settings_rows.h"
#include "localization_catalog.h"
#include "settings.h"

namespace thps {

struct SettingsViewRow {
  std::string stable_id;
  std::string page;
  // Element ids: the activation button (also what Resolve... maps), its parts.
  std::string action_id;
  std::string label_id;
  std::string value_id;
  std::string dot_id;
  std::string state_id;
  std::string label;
  std::string value;       // chip text, "Game default (720p)" when unset
  std::string default_words;  // what the default means right now
  bool changed = false;
  bool toggle = false;     // A steps; otherwise A opens the picker
  // Detail pane.
  std::string help;
  std::string detail;
  std::string effect;      // "Next time you press Play"
  std::string dependency;  // empty when none
  // The picker: every choice's text and the current position.
  std::vector<std::string> choice_labels;
  std::size_t current = 0;
  bool synthetic = false;  // layout-gate filler, never editable
};

struct SettingsViewGroup {
  std::string page;
  std::string element_id;
  std::string title;
  std::vector<SettingsViewRow> rows;
};

struct SettingsView {
  std::vector<SettingsViewGroup> groups;
  // Labels of rows removed because the native renderer does not use them.
  std::vector<std::string> hidden_labels;
  std::string rml;  // groups and rows, ready for #settings_rows
  std::string error;

  [[nodiscard]] bool ok() const { return error.empty(); }
  [[nodiscard]] const SettingsViewRow* Find(std::string_view stable_id) const;
  [[nodiscard]] const SettingsViewRow* FindByElement(
      std::string_view element_id) const;
  [[nodiscard]] std::size_t RowCount() const;
};

// `native_stage`: the stage runs the native renderer (IsNativeStage). Rows whose
// presentation says `inert` there are left out, and a group with no remaining
// rows is left out with them.
[[nodiscard]] SettingsView BuildSettingsView(
    const LauncherSettingsRows& composed, const LauncherSettingsModel& model,
    const std::vector<DisplayOption>& displays,
    const LocalizationCatalog& catalog, bool native_stage);

// Words for the "More options" detail: the game's own menu, and (native only)
// which rows are hidden and why.
[[nodiscard]] std::string MoreOptionsDetail(const SettingsView& view,
                                            const LocalizationCatalog& catalog);

// Layout-gate filler: appends `count` display-only rows to a group named
// "Synthetic" so a future crowd of proven rows cannot overflow unseen. Used by
// the test hook only; the rows have no stable id the authority knows.
void AppendSyntheticSettingsRows(SettingsView& view, int count,
                                 const LocalizationCatalog& catalog);

// The words for one value of a row (also the picker's item text).
[[nodiscard]] std::string SettingChoiceLabel(
    LauncherSettingAdapter adapter, const std::optional<std::string>& stored,
    const LauncherSettingsModel& model,
    const std::vector<DisplayOption>& displays,
    const LocalizationCatalog& catalog);

// What "Game default" means for a row right now ("720p", "Windowed", ...).
[[nodiscard]] std::string ResolveDefaultLabel(
    LauncherSettingAdapter adapter, const LauncherSettingsModel& model,
    const LocalizationCatalog& catalog);

}  // namespace thps
