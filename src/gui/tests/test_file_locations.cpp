// "Where are my files?": rows come only from the resolver's own paths; Open
// folder needs the environment's yes AND an existing folder; the cache row
// exists only where the launcher passes --cache_root; the game's own logs are a
// row apart from the launcher's, unless both are one folder.

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "../src/file_locations.h"
#include "../src/profile_paths.h"
#include "../src/troubleshooting.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

namespace fs = std::filesystem;

const thps::FileLocation* Find(const std::vector<thps::FileLocation>& rows, const char* id) {
  for (const auto& row : rows)
    if (row.id == id) return &row;
  return nullptr;
}

thps::FileProbe FakeProbe(std::set<std::string> dirs, std::set<std::string> files = {}) {
  thps::FileProbe probe;
  probe.exists = [=](const fs::path& p) { return dirs.count(p.string()) || files.count(p.string()); };
  probe.is_directory = [=](const fs::path& p) { return dirs.count(p.string()) > 0; };
  probe.directory_bytes = [](const fs::path&) { return std::uint64_t{130000000}; };
  return probe;
}

void ExplicitXdgLayout() {
  thps::ProfilePathRequest request;
  request.program_root = "/opt/p8";
  request.game_root = "/data/p8/game";
  request.profiles_root = "/data/p8/profiles";
  request.profile_name = "default";
  const auto paths = thps::ResolveProfilePaths(request);
  const fs::path set = "/data/p8/native-translations/abc123";
  const auto probe = FakeProbe({"/data/p8", "/data/p8/profiles/default/saves", "/data/p8/game",
                                "/data/p8/native-translations/abc123", "/opt/p8",
                                "/data/p8/profiles/default/config"},
                               {"/data/p8/profiles/default/config/settings.toml"});
  const fs::path game_logs = "/data/p8/logs";
  const auto rows = thps::BuildFileLocations(paths, set, game_logs, /*env_can_open=*/true, probe);

  const auto* data = Find(rows, "data");
  Check(data && data->path == paths.shared_user_data_root(), "data row is the resolver's shared root");
  Check(data && !data->inside_install, "an XDG data root is outside the install folder");
  const auto* saves = Find(rows, "saves");
  Check(saves && saves->path == paths.profile_root() / "saves" && saves->exists &&
            saves->can_open && saves->safety == thps::FileSafety::Keep,
        "saves are under the profile and marked keep");
  const auto* settings = Find(rows, "settings");
  Check(settings && settings->path == paths.settings_file() &&
            settings->open_target == fs::path("/data/p8/profiles/default/config") &&
            settings->can_open,
        "a file row opens its folder");
  const auto* graphics = Find(rows, "graphics");
  Check(graphics && graphics->path == set && graphics->has_bytes && graphics->bytes == 130000000 &&
            graphics->safety == thps::FileSafety::Safe,
        "the graphics set reports its size and is safe to delete");
  const auto* cache = Find(rows, "cache");
  Check(cache && cache->path == paths.shared_user_data_root() / "cache" && !cache->exists &&
            !cache->can_open && cache->safety == thps::FileSafety::Safe,
        "the cache row exists, is safe, and offers no Open while it has not been created");
  const auto* logs = Find(rows, "logs");
  Check(logs && logs->path == paths.diagnostics_root(), "logs are the diagnostics root");
  const auto* game_log_row = Find(rows, "game_logs");
  Check(game_log_row && game_log_row->path == game_logs && !game_log_row->exists &&
            !game_log_row->can_open && game_log_row->safety == thps::FileSafety::Safe,
        "the game's logs are their own row, safe to delete, with no Open until they exist");
  Check(game_log_row && logs && game_log_row + 1 == logs,
        "the game's logs come just before the launcher's");
  const auto* reports = Find(rows, "reports");
  Check(reports && reports->path == paths.diagnostics_root() / "support",
        "reports are where ExportSupportReport writes");
  const auto* game = Find(rows, "game");
  Check(game && game->path == paths.game_root() && game->safety == thps::FileSafety::Keep,
        "the game data copy is kept");
  const auto* install = Find(rows, "install");
  Check(install && install->path == paths.program_root() && !install->inside_install,
        "the install folder is the program root");
  Check(rows.size() == 10, "ten rows on a native explicit-root layout");

  const auto closed = thps::BuildFileLocations(paths, set, game_logs, /*env_can_open=*/false, probe);
  bool any_open = false;
  for (const auto& row : closed) any_open = any_open || row.can_open;
  Check(!any_open, "no row offers Open folder when the environment cannot open folders");
  Check(Find(closed, "saves") && Find(closed, "saves")->exists,
        "the path is still shown when it cannot be opened");
}

