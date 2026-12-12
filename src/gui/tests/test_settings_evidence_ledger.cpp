#include "../src/settings_evidence_ledger.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::fprintf(stderr, "settings evidence ledger test failed: %s\n", message);
    std::exit(1);
  }
}

} // namespace

int main(int argc, char **argv) {
  using namespace thps::settings_evidence;
  if (argc == 2 && std::strcmp(argv[1], "--dump-settings-evidence-ledger") == 0) {
    std::fputs(RenderProductSettingsEvidenceJson().c_str(), stdout);
    return 0;
  }
  Check(argc == 1, "usage: test [--dump-settings-evidence-ledger]");

  const auto records = ProductSettingsEvidenceLedger();
  Check(Validate(records).empty(), "canonical ledger validates");
  Check(records.size() == 37,
        "ledger retains nineteen proven rows, seven observed candidates, and eleven committed families");

  std::size_t proven = 0;
  std::size_t trace_required = 0;
  std::vector<std::string_view> proven_ids;
  std::vector<std::string_view> family_ids;
  std::vector<std::string_view> candidate_ids;
  for (const auto &record : records) {
    if (record.disposition == Disposition::Proven) {
      ++proven;
      proven_ids.push_back(record.accepted_stable_id);
    } else {
      ++trace_required;
      Check(record.accepted_stable_id.empty(),
            "blocked record never impersonates an accepted schema row");
      if (record.candidate_stable_id.empty()) {
        family_ids.push_back(record.record_id);
        Check(record.row_order == 0, "family remains a marker rather than an invented row");
      } else {
        candidate_ids.push_back(record.candidate_stable_id);
        Check(record.row_order != 0, "stock candidate retains an observed row position");
      }
    }
  }
  Check(proven == 19 && trace_required == 18, "dispositions are exact");
  const std::vector<std::string_view> expected_proven = {
      "display.window_size", "display.monitor", "display.mode",
      "display.output_fit", "internal.compatibility_sync", "display.aspect", "graphics.performance_preset",
      "graphics.frame_pacing", "graphics.movie_gap_hold", "controls.gamepad_prompt_labels",
      "launcher.ui_scale", "launcher.high_contrast", "launcher.reduce_motion",
      "launcher.quick_start", "controls.rumble", "display.brightness", "controls.camera.invert_y",
      "video.subtitles", "hud.trick_string"};
  Check(proven_ids == expected_proven,
        "Proven section contains fourteen launcher rows and five bounded non-launcher rows");
  const std::vector<std::string_view> expected_candidates = {
      "gameplay.blood", "hud.score", "hud.compass",
      "hud.special_meter", "hud.balance_meter",
      "network.names_scores",
      "controls.camera.invert_x"};
  Check(candidate_ids == expected_candidates,
        "all unresolved observed Xenon candidates remain visible but unaccepted");
  const auto prompt_labels = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.controls.gamepad_prompt_labels";
      });
  Check(prompt_labels != records.end() &&
            prompt_labels->accepted_stable_id ==
                "controls.gamepad_prompt_labels" &&
            prompt_labels->page == "controls" &&
            prompt_labels->page_order == 50 &&
            prompt_labels->row_order == 4 &&
            prompt_labels->evidence_id ==
                "EV-LAUNCHER-GAMEPAD-PROMPT-LABELS-V260" &&
            prompt_labels->evidence_summary.find("A/B, B/A, Cross/Circle") !=
                std::string_view::npos &&
            prompt_labels->decision_rule.find("producing pad") !=
                std::string_view::npos &&
            prompt_labels->decision_rule.find("never identifies a controller family") !=
                std::string_view::npos &&
            prompt_labels->decision_rule.find("enters title argv") !=
                std::string_view::npos &&
            prompt_labels->required_fixture ==
                "launcher.gamepad_prompt_labels.persisted_live_override",
        "prompt-label admission is bounded to exact launcher text and no title/input-family claim");
  const auto rumble = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.controls.rumble";
      });
  Check(rumble != records.end() &&
            rumble->accepted_stable_id == "controls.rumble" &&
            rumble->evidence_summary.find(
                "globalinfo.options.controllerpreferences[0].vibrationon") !=
                std::string_view::npos &&
            rumble->decision_rule.find("does not prove visual load restoration") !=
                std::string_view::npos &&
            rumble->decision_rule.find("physical hotplug or reassignment") !=
                std::string_view::npos &&
            rumble->decision_rule.find("motor output") !=
                std::string_view::npos &&
            rumble->decision_rule.find("all-eight-slot semantics") !=
                std::string_view::npos,
        "rumble admission is bounded to its title-save owner and slot-0 schema contract");
  const auto brightness = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.display.brightness";
      });
  Check(brightness != records.end() &&
            brightness->accepted_stable_id == "display.brightness" &&
            brightness->evidence_summary.find("355-0020B980.qb.q:2") !=
                std::string_view::npos &&
            brightness->evidence_summary.find(
                "359-0021B440.qb.q:910-923,1095-1129") !=
                std::string_view::npos &&
            brightness->evidence_summary.find("175-00051C40.qb.q:2-29") !=
                std::string_view::npos &&
            brightness->evidence_summary.find(
                "633-00393080.qb.q:2663-2668") !=
                std::string_view::npos &&
            brightness->evidence_summary.find("380-00241F20.qb.q:8-20") !=
                std::string_view::npos &&
            brightness->decision_rule.find("no persistence claim") !=
                std::string_view::npos,
        "brightness admission is bounded to the complete static session contract");
  const auto camera_invert_y = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.controls.camera.invert_y";
      });
  Check(camera_invert_y != records.end() &&
            camera_invert_y->accepted_stable_id ==
                "controls.camera.invert_y" &&
            camera_invert_y->evidence_summary.find("GSID3 0x10040002") !=
                std::string_view::npos &&
            camera_invert_y->evidence_summary.find(
                "cold start initializes true") != std::string_view::npos &&
            camera_invert_y->evidence_summary.find(
                "failed later read leaves the current seed unchanged") !=
                std::string_view::npos &&
            camera_invert_y->evidence_summary.find(
                "CameraLookAround construction inherits") !=
                std::string_view::npos &&
            camera_invert_y->evidence_summary.find(
                "controller-2 sync copies player-0 X/Y") !=
                std::string_view::npos &&
            camera_invert_y->evidence_summary.find(
                "SC_ResetMode belongs to the separate skatercamera component") !=
                std::string_view::npos &&
            camera_invert_y->evidence_summary.find("no GSID3 writer") !=
                std::string_view::npos &&
            camera_invert_y->decision_rule.find("Apply must not write GSID3") !=
                std::string_view::npos &&
            camera_invert_y->decision_rule.find(
                "clean profile-switch reset") != std::string_view::npos &&
            camera_invert_y->decision_rule.find(
                "player-2 writable scope") !=
                std::string_view::npos &&
            camera_invert_y->decision_rule.find(
                "non-skater-camera coverage") != std::string_view::npos &&
            camera_invert_y->required_fixture ==
                "title-settings-controls-camera-invert-y-platform-seed",
        "camera Y admission records the complete platform-seed and current-camera boundary");
  const auto subtitles = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.video.subtitles";
      });
  Check(subtitles != records.end() &&
            subtitles->accepted_stable_id == "video.subtitles" &&
            subtitles->evidence_summary.find("380-00241F20.qb.q:68-74") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("352-00203440.qb.q:58-64,124-131") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("524-002A1F20.qb.q:137-145") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("636-0039CF60.qb.q:205-254") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("192-00060500.qb.q:40-87") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("282-0019C740.qb.q:1-45") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("11-entry 531-002A6E60.qb.q:1") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("five local save payloads") !=
                std::string_view::npos &&
            subtitles->evidence_summary.find("stock All load path") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("Title-owned SaveSlot RequestedOnly") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("verified global-flag readback") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("non-network menu gate") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("no localized-media") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("visual-load restoration") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("cross-slot") != std::string_view::npos &&
            subtitles->decision_rule.find("universal suppression") !=
                std::string_view::npos &&
            subtitles->decision_rule.find("effective-output claim") !=
                std::string_view::npos &&
            subtitles->required_fixture ==
                "title-settings-video-subtitles-save-slot-contract",
        "subtitles admission records the complete requested-only title-save boundary");
  const auto trick_string = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.record_id == "proven.hud.trick_string";
      });
  Check(trick_string != records.end() &&
            trick_string->accepted_stable_id == "hud.trick_string" &&
            trick_string->evidence_summary.find("380-00241F20.qb.q:38-42") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("global flag 417") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("438-002738E0.qb.q:1000-1033") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("636-0039CF60.qb.q:205-254") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("443-0027A260.qb.q:1571-1969,2324-2445") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("score-pot and multiplier feedback") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("five local save payloads") !=
                std::string_view::npos &&
            trick_string->evidence_summary.find("stock All load path") !=
                std::string_view::npos &&
            trick_string->decision_rule.find("Title-owned SaveSlot ProductDefault-true") !=
                std::string_view::npos &&
            trick_string->decision_rule.find("exact live global-flag-417 readback") !=
                std::string_view::npos &&
            trick_string->decision_rule.find("linked score-pot and multiplier suppression") !=
                std::string_view::npos &&
            trick_string->decision_rule.find("visual-load restoration") !=
                std::string_view::npos &&
            trick_string->decision_rule.find("cross-slot") !=
                std::string_view::npos &&
            trick_string->required_fixture ==
                "title-settings-hud-trick-string-save-slot-contract",
        "trick-string admission records exact flag ownership and linked feedback boundaries");
  const auto camera_invert_x = std::find_if(
      records.begin(), records.end(), [](const Record &record) {
        return record.candidate_stable_id == "controls.camera.invert_x";
      });
  Check(camera_invert_x != records.end() &&
            camera_invert_x->disposition == Disposition::TraceRequired &&
            camera_invert_x->accepted_stable_id.empty(),
        "camera X inversion remains explicitly TraceRequired");
  const std::vector<std::string_view> expected_families = {
      "family.gameplay", "family.display", "family.graphics", "family.audio",
      "family.controls", "family.accessibility", "family.language",
      "family.profiles", "family.mods", "family.achievements",
      "family.about_updates_licenses"};
  Check(family_ids == expected_families,
        "every named product family stays visible until evidence resolves it");

  Check(RenderProductSettingsEvidenceTsv() == RenderProductSettingsEvidenceTsv(),
        "TSV dump is deterministic");
  const auto json = RenderProductSettingsEvidenceJson();
  Check(json.find("\"ledger_version\":1") != std::string::npos &&
            json.find("\"disposition\":\"TraceRequired\"") != std::string::npos,
        "JSON dump is versioned and exposes blocked disposition");

  std::vector<Record> invalid(records.begin(), records.end());
  const auto candidate_it = std::find_if(
      invalid.begin(), invalid.end(), [](const Record &record) {
        return record.record_id == "candidate.gameplay.blood";
      });
  Check(candidate_it != invalid.end(),
        "hostile fixture finds a TraceRequired candidate by identity");
  if (candidate_it != invalid.end())
    candidate_it->accepted_stable_id = "gameplay.invented";
  Check(!Validate(invalid).empty(),
        "validation rejects a TraceRequired candidate promoted without proof");
  invalid.assign(records.begin(), records.end());
  invalid.pop_back();
  // Generic validation permits subsets; the exact-family assertion above is the
  // regression gate that prevents committed pages silently disappearing.
  Check(Validate(invalid).empty(), "generic validator supports focused fixtures");
  return 0;
}
