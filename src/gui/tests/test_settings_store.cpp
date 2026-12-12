#include "../src/settings_store.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

int failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  ++failures;
}

void Write(const std::filesystem::path& path, const std::string& text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
}

std::string Read(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), {});
}

struct TempDirectory {
  std::filesystem::path path;
  TempDirectory() {
    static unsigned sequence = 0;
    path = std::filesystem::temp_directory_path() /
           ("thp8-settings-store-test-" + std::to_string(++sequence));
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    std::filesystem::create_directories(path);
  }
  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

void TestMissingAndValidRoundTrip() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Check(thps::LoadSettingsStore(file).status == thps::SettingsLoadStatus::Missing,
        "missing file has a distinct status");

  thps::settings_transaction::Values settings = {
      {"display.window_size", "1080p"}, {"display.monitor", "1"},
      {"display.mode", "false"}, {"internal.compatibility_sync", "true"},
      {"controls.gamepad_prompt_labels", "cross_circle"}};
  const auto write = thps::SaveSettingsStore(file, settings);
  Check(write.ok, "new settings write succeeds");
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid, "written file validates");
  Check(loaded.document.schema_version == 2, "written file has store schema_version");
  Check(loaded.document.values == settings, "canonical sparse values load");
  Check(Read(file).find("[requested]\n\"display.window_size\" = \"1080p\"") !=
            std::string::npos,
        "v2 writes quoted dotted stable IDs in schema row order with quoted canonical scalars");
  const std::string canonical = Read(file);
  Check(canonical.find("\"display.window_size\"") <
            canonical.find("\"display.monitor\"") &&
            canonical.find("\"display.monitor\"") <
                canonical.find("\"display.mode\"") &&
            canonical.find("\"display.mode\"") <
                canonical.find("\"controls.gamepad_prompt_labels\""),
        "canonical persistence order follows CurrentLauncherSettings row order");
}

void TestInvalidPromptLabelsQuarantine() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  // Not a quoted scalar: damage, not another version's value.
  const std::string invalid =
      "schema_version = 2\n[requested]\n"
      "\"controls.gamepad_prompt_labels\" = xbox\n";
  Write(file, invalid);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::InvalidOrCorrupt &&
            loaded.quarantine_complete && !loaded.quarantine_path.empty() &&
            !std::filesystem::exists(file) &&
            Read(loaded.quarantine_path) == invalid,
        "invalid prompt-label values use the ordinary lossless recovery path");
}

// Side by side: a newer version may write a value this build does not offer for a setting it
// knows. That is never a reason to quarantine the file every version shares.
void TestForeignValueIsIgnoredAndKept() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string source =
      "schema_version = 2\n[requested]\n"
      "\"display.window_size\" = \"720p\"\n"
      "\"graphics.frame_pacing\" = \"turbo\" # a later version\n"
      "\"controls.gamepad_prompt_labels\" = \"xbox\"\n";
  Write(file, source);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid && loaded.diagnostics.empty() &&
            loaded.quarantine_path.empty() && Read(file) == source,
        "a well-formed value this build does not offer loads as Valid and nothing is moved");
  Check(loaded.ignored.size() == 2 && loaded.ignored[0].key == "graphics.frame_pacing" &&
            loaded.ignored[1].key == "controls.gamepad_prompt_labels",
        "each foreign value is reported as ignored, not as damage");
  Check(loaded.document.values.size() == 1 &&
            loaded.document.values.at("display.window_size") == "720p" &&
            !loaded.document.values.contains("graphics.frame_pacing"),
        "a foreign value is unset here (this build's default), the rest still applies");

  // The player changes something else: every foreign line survives byte-for-byte.
  auto changed = loaded.document.values;
  changed["display.window_size"] = "1080p";
  const auto saved = thps::SaveSettingsStore(file, changed, &loaded.document);
  const std::string after = Read(file);
  Check(saved.ok && after.find("\"graphics.frame_pacing\" = \"turbo\" # a later version\n") !=
                        std::string::npos &&
            after.find("\"controls.gamepad_prompt_labels\" = \"xbox\"\n") != std::string::npos &&
            after.find("\"display.window_size\" = \"1080p\"\n") != std::string::npos,
        "saving another setting keeps the foreign values for the version that wrote them");
  const auto reloaded = thps::LoadSettingsStore(file);
  Check(reloaded.status == thps::SettingsLoadStatus::Valid && reloaded.ignored.size() == 2,
        "the rewritten file still loads, with the same foreign values ignored");

  // The player sets that very setting here: their choice replaces the foreign one.
  auto chosen = reloaded.document.values;
  chosen["graphics.frame_pacing"] = "classic";
  Check(thps::SaveSettingsStore(file, chosen, &reloaded.document).ok &&
            Read(file).find("turbo") == std::string::npos &&
            Read(file).find("\"graphics.frame_pacing\" = \"classic\"\n") != std::string::npos &&
            Read(file).find("\"controls.gamepad_prompt_labels\" = \"xbox\"\n") != std::string::npos,
        "a choice made here replaces only that setting's foreign value");
}