void PortableLayoutHasNoCacheRowAndFlagsTheInstall() {
  thps::ProfilePathRequest request;
  request.program_root = "/opt/fixture/p8";
  const auto paths = thps::ResolveProfilePaths(request);
  const auto rows = thps::BuildFileLocations(paths, {}, {}, true, FakeProbe({"/opt/fixture/p8"}));
  Check(!Find(rows, "cache"), "no --cache_root, so no cache row");
  Check(!Find(rows, "game_logs") && Find(rows, "logs"), "no game log folder given, no game_logs row");
  Check(!Find(rows, "graphics"), "no graphics step, no graphics row");
  const auto* data = Find(rows, "data");
  Check(data && data->inside_install && data->path == paths.shared_user_data_root(),
        "the portable layout keeps data inside the install folder and says so");
  Check(Find(rows, "install") && Find(rows, "install")->inside_install,
        "the install row carries the same warning");
}

void TrailingSeparatorIsDropped() {
  thps::ProfilePathRequest request;
  request.program_root = "/opt/fixture/p8/";
  const auto paths = thps::ResolveProfilePaths(request);
  const auto rows = thps::BuildFileLocations(paths, {}, {}, true, FakeProbe({"/opt/fixture/p8"}));
  const auto* install = Find(rows, "install");
  Check(install && install->path.string() == "/opt/fixture/p8" && install->can_open,
        "the install folder is shown without a trailing slash and still opens");
}

thps::EnvLookup Env(std::map<std::string, std::string> vars) {
  return [vars = std::move(vars)](const char* name) -> const char* {
    const auto it = vars.find(name);
    return it == vars.end() ? nullptr : it->second.c_str();
  };
}

void GameLogFolder() {
  thps::ProfilePathRequest request;
  request.program_root = "/opt/p8";
  request.profiles_root = "/data/p8/profiles";
  const auto paths = thps::ResolveProfilePaths(request);
  Check(thps::GameLogDir(paths, Env({{"THPS_P8_LOG_DIR", "/data/p8/logs"}})) == "/data/p8/logs",
        "THPS_P8_LOG_DIR (thps-p8-run's, which the game honours) is the authority");
  Check(thps::GameLogDir(paths, Env({})) == fs::path("/opt/p8/logs"),
        "without it, the SDK default: logs beside the game executable, the program root");
  Check(thps::GameLogDir(paths, Env({{"THPS_P8_LOG_DIR", ""}})) == fs::path("/opt/p8/logs"),
        "an empty THPS_P8_LOG_DIR does not count");
  Check(thps::GameLogDir(paths, nullptr) == fs::path("/opt/p8/logs"), "an empty lookup is the default");

  const auto probe = FakeProbe({"/data/p8/logs", "/data/p8/profiles/default/logs"});
  const auto rows =
      thps::BuildFileLocations(paths, {}, thps::GameLogDir(paths, Env({{"THPS_P8_LOG_DIR", "/data/p8/logs"}})),
                               true, probe);
  const auto* game_logs = Find(rows, "game_logs");
  const auto* logs = Find(rows, "logs");
  Check(game_logs && game_logs->exists && game_logs->can_open &&
            game_logs->open_target == fs::path("/data/p8/logs"),
        "an existing game log folder opens");
  Check(logs && logs->path == fs::path("/data/p8/profiles/default/logs") && logs->can_open,
        "the launcher's logs stay their own row");

  // The portable layout: the profile root is the program root, so the launcher's
  // logs folder IS the folder the game writes to. One row, the game's.
  thps::ProfilePathRequest portable;
  portable.program_root = "/opt/fixture/p8";
  const auto portable_paths = thps::ResolveProfilePaths(portable);
  const auto shared = thps::BuildFileLocations(
      portable_paths, {}, thps::GameLogDir(portable_paths, Env({})), true,
      FakeProbe({"/opt/fixture/p8", "/opt/fixture/p8/logs"}));
  Check(Find(shared, "game_logs") && !Find(shared, "logs"),
        "one folder, one row: game_logs, no duplicate launcher logs row");
  const auto trailing = thps::BuildFileLocations(portable_paths, {}, "/opt/fixture/p8/logs/", true,
                                                 FakeProbe({"/opt/fixture/p8"}));
  Check(!Find(trailing, "logs"), "a trailing separator is still the same folder");
}

