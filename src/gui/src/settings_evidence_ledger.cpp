#include "settings_evidence_ledger.h"

#include <algorithm>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace thps::settings_evidence {
namespace {

// Proven entries mirror (but do not redefine) the accepted product schema.
// The first six remain the complete launcher-owned subset; other owner types
// do not thereby acquire launcher persistence or argv authority. The remaining
// entries are blocked stock candidates or family-level commitments. Empty
// accepted_stable_id is the machine-enforced distinction between evidence work
// and a setting that is safe to expose through its declared owner.
constexpr Record kRecords[] = {
    {kLedgerVersion, "proven.display.window_size", Disposition::Proven,
     "display", 10, 1, "display.window_size", {}, "EV-LAUNCHER-SCHEMA-V1",
     "typed launcher row with round-trip and argv coverage",
     "remain Proven only while the schema row and acceptance fixture agree",
     "launcher.window_size.round_trip_and_argv",
     "schema ID, validator, argv contract, or fixture changes"},
    {kLedgerVersion, "proven.display.monitor", Disposition::Proven, "display",
     10, 2, "display.monitor", {}, "EV-LAUNCHER-SCHEMA-V1",
     "typed launcher row with ordinal and missing-display coverage",
     "remain Proven only while zero-based storage and one-based argv translation are tested",
     "launcher.monitor.ordinal_translation_and_missing_display",
     "schema ID, ordinal convention, argv contract, or fixture changes"},
    {kLedgerVersion, "proven.display.mode", Disposition::Proven, "display", 10,
     3, "display.mode", {}, "EV-LAUNCHER-SCHEMA-V1",
     "typed launcher row with tri-state persistence coverage",
     "remain Proven only while unset preserves the runtime default",
     "launcher.display_mode.tristate_round_trip",
     "schema ID, default semantics, argv contract, or fixture changes"},
    {kLedgerVersion, "proven.display.output_fit", Disposition::Proven,
     "display", 10, 4, "display.output_fit", {},
     "EV-LAUNCHER-OUTPUT-FIT-V263",
     "typed launcher row with exact presenter argument and immutable current-run readback",
     "remain Proven only while the enum contract, explicit default argv, and typed cvar readback agree",
     "launcher.output_fit.presenter_argument_and_current_run_readback",
     "schema ID, enum values, presenter argv mapping, cvar type, or fixture changes"},
    {kLedgerVersion, "proven.internal.compatibility_sync", Disposition::Proven,
     "display", 10, 5, "internal.compatibility_sync",
     {}, "EV-LAUNCHER-SCHEMA-V1",
     "typed diagnostic compatibility row; not presenter VSync or frame limit",
     "remain Proven only while the row is internal compatibility and cannot masquerade as product VSync",
     "launcher.compatibility_sync.not_presenter_vsync_or_frame_cap",
     "schema ID, classification, argv meaning, or fixture changes"},
    {kLedgerVersion, "proven.display.aspect", Disposition::Proven,
     "display", 10, 9, "display.aspect", {},
     "EV-NATIVE-ASPECT",
     "host 16:9/16:10/21:9 and Deck 1280x800 captures; fill keeps the 3D shape (title projection and frustum follow the surface), letterbox keeps 16:9 with bars, stretch is the original stretched picture",
     "admit only a launcher-owned ProcessRestart StringEnum (fill, letterbox, stretch) whose value, or the product default when unset, is emitted as --native_aspect=<value> on native stages only",
     "launcher.aspect.native_aspect_argv",
     "schema ID, enum values, native_aspect cvar meaning, default, native-stage gating, or fixture changes"},
    {kLedgerVersion, "proven.graphics.performance_preset", Disposition::Proven,
     "performance", 20, 1, "graphics.performance_preset", {},
     "EV-LAUNCHER-SCHEMA-V1",
     "typed launcher composite with atomic bundle coverage",
     "remain Proven only while the complete current bundle is prevalidated and emitted atomically",
     "launcher.performance_preset.default_on_atomic_bundle",
     "schema ID, bundle membership, default, or fixture changes"},
    {kLedgerVersion, "proven.graphics.frame_pacing", Disposition::Proven,
     "performance", 20, 2, "graphics.frame_pacing", {},
     "EV-FRAME-PACING",
     "MAILBOX vs FIFO on the same binary and images; MAILBOX reduced lost frames, improved level entries and lowered display latency; MAILBOX is the v1 default with FIFO selectable",
     "admit only a launcher-owned ProcessRestart StringEnum whose absence follows the Smooth default (--native_present_mode=1) and whose Classic value emits --native_present_mode=0, on native stages only",
     "launcher.frame_pacing.native_present_mode_argv",
     "schema ID, enum values, native_present_mode cvar meaning (0 FIFO, 1 MAILBOX), default, native-stage gating, or fixture changes"},
    {kLedgerVersion, "proven.graphics.movie_gap_hold", Disposition::Proven,
     "performance", 20, 3, "graphics.movie_gap_hold", {},
     "EV-MOVIE-GAP-HOLD",
     "with native_movie_gap_hold the title -> attract and attract -> main menu switches show no black frame; off, the original game's black frame shows (as on PS3). On is a deliberate deviation, Off the original behaviour",
     "admit only a launcher-owned ProcessRestart Boolean whose value, or the product default On when unset, is emitted as --native_movie_gap_hold=<value> on native stages only",
     "launcher.movie_gap_hold.native_movie_gap_hold_argv",
     "schema ID, native_movie_gap_hold cvar meaning, default, native-stage gating, or fixture changes"},
    {kLedgerVersion, "proven.controls.gamepad_prompt_labels",
     Disposition::Proven, "controls", 50, 4,
     "controls.gamepad_prompt_labels", {},
     "EV-LAUNCHER-GAMEPAD-PROMPT-LABELS-V260",
     "host-owned signed-profile label override reuses V259's exact A/B, B/A, Cross/Circle and positional South/East launcher prompt styles",
     "admit only a launcher-text HotApply preference whose absence uses the producing pad and whose explicit value never identifies a controller family, changes input semantics, or enters title argv",
     "launcher.gamepad_prompt_labels.persisted_live_override",
     "schema ID, canonical label values, profile settings authority, prompt precedence, source transitions, no-argv projection, or acceptance fixture changes"},
    {kLedgerVersion, "proven.launcher.ui_scale", Disposition::Proven, "launcher", 55,
     1, "launcher.ui_scale", {},
     "EV-LAUNCHER-UI-SCALE-M7",
     "host-owned signed-profile text size of 100, 130 or 150 percent; the layout gate renders every v1 screen at 150 percent and under both pseudo-locales with zero allowlisted violations",
     "admit only a launcher-presentation HotApply StringEnum whose absence renders at 100 percent and whose value only scales the launcher density-independent pixel ratio; it never enters title argv",
     "launcher.ui_scale.layout_gate_150",
     "schema ID, canonical values, default, density-ratio application, layout rules, no-argv projection, or acceptance fixture changes"},
    {kLedgerVersion, "proven.launcher.high_contrast", Disposition::Proven, "launcher", 55,
     2, "launcher.high_contrast", {},
     "EV-LAUNCHER-HIGH-CONTRAST-M7",
     "host-owned signed-profile switch to the generated high-contrast token sheet; tools/gen_tokens.py validates every contrast pair and test_tokens.py pins the set",
     "admit only a launcher-presentation HotApply boolean whose absence keeps the default colours and whose value only swaps the launcher token sheet; it never enters title argv",
     "launcher.high_contrast.token_sheet_swap",
     "schema ID, canonical values, default, token sheet selectors, contrast pairs, no-argv projection, or acceptance fixture changes"},
    {kLedgerVersion, "proven.launcher.reduce_motion", Disposition::Proven, "launcher", 55,
     3, "launcher.reduce_motion", {},
     "EV-LAUNCHER-REDUCE-MOTION-M7",
     "host-owned signed-profile switch that holds the Starting and Checking bar segments still and removes button colour transitions",
     "admit only a launcher-presentation HotApply boolean whose absence keeps the standard motion and whose value only changes launcher animation; it never enters title argv",
     "launcher.reduce_motion.static_bars_no_transitions",
     "schema ID, canonical values, default, animated elements, no-argv projection, or acceptance fixture changes"},
    {kLedgerVersion, "proven.launcher.quick_start", Disposition::Proven, "startup", 1,
     1, "launcher.quick_start", {},
     "EV-LAUNCHER-QUICK-START-M8",
     "host-owned signed-profile switch that, once the install is ready and the prepared graphics are valid, shows a short splash and starts Play by itself; B during the splash opens the launcher instead",
     "admit only a launcher-behaviour HotApply boolean whose absence keeps the Play screen and whose value only decides whether the launcher starts Play after the splash; it never enters title argv and never bypasses the Play gates (prepared graphics, running game, clean-up)",
     "launcher.quick_start.splash_then_play",
     "schema ID, canonical values, default, splash duration or cancel input, Play gate order, no-argv projection, or acceptance fixture changes"},
    {kLedgerVersion, "proven.controls.rumble", Disposition::Proven,
     "controls", 50, 1, "controls.rumble", {},
     "EV-RUMBLE-TITLE-SAVE-V238",
     "V238 proves the verified slot-0 preview reaches the stock title-save serializer at globalinfo.options.controllerpreferences[0].vibrationon",
     "admit only the Title-owned SaveSlot schema row; this does not prove visual load restoration, physical hotplug or reassignment, motor output, or all-eight-slot semantics",
     "title-settings-controls-rumble-save",
     "retail revision, slot-0 binding, title-save serializer, or preview/apply bridge changes"},
    {kLedgerVersion, "proven.display.brightness", Disposition::Proven,
     "display", 20, 1, "display.brightness", {},
     "EV-BRIGHTNESS-STATIC-V246",
     "retail default 5 at 355-0020B980.qb.q:2; Xenon row and bounded 0..10 callback at 359-0021B440.qb.q:910-923,1095-1129; ScreenFX mapping for both viewports at 175-00051C40.qb.q:2-29; training and frontend suppression at 633-00393080.qb.q:2663-2668 and 380-00241F20.qb.q:8-20",
     "admit only a Title-owned Session row with exact integer values 0..10 and process-restart recovery to 5; exhaustive corpus absence of a read or write path supports no persistence claim",
     "title-settings-display-brightness-static-contract",
     "retail revision, se_brightness default/range, menu callback, ScreenFX mapping, visibility gates, or persistence-path evidence changes"},
    {kLedgerVersion, "proven.controls.camera.invert_y", Disposition::Proven,
     "controls", 50, 3, "controls.camera.invert_y", {},
     "EV-CAMERA-INVERT-Y-STATIC-V245",
     "V245 static closure maps Xbox Game Profile GSID3 0x10040002 to default_user_axis_inversion: cold start initializes true, a successful read replaces it, and an unavailable or failed later read leaves the current seed unchanged; CameraLookAround construction inherits that seed and exposes islookaroundyinverted/lookaroundsetinverty for current-camera readback and preview; controller-2 sync copies player-0 X/Y only when both skater cameras exist; SC_ResetMode belongs to the separate skatercamera component and the inspected QB reset supplies no inversion value; exhaustive corpus tracing found no GSID3 writer or later default_user_axis_inversion update",
     "admit only a Platform-owned SignedInProfile Y-inversion row: preview and discard affect the current skater camera, while Apply must not write GSID3 or update the global seed; fresh or replaced skater cameras re-inherit the current seed, whose cold-start fallback is true; do not claim clean profile-switch reset, a player-2 writable scope, or non-skater-camera coverage",
     "title-settings-controls-camera-invert-y-platform-seed",
     "retail revision, GSID3 identity or fallback, camera constructor/getter/setter, player-2 sync, reset-component behavior, or platform-writer evidence changes"},
    {kLedgerVersion, "proven.video.subtitles", Disposition::Proven,
     "display", 20, 7, "video.subtitles", {},
     "EV-SUBTITLES-TITLE-SAVE-STATIC-V248",
     "Xenon menus bind the reversed subtitle flag outside network play at 380-00241F20.qb.q:68-74 and 352-00203440.qb.q:58-64,124-131; 524-002A1F20.qb.q:137-145 identifies NO_DISPLAY_CUTSCENE_SUBTITLES as global flag 462; 636-0039CF60.qb.q:205-254 sets suppression at English startup while other locale cleared-state permits subtitles; the movie consumer at 192-00060500.qb.q:40-87 requires a matching subtitle array and lets the 11-entry 531-002A6E60.qb.q:1 forced list bypass Off; the authored cutscene consumer at 282-0019C740.qb.q:1-45 also no-ops when suppressed or text is absent; five local save payloads encode globalflags Array bit 462 and the stock All load path establishes the serializer structural contract",
     "admit only a Title-owned SaveSlot RequestedOnly row behind verified global-flag readback and the non-network menu gate; the locale-conditioned runtime default, subtitle-array/text presence, and forced list remain explicit dependencies; no localized-media, visual-load restoration, cross-slot, universal suppression, or effective-output claim",
     "title-settings-video-subtitles-save-slot-contract",
     "retail revision, menu or toggle path, flag index, locale startup, movie or authored-cutscene consumer, forced list, save GlobalFlags array, or stock All load serializer changes"},
    {kLedgerVersion, "proven.hud.trick_string", Disposition::Proven,
     "display", 20, 4, "hud.trick_string", {},
     "EV-HUD-TRICK-STRING-TITLE-SAVE-STATIC-V249",
     "Xenon binds the reversed TRICK STRING row to NO_DISPLAY_TRICKSTRING at 380-00241F20.qb.q:38-42; 524-002A1F20.qb.q:137-145 identifies it as global flag 417; the generic flag row reads and toggles the live flag at 439-00277400.qb.q:24-27 and 438-002738E0.qb.q:1000-1033; startup at 636-0039CF60.qb.q:205-254 never sets bit 417, establishing the enabled default; the complete consumer set at 443-0027A260.qb.q:1571-1969,2324-2445 gates trick text plus linked score-pot and multiplier feedback; five local save payloads encode the 1024-bit globalflags Array including bit 417 and the stock All load path establishes the serializer structural contract",
     "admit only a Title-owned SaveSlot ProductDefault-true row behind exact live global-flag-417 readback; RequestedAndEffective describes the verified flag state, while linked score-pot and multiplier suppression remains explicit; no visual-load restoration, visual-widget existence, or cross-slot claim",
     "title-settings-hud-trick-string-save-slot-contract",
     "retail revision, row or generic toggle path, flag index, startup default, trick-text/score-pot/multiplier consumer set, save GlobalFlags array, stock All load serializer, or live-readback bridge changes"},

    {kLedgerVersion, "candidate.gameplay.blood", Disposition::TraceRequired,
     "gameplay", 10, 1, {}, "gameplay.blood", "TRACE-BLOOD-REGION-OWNER",
     "Xenon frontend row toggles reversed BLOOD_OFF and is absent for German",
     "promote only after owner, default, serialization, region policy, and every effect consumer are traced",
     "settings.gameplay.blood_region_owner", "retail revision, region, serializer, or consumer changes"},
    {kLedgerVersion, "candidate.hud.score", Disposition::TraceRequired, "display",
     20, 2, {}, "hud.score", "TRACE-XENON-DISPLAY-FLAGS",
     "Xenon display row toggles NO_DISPLAY_HUD; proposed name may be too narrow",
     "promote only after all flag consumers prove the final semantic name, owner, default, and persistence",
     "settings.hud.primary_consumers", "retail revision, HUD tree, flag consumers, or serializer changes"},
    {kLedgerVersion, "candidate.hud.compass", Disposition::TraceRequired, "display",
     20, 3, {}, "hud.compass", "TRACE-XENON-DISPLAY-FLAGS",
     "Xenon row toggles NO_DISPLAY_COMPASS when GameModeEquals is_career",
     "promote only after mode capability, owner, default, and cross-save persistence are traced",
     "settings.hud.compass_mode_owner", "retail revision, game-mode policy, flag consumers, or serializer changes"},
    {kLedgerVersion, "candidate.hud.special_meter", Disposition::TraceRequired,
     "display", 20, 5, {}, "hud.special_meter", "TRACE-XENON-DISPLAY-FLAGS",
     "Xenon display row uses unresolved flag 0x11BE5738 and script 0x05A0064B",
     "promote only after checksum identity, consumers, owner, default, and persistence are resolved",
     "settings.hud.special_meter_identity", "retail revision, checksum dictionary, flag consumers, or serializer changes"},
    {kLedgerVersion, "candidate.hud.balance_meter", Disposition::TraceRequired,
     "display", 20, 6, {}, "hud.balance_meter", "TRACE-XENON-DISPLAY-FLAGS",
     "Xenon row toggles NO_DISPLAY_BALANCE with separate network suppression",
     "promote only after preference ownership is separated from session-derived effective denial",
     "settings.hud.balance_requested_effective", "retail revision, network rules, flag consumers, or serializer changes"},
    {kLedgerVersion, "candidate.network.names_scores", Disposition::TraceRequired,
     "display", 20, 8, {}, "network.names_scores", "TRACE-XENON-DISPLAY-FLAGS",
     "network-only Xenon row binds NO_DISPLAY_NET_SCORES with a singular/plural symbol discrepancy",
     "promote only after exact flag identity, consumers, session capability, owner, and persistence are traced",
     "settings.network.names_scores_identity", "retail revision, network UI, flag identity, or serializer changes"},
    {kLedgerVersion, "candidate.controls.camera.invert_x", Disposition::TraceRequired,
     "controls", 50, 2, {}, "controls.camera.invert_x", "TRACE-CAMERA-OPTION-LIFETIME",
     "Xenon row reaches skater-camera field 0xE7F98AA1 and mutator 0xA10DBA0F when the camera exists",
     "promote only after identities, camera-mode coverage, owner, player propagation, and restoration are traced",
     "settings.controls.camera_invert_x_lifetime", "retail revision, camera class, field identity, or serializer changes"},
    {kLedgerVersion, "family.gameplay", Disposition::TraceRequired, "gameplay",
     10, 0, {}, {}, "GATE-STOCK-OPTIONS-OWNERSHIP",
     "committed product page; stock and host row inventory is unresolved",
     "admit rows only after each stock/host value has a traced binding and exactly one proven scope",
     "settings.gameplay.stock_host_owner_round_trip", "retail revision, region, save schema, or traced binding changes"},
    {kLedgerVersion, "family.display", Disposition::TraceRequired, "display",
     20, 0, {}, {}, "GATE-DISPLAY-PRESENTER-GEOMETRY",
     "committed product page beyond the seven current launcher rows",
     "admit rows only after native presenter and geometry capabilities report requested and effective state",
     "settings.display.geometry_presenter_matrix", "RHI, presenter, output geometry, or capability contract changes"},
    {kLedgerVersion, "family.graphics", Disposition::TraceRequired, "graphics",
     30, 0, {}, {}, "GATE-GRAPHICS-CAPABILITY-OWNERSHIP",
     "committed product page; quality and HDR ownership is unresolved",
     "admit rows only after renderer ownership, truthful capability predicates, and requested/effective behavior are proven",
     "settings.graphics.backend_quality_hdr_matrix", "renderer, shader cooker, backend, or capability contract changes"},
    {kLedgerVersion, "family.audio", Disposition::TraceRequired, "audio", 40,
     0, {}, {}, "GATE-FMOD-BUS-OWNERSHIP",
     "committed product page; title mixer group ownership requires tracing",
     "admit rows only after named FMOD buses or real backend capabilities are traced without host-gain approximation",
     "settings.audio.bus_device_focus_matrix", "audio bank, FMOD graph, backend, or device contract changes"},
    {kLedgerVersion, "family.controls", Disposition::TraceRequired, "controls",
     50, 0, {}, {}, "GATE-SEMANTIC-ACTION-BINDINGS",
     "committed product page; complete action and device census is unresolved",
     "admit rows only after semantic actions, persistence owner, conflicts, glyph identity, and input epochs are proven",
     "settings.controls.action_device_round_trip", "action table, input router, device taxonomy, or binding format changes"},
    {kLedgerVersion, "family.accessibility", Disposition::TraceRequired,
     "accessibility", 60, 0, {}, {}, "GATE-ACCESSIBILITY-EFFECT-LEDGER",
     "committed product page; every effect requires a named implementing subsystem",
     "admit rows only when effect, exclusions, lifecycle, recovery, and acceptance fixture are individually identified",
     "settings.accessibility.effect_and_layout_matrix", "effect implementation, title-state exclusions, UI geometry, or policy changes"},
    {kLedgerVersion, "family.language", Disposition::TraceRequired, "language",
     70, 0, {}, {}, "GATE-TITLE-LOCALE-MEDIA-MAPPING",
     "committed product page; disc suffix, font, subtitle, and audio availability require proof",
     "admit rows only after locale packages, encoding/font path, media capabilities, scope, and lifecycle are proven",
     "settings.language.locale_font_media_matrix", "region, locale packages, font encoding, or installed media changes"},
    {kLedgerVersion, "family.profiles", Disposition::TraceRequired, "profiles",
     80, 0, {}, {}, "GATE-PROFILE-SAVE-OWNERSHIP",
     "committed product page; profile versus save-slot ownership requires tracing",
     "admit rows only after profile identity, save ownership, sign-in transition, migration, and atomic recovery are proven",
     "settings.profiles.signin_migration_recovery", "profile schema, save serializer, sign-in service, or root policy changes"},
    {kLedgerVersion, "family.mods", Disposition::TraceRequired, "mods", 90, 0,
     {}, {}, "GATE-CONTENT-ORDER-AND-TRUST",
     "committed product page; content order and title binding are unresolved",
     "admit rows only after ordered content roots, manifest ownership, trust policy, restart lifecycle, and rollback are proven",
     "settings.mods.order_conflict_rollback", "content schema, loader order, trust policy, or package ABI changes"},
    {kLedgerVersion, "family.achievements", Disposition::TraceRequired,
     "achievements", 100, 0, {}, {}, "GATE-ACHIEVEMENT-IDENTITY-RECONCILIATION",
     "committed platform page; stock achievement identity and reconciliation require proof",
     "admit rows only after stock IDs, platform mapping, offline/online reconciliation, and modded-session policy are proven",
     "settings.achievements.offline_online_modded", "platform service, stock identity map, or reconciliation policy changes"},
    {kLedgerVersion, "family.about_updates_licenses", Disposition::TraceRequired,
     "about_updates_licenses", 110, 0, {}, {}, "GATE-RELEASE-PROVENANCE-UPDATE",
     "committed product page family for identity, updates, support, and licenses",
     "admit rows only after release identity, signed update/rollback, payload inventory, notices, and support export contracts are proven",
     "settings.about_updates_licenses.package_recovery", "release manifest, signing root, updater protocol, payload, or notice inventory changes"},
};

std::string Escape(std::string_view value) {
  std::string out = "\"";
  for (char c : value) {
    if (c == '\\' || c == '"') out += '\\';
    if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  out += '"';
  return out;
}

std::string Clean(std::string_view value) {
  std::string out(value);
  std::replace(out.begin(), out.end(), '\t', ' ');
  std::replace(out.begin(), out.end(), '\n', ' ');
  std::replace(out.begin(), out.end(), '\r', ' ');
  return out;
}

std::vector<const Record *> Ordered(std::span<const Record> records) {
  std::vector<const Record *> out;
  for (const auto &record : records) out.push_back(&record);
  std::stable_sort(out.begin(), out.end(), [](const Record *a, const Record *b) {
    if (a->disposition != b->disposition)
      return a->disposition == Disposition::Proven;
    if (a->page_order != b->page_order) return a->page_order < b->page_order;
    if (a->row_order != b->row_order) return a->row_order < b->row_order;
    return a->record_id < b->record_id;
  });
  return out;
}

} // namespace

std::string_view ToString(Disposition value) {
  switch (value) {
  case Disposition::Proven: return "Proven";
  case Disposition::TraceRequired: return "TraceRequired";
  }
  return "unknown";
}

std::span<const Record> ProductSettingsEvidenceLedger() { return kRecords; }

std::vector<ValidationIssue> Validate(std::span<const Record> records) {
  std::vector<ValidationIssue> issues;
  std::unordered_set<std::string_view> ids;
  std::unordered_set<std::string_view> accepted_ids;
  std::unordered_set<std::string_view> candidate_ids;
  for (const auto &record : records) {
    auto issue = [&](std::string message) {
      issues.push_back({std::string(record.record_id), std::move(message)});
    };
    if (record.ledger_version != kLedgerVersion) issue("ledger version differs");
    if (record.record_id.empty() || !ids.insert(record.record_id).second)
      issue("record_id is empty or duplicated");
    if (record.page.empty() || record.evidence_id.empty() ||
        record.evidence_summary.empty() || record.decision_rule.empty() ||
        record.required_fixture.empty() || record.invalidation_conditions.empty())
      issue("required evidence field is empty");
    if (record.disposition == Disposition::Proven) {
      if (record.accepted_stable_id.empty()) issue("Proven record lacks accepted stable ID");
      else if (!accepted_ids.insert(record.accepted_stable_id).second)
        issue("accepted stable ID is duplicated");
      if (!record.candidate_stable_id.empty())
        issue("Proven record must not retain a candidate stable ID");
      if (record.row_order == 0) issue("Proven record must identify a concrete row");
    } else {
      if (!record.accepted_stable_id.empty())
        issue("TraceRequired family must not claim an accepted stable ID");
      if (record.candidate_stable_id.empty() && record.row_order != 0)
        issue("TraceRequired family marker must use row zero");
      if (!record.candidate_stable_id.empty() && record.row_order == 0)
        issue("TraceRequired stock candidate must identify its observed row order");
      if (!record.candidate_stable_id.empty() &&
          !candidate_ids.insert(record.candidate_stable_id).second)
        issue("candidate stable ID is duplicated");
    }
  }
  return issues;
}

std::string RenderTsv(std::span<const Record> records) {
  std::ostringstream out;
  out << "disposition\tpage\tpage_order\trow_order\trecord_id\taccepted_stable_id\tcandidate_stable_id\tevidence_id\tevidence_summary\tdecision_rule\trequired_fixture\tinvalidation_conditions\n";
  for (const Record *record : Ordered(records)) {
    out << ToString(record->disposition) << '\t' << Clean(record->page) << '\t'
        << record->page_order << '\t' << record->row_order << '\t'
        << Clean(record->record_id) << '\t' << Clean(record->accepted_stable_id)
        << '\t' << Clean(record->candidate_stable_id) << '\t'
        << Clean(record->evidence_id) << '\t'
        << Clean(record->evidence_summary) << '\t' << Clean(record->decision_rule)
        << '\t' << Clean(record->required_fixture) << '\t'
        << Clean(record->invalidation_conditions) << '\n';
  }
  return out.str();
}

std::string RenderJson(std::span<const Record> records) {
  std::ostringstream out;
  out << "{\"ledger_version\":" << kLedgerVersion << ",\"records\":[";
  bool first = true;
  for (const Record *record : Ordered(records)) {
    if (!first) out << ',';
    first = false;
    out << "{\"disposition\":" << Escape(ToString(record->disposition))
        << ",\"page\":" << Escape(record->page)
        << ",\"page_order\":" << record->page_order
        << ",\"row_order\":" << record->row_order
        << ",\"record_id\":" << Escape(record->record_id)
        << ",\"accepted_stable_id\":" << Escape(record->accepted_stable_id)
        << ",\"candidate_stable_id\":" << Escape(record->candidate_stable_id)
        << ",\"evidence_id\":" << Escape(record->evidence_id)
        << ",\"evidence_summary\":" << Escape(record->evidence_summary)
        << ",\"decision_rule\":" << Escape(record->decision_rule)
        << ",\"required_fixture\":" << Escape(record->required_fixture)
        << ",\"invalidation_conditions\":" << Escape(record->invalidation_conditions)
        << '}';
  }
  out << "]}\n";
  return out.str();
}

std::string RenderProductSettingsEvidenceTsv() {
  return RenderTsv(ProductSettingsEvidenceLedger());
}
std::string RenderProductSettingsEvidenceJson() {
  return RenderJson(ProductSettingsEvidenceLedger());
}

} // namespace thps::settings_evidence