// The schema number every shipped launcher accepts. They move a higher number aside as "newer"
// and run on defaults, which would wipe a side-by-side player's settings in each older version.
static_assert(thps::kSettingsStoreSchemaVersion == 2,
              "settings.toml schema_version is frozen: grow the store additively (settings_store.h)");

void TestUnknownTextPreserved() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string original =
      "# owner comment\r\n"
      "schema_version = 1 # schema note\r\n"
      "future_root = { opaque = true } # keep byte-for-byte\r\n"
      "\r\n[display]\r\n"
      "resolution = \"720p\" # player note\r\n"
      "future_mode = \"retained\" # future comment\r\n"
      "\r\n[plugin.future]\r\n"
      "payload = [1, 2, 3] # untouched\r\n";
  Write(file, original);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid, "unknown TOML is tolerated");
  auto changed = loaded.document.values;
  changed["display.window_size"] = "1440p";
  changed["display.monitor"] = "2";
  const auto write = thps::SaveSettingsStore(file, changed, &loaded.document);
  Check(write.ok, "rewrite with preservation succeeds");
  const std::string rewritten = Read(file);
  Check(rewritten.find("# owner comment\r\n") != std::string::npos,
        "top-level comment and CRLF survive");
  Check(rewritten.find("future_root = { opaque = true } # keep byte-for-byte\r\n") !=
            std::string::npos,
        "unknown top-level key/value/comment survives byte-for-byte");
  Check(rewritten.find("future_mode = \"retained\" # future comment\r\n") !=
            std::string::npos,
        "unknown known-section key survives byte-for-byte");
  Check(rewritten.find("[plugin.future]\r\npayload = [1, 2, 3] # untouched\r\n") !=
            std::string::npos,
        "unknown section survives byte-for-byte");
  const std::size_t inserted = rewritten.find("\"display.monitor\" = \"2\"\n");
  Check(inserted != std::string::npos,
        "new known key is inserted into canonical requested settings");
}

void TestLegacySchemaLessSettingsUpgradeWithoutQuarantine() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string legacy =
      "# launcher v0\n[display]\nresolution = \"720p\"\nmonitor = 0\n"
      "fullscreen = true\nvsync = false\nperformance = true\n";
  Write(file, legacy);

  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid,
        "schema-less launcher settings load as legacy v0");
  Check(loaded.document.schema_version == 0,
        "legacy document retains its source schema version");
  Check(loaded.quarantine_path.empty() && std::filesystem::exists(file),
        "valid legacy settings are never quarantined");
  Check(loaded.document.values.at("display.monitor") == "0" &&
            loaded.document.values.at("display.mode") == "true" &&
            loaded.document.values.at("internal.compatibility_sync") == "false",
        "legacy values survive loading exactly");

  const auto write = thps::SaveSettingsStore(
      file, loaded.document.values, &loaded.document);
  Check(write.ok, "legacy settings upgrade saves successfully");
  Check(Read(write.backup_path) == legacy,
        "legacy source is retained as the last-known-good backup");
  Check(Read(file).find("schema_version = 2\n") == 0,
        "legacy rewrite inserts store schema version 2");
  const auto upgraded = thps::LoadSettingsStore(file);
  Check(upgraded.status == thps::SettingsLoadStatus::Valid &&
            upgraded.document.schema_version == 2,
        "upgraded settings reload as schema v2");
}