void PathInside() {
  Check(thps::PathIsInside("/a/b/c", "/a/b"), "child is inside");
  Check(thps::PathIsInside("/a/b", "/a/b"), "equal is inside");
  Check(!thps::PathIsInside("/a/bc", "/a/b"), "sibling with a shared prefix is not inside");
  Check(!thps::PathIsInside("/x", "/a/b"), "unrelated is not inside");
}

void DirectoryBytesCountsRegularFilesOnly() {
  const char* home = std::getenv("TMPDIR");
  const fs::path root = (home ? fs::path(home) : fs::temp_directory_path()) /
                        ("thps-p8-file-locations-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root / "sub");
  std::ofstream(root / "a.bin") << std::string(1000, 'x');
  std::ofstream(root / "sub" / "b.bin") << std::string(234, 'y');
  std::error_code ec;
  fs::create_symlink(root / "a.bin", root / "link", ec);
  Check(thps::DirectoryBytes(root) == 1234, "sums regular files, recursively, not symlinks");
  Check(thps::DirectoryBytes(root / "missing") == 0, "a missing folder is zero bytes");
  Check(thps::DirectoryBytes(root, 1) <= 1234, "the entry cap stops the walk");
  fs::remove_all(root);
}

void TroubleRows() {
  using thps::TranslationStatus;
  thps::TroubleContext plain;
  auto rows = thps::BuildTroubleRows(plain);
  Check(rows.size() == 3 && rows[0].id == "ts_start" && rows[1].id == "ts_perf" &&
            rows[2].id == "ts_reset",
        "an emulated build has no graphics rows");

  thps::TroubleContext native{true, TranslationStatus::Needed};
  rows = thps::BuildTroubleRows(native);
  Check(rows.size() == 5 && rows[0].id == "ts_prepare" && rows[0].applies_now &&
            rows[1].id == "ts_stale" && !rows[1].applies_now,
        "not prepared: the prepare row applies");
  native.graphics = TranslationStatus::Stale;
  rows = thps::BuildTroubleRows(native);
  Check(!rows[0].applies_now && rows[1].applies_now, "stale: the out-of-date row applies");
  native.graphics = TranslationStatus::Ready;
  rows = thps::BuildTroubleRows(native);
  Check(!rows[0].applies_now && !rows[1].applies_now, "ready: nothing applies now");
  Check(rows[0].action == thps::TroubleAction::PrepareGraphics &&
            rows[1].action == thps::TroubleAction::PrepareGraphics &&
            rows[2].action == thps::TroubleAction::SupportReport &&
            rows[3].action == thps::TroubleAction::FramePacing &&
            rows[4].action == thps::TroubleAction::ResetSettings,
        "one action per problem, as KNOWN_ISSUES describes");
  for (const auto& row : rows)
    Check(!row.stem.empty() && row.id.rfind("ts_", 0) == 0,
          "every row has a stem and a ts_ element id");
}

}  // namespace

int main() {
  ExplicitXdgLayout();
  PortableLayoutHasNoCacheRowAndFlagsTheInstall();
  TrailingSeparatorIsDropped();
  GameLogFolder();
  PathInside();
  DirectoryBytesCountsRegularFilesOnly();
  TroubleRows();
  return failures == 0 ? 0 : 1;
}