void TestCorruptQuarantineAndDiagnostics() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string corrupt =
      "schema_version = 1\n[display]\nmonitor = nope\nvsync = perhaps\n";
  Write(file, corrupt);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::InvalidOrCorrupt,
        "corrupt file has distinct status");
  Check(loaded.diagnostics.size() >= 2, "corrupt values produce per-key diagnostics");
  Check(loaded.quarantine_complete && !loaded.quarantine_path.empty(),
        "corrupt file reports a durable quarantine path");
  Check(!std::filesystem::exists(file), "corrupt original is moved aside");
  Check(Read(loaded.quarantine_path) == corrupt, "corrupt quarantine loses no bytes");
}

void TestNewerQuarantine() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string newer =
      "schema_version = 99\n[display]\nresolution = \"future-mode\"\n";
  Write(file, newer);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::NewerVersion,
        "newer schema has distinct status even with values unknown to this build");
  Check(loaded.quarantine_complete && !loaded.quarantine_path.empty(),
        "newer file is durably quarantined");
  Check(Read(loaded.quarantine_path) == newer, "newer quarantine loses no bytes");
}

void TestQuarantineDirectoryFlushFailureIsNotComplete() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string corrupt =
      "schema_version = 2\n[requested]\n\"display.mode\" = perhaps\n";
  Write(file, corrupt);
  thps::SettingsTransactionHooks hooks;
  hooks.fail_directory_flush_after_quarantine = [] { return true; };
  thps::SettingsStoreTransaction transaction(file, std::move(hooks));
  const auto loaded = transaction.Load();
  Check(loaded.status == thps::SettingsLoadStatus::InvalidOrCorrupt &&
            !loaded.quarantine_complete && !loaded.quarantine_path.empty(),
        "directory-flush failure leaves quarantine explicitly incomplete");
  Check(!std::filesystem::exists(file) &&
            Read(loaded.quarantine_path) == corrupt,
        "uncertain quarantine keeps every byte at its reported destination");
  Check(!loaded.diagnostics.empty() &&
            loaded.diagnostics.back().message.find("flush failure") !=
                std::string::npos,
        "uncertain quarantine retains its durability diagnostic");
}

void TestBackupAndInterruptedTempNonClobber() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string original = "schema_version = 1\n[display]\nresolution = \"720p\"\n";
  Write(file, original);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid, "backup fixture validates");

  // A stale temp represents interruption before rename. It is neither loaded
  // nor reused by the unique-temp writer and cannot clobber the committed file.
  const auto stale = temp.path / "settings.toml.tmp";
  Write(stale, "TRUNCATED");
  Check(Read(file) == original, "interrupted temp does not alter committed settings");

  auto changed = loaded.document.values;
  changed["display.window_size"] = "1080p";
  const auto write = thps::SaveSettingsStore(file, changed, &loaded.document);
  Check(write.ok, "replacement after stale temp succeeds");
  Check(write.backup_path == std::filesystem::path(file.string() + ".bak"),
        "write reports backup path");
  Check(Read(write.backup_path) == original, "backup is the exact last-known-good file");
  Check(Read(stale) == "TRUNCATED", "writer does not reuse or destroy stale temp");
  Check(thps::LoadSettingsStore(file).status == thps::SettingsLoadStatus::Valid,
        "replacement remains valid");
}

void TestCanonicalCollisionsAndFuturePreservation() {
  for (const std::string source : {
           "[display]\nresolution = \"720p\"\nresolution = \"1080p\"\n",
           "[display]\nresolution = \"720p\"\n[requested]\n\"display.window_size\" = \"1080p\"\n",
           "schema_version = 2\n[requested]\n\"display.mode\" = \"true\"\n\"display.mode\" = \"false\"\n"}) {
    TempDirectory temp;
    const auto file = temp.path / "settings.toml";
    Write(file, source);
    const auto loaded = thps::LoadSettingsStore(file);
    Check(loaded.status == thps::SettingsLoadStatus::InvalidOrCorrupt &&
              !loaded.diagnostics.empty(),
          "canonical, alias, and mixed collisions are corruption, never last-wins");
  }

  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string source =
      "schema_version = 2 # keep\n[requested]\n"
      "\"display.mode\" = \"false\" # owned\n"
      "\"future.renderer\" = \"opaque\" # future stays exact\n"
      "[future.section]\npayload = { value = 1 } # untouched\n";
  Write(file, source);
  const auto loaded = thps::LoadSettingsStore(file);
  Check(loaded.status == thps::SettingsLoadStatus::Valid,
        "unknown future stable ID is not treated as current authority");
  auto changed = loaded.document.values;
  changed["display.mode"] = "true";
  const auto saved = thps::SaveSettingsStore(file, changed, &loaded.document);
  Check(saved.ok && Read(file).find(
            "\"future.renderer\" = \"opaque\" # future stays exact\n") != std::string::npos &&
            Read(file).find("[future.section]\npayload = { value = 1 } # untouched\n") !=
                std::string::npos,
        "unknown future IDs, comments, and sections remain byte-preserved");
  Check(Read(saved.backup_path) == source, "v2 backup is exact prior basis");
  Check(thps::RestoreSettingsStoreBasis(file, loaded.document).ok &&
            Read(file) == source,
        "rollback restores exact prior v2 bytes");
}

void TestLockedTransactionMutationSeams() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string original = "schema_version = 2\n[requested]\n\"display.mode\" = \"false\"\n";
  Write(file, original);
  const auto basis = thps::LoadSettingsStore(file).document;

  {
    thps::SettingsTransactionHooks compare_hook;
    compare_hook.after_basis_compare = [&] { Write(file, "EXTERNAL-AFTER-COMPARE\n"); };
    thps::SettingsStoreTransaction transaction(file, compare_hook);
    const auto raced = transaction.Save({{"display.mode", "true"}}, &basis);
    Check(!raced.ok && !raced.replaced &&
              raced.disposition ==
                  thps::SettingsWriteDisposition::BasisRecheckMismatch &&
              Read(file) == "EXTERNAL-AFTER-COMPARE\n",
          "external compare-to-replace mutation is detected and never overwritten");
  }

  Write(file, original);
  {
    thps::SettingsTransactionHooks flush_hook;
    flush_hook.fail_directory_flush_after_replace = [] { return true; };
    thps::SettingsStoreTransaction transaction(file, flush_hook);
    const auto uncertain = transaction.Save({{"display.mode", "true"}}, &basis);
    Check(!uncertain.ok && uncertain.replaced && uncertain.durability_uncertain &&
              Read(file) == uncertain.written_text,
          "post-rename flush failure reports visible replacement without false old-state claim");
  }

  Write(file, original);
  {
    thps::SettingsTransactionHooks rollback_hook;
    rollback_hook.before_rollback_compare = [&] { Write(file, "EXTERNAL-BEFORE-ROLLBACK\n"); };
    thps::SettingsStoreTransaction transaction(file, rollback_hook);
    const auto written = transaction.Save({{"display.mode", "true"}}, &basis);
    const auto rollback = transaction.RestoreBasis(basis, written.written_text);
    Check(written.ok && !rollback.ok && Read(file) == "EXTERNAL-BEFORE-ROLLBACK\n" &&
              rollback.error.find("concurrent modification") != std::string::npos,
          "rollback CAS preserves an external readback-to-rollback mutation");
  }
}

void TestTypedBasisConflicts() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string original =
      "schema_version = 2\n[requested]\n\"display.mode\" = \"false\"\n";
  Write(file, original);
  const auto basis = thps::LoadSettingsStore(file).document;

  Write(file, "EXTERNAL-BEFORE-SAVE\n");
  const auto changed =
      thps::SaveSettingsStore(file, {{"display.mode", "true"}}, &basis);
  Check(!changed.ok && !changed.replaced &&
            changed.disposition ==
                thps::SettingsWriteDisposition::BasisChanged &&
            Read(file) == "EXTERNAL-BEFORE-SAVE\n",
        "changed basis has a typed conflict and is not replaced");

  std::filesystem::remove(file);
  const auto disappeared =
      thps::SaveSettingsStore(file, {{"display.mode", "true"}}, &basis);
  Check(!disappeared.ok && !disappeared.replaced &&
            disappeared.disposition ==
                thps::SettingsWriteDisposition::BasisDisappeared &&
            !std::filesystem::exists(file),
        "disappeared basis has a typed conflict and is not recreated");

  const auto ordinary = thps::SaveSettingsStore(
      temp.path / "ordinary-failure.toml", {{"display.mode", "invalid"}});
  Check(!ordinary.ok && !ordinary.replaced &&
            ordinary.disposition == thps::SettingsWriteDisposition::None,
        "ordinary save failure is not mislabeled as a basis conflict");
}

void TestFormatBoundaryDefaultsAndEofHeader() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Write(file, "schema_version = 2\n[requested]");
  auto basis = thps::LoadSettingsStore(file).document;
  const auto saved = thps::SaveSettingsStore(
      file, {{"display.mode", "true"}, {"graphics.performance_preset", "true"}},
      &basis);
  Check(saved.ok && Read(file).find("[requested]\n\"display.mode\"") !=
                        std::string::npos,
        "EOF requested header is newline-terminated before canonical rows");
  Check(Read(file).find("graphics.performance_preset") == std::string::npos,
        "explicit ProductDefault values are canonically omitted");

  for (const std::string mixed : {
           "schema_version = 2\n[display]\nfullscreen = true\n",
           "schema_version = 1\n[requested]\n\"display.mode\" = \"true\"\n"}) {
    TempDirectory mixed_temp;
    const auto mixed_file = mixed_temp.path / "settings.toml";
    Write(mixed_file, mixed);
    Check(thps::LoadSettingsStore(mixed_file).status ==
              thps::SettingsLoadStatus::InvalidOrCorrupt,
          "known legacy and canonical rows are rejected outside their store versions");
  }
}

void TestReset() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Write(file, "schema_version = 1\n");
  Check(thps::ResetSettingsStore(file).ok, "reset removes an existing file");
  Check(!std::filesystem::exists(file), "reset leaves sparse settings absent");
  Check(thps::ResetSettingsStore(file).ok, "reset is idempotent for a missing file");

  const auto not_a_file = temp.path / "directory-target";
  std::filesystem::create_directories(not_a_file / "child");
  Check(!thps::ResetSettingsStore(not_a_file).ok, "reset reports filesystem failure");
}

void TestStablePathIdentityAndLeafSymlink() {
  TempDirectory temp;
  const auto real_parent = temp.path / "real";
  const auto alias_parent = temp.path / "alias";
  std::filesystem::create_directories(real_parent);
  std::error_code ec;
  std::filesystem::create_directory_symlink(real_parent, alias_parent, ec);
  if (ec) return;  // Windows developer mode may not permit symlink creation.

  const auto target = real_parent / "target.toml";
  const auto leaf = real_parent / "settings.toml";
  Write(target, "TARGET\n");
  std::filesystem::create_symlink(target, leaf, ec);
  Check(!ec && !thps::SaveSettingsStore(leaf, {{"display.mode", "true"}}).ok &&
            !thps::ResetSettingsStore(leaf).ok && Read(target) == "TARGET\n",
        "existing settings leaf symlinks are rejected without touching their target");
  std::filesystem::remove(leaf, ec);

  {
    thps::SettingsTransactionHooks inspection_hook;
    inspection_hook.inspect_leaf = [](const auto &, auto *) {
      return std::make_error_code(std::errc::permission_denied);
    };
    thps::SettingsStoreTransaction inspection_failure(
        real_parent / "settings.toml", inspection_hook);
    thps::SettingsStoreDocument basis;
    basis.source_text = "prior\n";
    Check(!inspection_failure.Save({{"display.mode", "true"}}, nullptr).ok &&
              inspection_failure.ReadBack().status == thps::SettingsLoadStatus::IoError &&
              inspection_failure.Load().status == thps::SettingsLoadStatus::IoError &&
              !inspection_failure.RestoreBasis(basis, "current").ok &&
              !inspection_failure.RestoreMissing("current").ok &&
              !inspection_failure.Reset().ok,
          "leaf inspection errors fail closed for transaction operations");
  }

#ifndef _WIN32
  int ready[2];
  int start[2];
  int done[2];
  if (::pipe(ready) != 0 || ::pipe(start) != 0 || ::pipe(done) != 0) {
    Check(false, "lock-exclusion pipes are created");
    return;
  }
  const pid_t child = ::fork();
  if (child < 0) {
    Check(false, "lock-exclusion child is created");
    return;
  }
  if (child == 0) {
    ::close(ready[0]); ::close(start[1]); ::close(done[0]);
    const char byte = 'x';
    char go = 0;
    (void)::read(start[0], &go, 1);
    thps::SettingsTransactionHooks hooks;
    hooks.after_blocked_lock_attempt = [&] { (void)::write(ready[1], &byte, 1); };
    thps::SettingsStoreTransaction transaction(alias_parent / "settings.toml", hooks);
    const bool ok = transaction.Reset().ok;
    (void)::write(done[1], ok ? &byte : &go, 1);
    _exit(ok ? 0 : 1);
  }
  ::close(ready[1]); ::close(start[0]); ::close(done[1]);
  char byte = 0;
  {
    thps::SettingsStoreTransaction transaction(real_parent / "settings.toml");
    Check(transaction.locked(), "real-parent transaction acquires canonical lock");
    (void)::write(start[1], "x", 1);
    struct pollfd milestones[2] = {
        {ready[0], POLLIN, 0}, {done[0], POLLIN, 0}};
    const int poll_result = ::poll(milestones, 2, -1);
    const bool contention_proven =
        poll_result > 0 && (milestones[0].revents & POLLIN) != 0;
    Check(contention_proven,
          "child reports a real contended aliased lock attempt before completion");
    if (contention_proven) (void)::read(ready[0], &byte, 1);
    if (contention_proven) {
      const int flags = ::fcntl(done[0], F_GETFL, 0);
      (void)::fcntl(done[0], F_SETFL, flags | O_NONBLOCK);
      errno = 0;
      Check(::read(done[0], &byte, 1) == -1 && errno == EAGAIN,
            "alias-path reset remains blocked after its proven lock attempt");
      (void)::fcntl(done[0], F_SETFL, flags);
    }
  }
  Check(::read(done[0], &byte, 1) == 1,
        "blocked reset completes after transaction lock release");
  int status = 0;
  (void)::waitpid(child, &status, 0);
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "forked alias-path reset exits successfully");
  ::close(ready[0]); ::close(start[1]); ::close(done[0]);
#endif
}

void TestPreviousSettingsRestore() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  auto backup = file;
  backup += ".bak";
  const std::string previous =
      "# exact previous bytes\r\nschema_version = 2\r\n[requested]\r\n"
      "\"display.mode\" = \"false\" # retain\r\n";
  Write(backup, previous);
  const auto inspected = thps::InspectPreviousSettingsStore(file);
  Check(inspected.status == thps::SettingsLoadStatus::Valid &&
            inspected.document.source_text == previous && Read(backup) == previous,
        "previous settings inspection validates without mutating the backup");
  const auto restored = thps::RestorePreviousSettingsStore(file);
  Check(restored.ok && restored.replaced && !restored.durability_uncertain &&
            restored.written_text == previous && Read(file) == previous &&
            Read(backup) == previous,
        "previous settings restore publishes and reads back exact bytes");

  std::filesystem::remove(file);
  const std::string invalid = "schema_version = 2\n[requested]\nBROKEN\n";
  Write(backup, invalid);
  const auto invalid_inspection = thps::InspectPreviousSettingsStore(file);
  const auto invalid_restore = thps::RestorePreviousSettingsStore(file);
  Check(invalid_inspection.status == thps::SettingsLoadStatus::InvalidOrCorrupt &&
            !invalid_restore.ok && !std::filesystem::exists(file) &&
            Read(backup) == invalid,
        "invalid previous settings stay unquarantined and cannot create a primary");

  Write(backup, previous);
  Write(file, "CONCURRENT\n");
  const auto concurrent = thps::RestorePreviousSettingsStore(file);
  Check(!concurrent.ok &&
            concurrent.disposition == thps::SettingsWriteDisposition::BasisChanged &&
            Read(file) == "CONCURRENT\n" && Read(backup) == previous,
        "an existing primary optimistically refuses previous-settings restore");

  std::filesystem::remove(file);
  {
    thps::SettingsTransactionHooks hooks;
    hooks.before_rollback_compare = [&] { Write(file, "RACED\n"); };
    thps::SettingsStoreTransaction transaction(file, std::move(hooks));
    const auto raced = transaction.RestorePrevious();
    Check(!raced.ok &&
              raced.disposition == thps::SettingsWriteDisposition::BasisChanged &&
              Read(file) == "RACED\n" && Read(backup) == previous,
          "a primary appearing after the first check prevents restore");
  }

  std::filesystem::remove(file);
  {
    thps::SettingsTransactionHooks uncertain_hooks;
    uncertain_hooks.fail_directory_flush_after_replace = [] { return true; };
    thps::SettingsStoreTransaction uncertain(file, std::move(uncertain_hooks));
    const auto uncertain_result = uncertain.RestorePrevious();
    Check(!uncertain_result.ok && uncertain_result.replaced &&
              uncertain_result.durability_uncertain && Read(file) == previous &&
              Read(backup) == previous,
          "durability uncertainty preserves both restored and backup bytes without success");
  }

#ifndef _WIN32
  std::filesystem::remove(file);
  std::filesystem::remove(backup);
  const auto target = temp.path / "redirected.toml";
  Write(target, previous);
  std::filesystem::create_symlink(target, backup);
  const auto redirected = thps::InspectPreviousSettingsStore(file);
  const auto redirected_restore = thps::RestorePreviousSettingsStore(file);
  Check(redirected.status == thps::SettingsLoadStatus::IoError &&
            !redirected_restore.ok && !std::filesystem::exists(file) &&
            Read(target) == previous,
        "redirected previous settings fail closed without touching their target");
#endif
}

}  // namespace

int main() {
  TestMissingAndValidRoundTrip();
  TestInvalidPromptLabelsQuarantine();
  TestForeignValueIsIgnoredAndKept();
  TestUnknownTextPreserved();
  TestLegacySchemaLessSettingsUpgradeWithoutQuarantine();
  TestCorruptQuarantineAndDiagnostics();
  TestNewerQuarantine();
  TestQuarantineDirectoryFlushFailureIsNotComplete();
  TestBackupAndInterruptedTempNonClobber();
  TestCanonicalCollisionsAndFuturePreservation();
  TestLockedTransactionMutationSeams();
  TestTypedBasisConflicts();
  TestFormatBoundaryDefaultsAndEofHeader();
  TestReset();
  TestStablePathIdentityAndLeafSymlink();
  TestPreviousSettingsRestore();
  if (failures) std::fprintf(stderr, "%d settings-store test(s) failed\n", failures);
  return failures ? 1 : 0;
}
