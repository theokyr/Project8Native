// G1.1: desktop user-data root resolution and one-time copy-only adoption.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "../src/user_data_root.h"

namespace {
namespace fs = std::filesystem;
int failures = 0;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

struct TempTree {
  fs::path path = fs::temp_directory_path() /
      ("thps-user-data-root-" + std::to_string(std::rand()) + "-" +
       std::to_string(reinterpret_cast<std::uintptr_t>(this)));
  TempTree() { fs::create_directories(path); }
  ~TempTree() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void Put(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << bytes;
}

std::string Get(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

// relative path -> bytes, for every file under `root`.
std::map<std::string, std::string> Snapshot(const fs::path& root) {
  std::map<std::string, std::string> files;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file())
      files[fs::relative(it->path(), root).generic_string()] = Get(it->path());
  return files;
}

struct World {
  TempTree tree;
  fs::path install = tree.path / "install";
  fs::path xdg = tree.path / "xdg";
  fs::path root = xdg / "project8native";
  fs::path legacy = xdg / "thps_p8";
  thps::DesktopAdoptionRequest request{root, install, legacy};
  World() { fs::create_directories(install); }
  thps::ResolvedProfilePaths Paths() const {
    return thps::ResolveProfilePaths(
        {.program_root = install, .profiles_root = root / "profiles"});
  }
  thps::DesktopAdoptionResult Adopt() const {
    return thps::AdoptDesktopUserData(Paths(), request);
  }
};

void TestResolution() {
  auto r = thps::ResolveDesktopUserDataRoot({"/data/xdg", "/home/p"});
  Check(r.ok && r.root == "/data/xdg/project8native" &&
            r.legacy_runtime_root == "/data/xdg/thps_p8",
        "XDG_DATA_HOME set: <xdg>/project8native, legacy sibling thps_p8");
  r = thps::ResolveDesktopUserDataRoot({"/data/xdg/", "/home/p"});
  Check(r.ok && r.root == "/data/xdg/project8native", "trailing slash is normalized");
  r = thps::ResolveDesktopUserDataRoot({"", "/home/p"});
  Check(r.ok && r.root == "/home/p/.local/share/project8native" &&
            r.legacy_runtime_root == "/home/p/.local/share/thps_p8",
        "XDG_DATA_HOME unset: $HOME/.local/share/project8native");
  r = thps::ResolveDesktopUserDataRoot({"relative/xdg", "/home/p"});
  Check(r.ok && r.root == "/home/p/.local/share/project8native",
        "a relative XDG_DATA_HOME is ignored (XDG spec)");
  r = thps::ResolveDesktopUserDataRoot({"", ""});
  Check(!r.ok && !r.error.empty(), "neither XDG_DATA_HOME nor HOME: a clear error");
  // The Deck wrapper computes the same directory from the same inputs.
  r = thps::ResolveDesktopUserDataRoot({"", "/home/deck"});
  Check(r.root == "/home/deck/.local/share/project8native",
        "Deck default agrees with thps-p8-run USER_DATA_DEFAULT");
}

void TestUnwritable() {
  TempTree tree;
  Put(tree.path / "blocker", "a file where a folder must go");
  std::string error;
  Check(!thps::EnsureUserDataRootWritable(tree.path / "blocker" / "project8native", &error),
        "a root that cannot be created is refused");
  Check(error.find("cannot write") != std::string::npos &&
            error.find("XDG_DATA_HOME") != std::string::npos &&
            error.find((tree.path / "blocker").string()) != std::string::npos,
        "the error names the folder and the way out");
  error.clear();
  Check(thps::EnsureUserDataRootWritable(tree.path / "fresh" / "project8native", &error) &&
            fs::is_directory(tree.path / "fresh" / "project8native"),
        "a creatable root is created");
}

void TestFreshInstall() {
  World w;
  const auto result = w.Adopt();
  Check(result.ok && !result.adopted && result.from.empty(), "nothing anywhere: nothing adopted");
  Check(fs::exists(w.root / thps::kDesktopAdoptionMarker), "the marker is written even then");
}

void TestPortableOnly() {
  World w;
  Put(w.install / "config" / "settings.toml", "schema_version = 1\n");
  Put(w.install / "config" / "install.toml", "install metadata\n");
  Put(w.install / "saves" / "GAME" / "slot0", "portable save");
  Put(w.install / "logs" / "old.log", "log");
  const auto before = Snapshot(w.install);
  const auto result = w.Adopt();
  Check(result.ok && result.adopted, "portable data is adopted");
  Check(result.from.size() == 1 && result.from[0] == w.install, "the source is the install folder");
  const fs::path profile = w.root / "profiles" / "default";
  Check(Get(profile / "config" / "settings.toml") == "schema_version = 1\n", "settings copied");
  Check(Get(profile / "saves" / "GAME" / "slot0") == "portable save", "portable saves copied");
  Check(!fs::exists(profile / "config" / "install.toml"), "install metadata is not user data");
  Check(!fs::exists(profile / "logs" / "old.log"), "old logs are not copied");
  Check(Snapshot(w.install) == before, "the originals are byte-identical and still there");
}

void TestLegacyOnly() {
  World w;
  Put(w.legacy / "saves" / "slot1", "legacy save");
  Put(w.legacy / "cache" / "blob", "derived");
  const auto before = Snapshot(w.legacy);
  const auto result = w.Adopt();
  Check(result.ok && result.adopted && result.from.size() == 1 && result.from[0] == w.legacy,
        "legacy runtime root adopted");
  Check(Get(w.root / "profiles" / "default" / "saves" / "slot1") == "legacy save", "legacy save copied");
  Check(!fs::exists(w.root / "profiles" / "default" / "cache"), "legacy cache is not adopted");
  Check(Snapshot(w.legacy) == before, "legacy root untouched");
}

void TestBothPresent() {
  World w;
  Put(w.install / "config" / "settings.toml", "portable settings");
  Put(w.install / "saves" / "slotP", "portable save");
  Put(w.legacy / "saves" / "slotL", "legacy save");
  const auto before_install = Snapshot(w.install);
  const auto before_legacy = Snapshot(w.legacy);
  const auto result = w.Adopt();
  Check(result.ok && result.adopted && result.from.size() == 2, "both sources contribute");
  const fs::path profile = w.root / "profiles" / "default";
  Check(Get(profile / "config" / "settings.toml") == "portable settings", "portable settings adopted");
  Check(Get(profile / "saves" / "slotL") == "legacy save", "legacy saves win the saves collision");
  Check(!fs::exists(profile / "saves" / "slotP"), "portable saves are left in place, not merged");
  Check(Snapshot(w.install) == before_install && Snapshot(w.legacy) == before_legacy,
        "neither original is modified");
}

void TestMarkerIdempotence() {
  World w;
  Put(w.legacy / "saves" / "slot1", "v1");
  Check(w.Adopt().adopted, "first call adopts");
  Put(w.legacy / "saves" / "slot1", "changed afterwards");
  Put(w.legacy / "saves" / "slot2", "added afterwards");
  const auto again = w.Adopt();
  Check(again.ok && !again.adopted && again.from.empty(), "second call is a no-op");
  Check(Get(w.root / "profiles" / "default" / "saves" / "slot1") == "v1" &&
            !fs::exists(w.root / "profiles" / "default" / "saves" / "slot2"),
        "later source changes are never pulled in: the XDG copy is the authority");
}

void TestXdgWins() {
  World w;
  Put(w.root / "profiles" / "default" / "saves" / "mine", "xdg save");
  Put(w.install / "saves" / "slotP", "portable save");
  Put(w.legacy / "saves" / "slotL", "legacy save");
  const auto result = w.Adopt();
  Check(result.ok && !result.adopted, "XDG holding its own data: nothing adopted");
  Check(Snapshot(w.root / "profiles") ==
            std::map<std::string, std::string>{{"default/saves/mine", "xdg save"}},
        "XDG data untouched, nothing merged in");
  Check(Get(w.root / thps::kDesktopAdoptionMarker).find("xdg wins") != std::string::npos,
        "the marker records the decision");
}

void TestInstallUserdataMerge() {
  World w;
  Put(w.install / "userdata" / "profiles" / "default" / "saves" / "a", "from userdata");
  Put(w.install / "userdata" / "cache" / "pipe", "cache");
  Put(w.root / "cache" / "pipe", "existing wins");
  const auto before = Snapshot(w.install);
  const auto result = w.Adopt();
  Check(result.ok && result.adopted && result.from.size() == 1 &&
            result.from[0] == w.install / "userdata", "install userdata merged");
  Check(Get(w.root / "profiles" / "default" / "saves" / "a") == "from userdata", "profiles copied");
  Check(Get(w.root / "cache" / "pipe") == "existing wins", "existing destination files win");
  Check(fs::exists(w.root / thps::kInstallUserdataMarker), "shares the Deck wrapper's marker");
  Check(Snapshot(w.install) == before, "userdata original untouched");
}

void TestDeckMarkerRespected() {
  World w;
  Put(w.install / "userdata" / "profiles" / "default" / "saves" / "a", "x");
  Put(w.root / thps::kInstallUserdataMarker, "copied by the wrapper\n");
  const auto result = w.Adopt();
  Check(result.ok && !result.adopted, "wrapper already copied userdata: not copied again");
}

// Where v0.x's runtime (ReXGlue GetUserFolder()/thps_p8) wrote, per platform. Paths are POSIX-shaped
// so every platform's choice runs on any test host.
void TestLegacyCandidatesPerPlatform() {
  using P = thps::DesktopPlatform;
  using V = std::vector<fs::path>;
  auto r = thps::ResolveDesktopUserDataRootFor({"", "/home/p"}, P::kLinux);
  Check(r.ok && r.legacy_runtime_roots == V{"/home/p/.local/share/thps_p8"},
        "Linux: only the sibling ~/.local/share/thps_p8");
  r = thps::ResolveDesktopUserDataRootFor({"/data/xdg", "/home/p"}, P::kLinux);
  Check(r.legacy_runtime_roots == V{"/data/xdg/thps_p8"}, "Linux: XDG_DATA_HOME/thps_p8");

  r = thps::ResolveDesktopUserDataRootFor({"", "/Users/p"}, P::kMacOS);
  Check(r.ok && r.root == "/Users/p/Library/Application Support/project8native",
        "macOS: the data root is Application Support");
  Check(r.legacy_runtime_roots ==
                V{"/Users/p/.local/share/thps_p8", "/Users/p/Library/Application Support/thps_p8"} &&
            r.legacy_runtime_root == "/Users/p/.local/share/thps_p8",
        "macOS: v0.x's ~/.local/share/thps_p8 first, Application Support/thps_p8 second");
  r = thps::ResolveDesktopUserDataRootFor({"/data/xdg/", "/Users/p"}, P::kMacOS);
  Check(r.root == "/data/xdg/project8native" && r.legacy_runtime_roots == V{"/data/xdg/thps_p8"},
        "macOS: XDG_DATA_HOME/thps_p8 once (no duplicate)");
  r = thps::ResolveDesktopUserDataRootFor({"relative", "/Users/p"}, P::kMacOS);
  Check(r.legacy_runtime_root == "/Users/p/.local/share/thps_p8",
        "macOS: a relative XDG_DATA_HOME is ignored for the legacy folder too");

  // Windows: CurrentUserDataEnvironment puts %LOCALAPPDATA% in xdg_data_home.
  r = thps::ResolveDesktopUserDataRootFor({"/w/AppData/Local", "", "/w/Documents"}, P::kWindows);
  Check(r.ok && r.root == "/w/AppData/Local/project8native",
        "Windows: the data root is %LOCALAPPDATA%");
  Check(r.legacy_runtime_roots == V{"/w/Documents/thps_p8", "/w/AppData/Local/thps_p8"} &&
            r.legacy_runtime_root == "/w/Documents/thps_p8",
        "Windows: v0.x's Documents\\thps_p8 first, %LOCALAPPDATA%\\thps_p8 second");
  r = thps::ResolveDesktopUserDataRootFor({"/w/AppData/Local", "", ""}, P::kWindows);
  Check(r.legacy_runtime_roots == V{"/w/AppData/Local/thps_p8"},
        "Windows: no Documents folder, only the sibling");
}

void TestSelectLegacyRuntimeRoot() {
  TempTree tree;
  const fs::path home = tree.path / "home";
  const auto r = thps::ResolveDesktopUserDataRootFor({"", home.string()}, thps::DesktopPlatform::kMacOS);
  const fs::path v03 = home / ".local" / "share" / "thps_p8";
  const fs::path sibling = home / "Library" / "Application Support" / "thps_p8";
  Check(thps::SelectLegacyRuntimeRoot(r.legacy_runtime_roots, r.root) == v03,
        "nothing anywhere: the v0.x folder (adoption then finds nothing)");
  Put(sibling / "saves" / "x", "y");
  Check(thps::SelectLegacyRuntimeRoot(r.legacy_runtime_roots, r.root) == sibling,
        "only the second candidate holds data: it is chosen");
  Put(v03 / "cache" / "blob", "derived");
  Check(thps::SelectLegacyRuntimeRoot(r.legacy_runtime_roots, r.root) == sibling,
        "a v0.x folder with only cache/ is not a source");
  Put(v03 / "B13EBABEBABEBABE" / "415607DD" / "00000001" / "Project 8 Saved Content" /
          "skater-progress",
      "v0.3 save");
  Check(thps::SelectLegacyRuntimeRoot(r.legacy_runtime_roots, r.root) == v03,
        "the v0.x folder wins once it holds a save");
  Check(thps::SelectLegacyRuntimeRoot({}, r.root).empty(), "no candidates: empty");
}

// End to end on the macOS layout: a v0.3 save in ~/.local/share/thps_p8 lands in
// Application Support/project8native/profiles/default, the original untouched.
void TestMacV03SaveAdopted() {
  TempTree tree;
  const fs::path home = tree.path / "home";
  const fs::path install = tree.path / "install";
  fs::create_directories(install);
  const auto r = thps::ResolveDesktopUserDataRootFor({"", home.string()}, thps::DesktopPlatform::kMacOS);
  const fs::path v03 = home / ".local" / "share" / "thps_p8";
  const fs::path save = fs::path("B13EBABEBABEBABE") / "415607DD" / "00000001" /
                        "Project 8 Saved Content" / "skater-progress";
  Put(v03 / save, "v0.3 save");
  Put(v03 / "achievements" / "a", "ach");
  Put(v03 / "logs" / "old.log", "log");
  const auto before = Snapshot(v03);
  const thps::DesktopAdoptionRequest request{
      r.root, install, thps::SelectLegacyRuntimeRoot(r.legacy_runtime_roots, r.root)};
  const auto result = thps::AdoptDesktopUserData(
      thps::ResolveProfilePaths({.program_root = install, .profiles_root = r.root / "profiles"}),
      request);
  const fs::path profile = r.root / "profiles" / "default";
  Check(result.ok && result.adopted && result.from.size() == 1 && result.from[0] == v03,
        "macOS: the v0.3 folder is the adoption source");
  Check(Get(profile / save) == "v0.3 save" && Get(profile / "achievements" / "a") == "ach",
        "macOS: the v0.3 save and achievements are copied");
  Check(!fs::exists(profile / "logs" / "old.log"), "macOS: v0.3 logs are not copied");
  Check(Snapshot(v03) == before, "macOS: the v0.3 folder is untouched");
}

}  // namespace

// Side by side: a directly started archive shares the installed copy's / AppImage's disc copy
// instead of asking for the disc again when that is the only copy there is.
void TestDesktopGameRootSharesTheInstalledDiscCopy() {
  TempTree tree;
  const fs::path home = tree.path / "home";
  const fs::path root = home / ".local/share/project8native";
  const thps::UserDataEnvironment env{{}, home.string(), {}};
  const auto linux_root = [&](const std::string& override_root = {}) {
    return thps::DesktopGameRoot(root, env, thps::DesktopPlatform::kLinux, override_root);
  };
  Check(linux_root() == root / "game", "no copy anywhere: the user-data folder, as before");
  Put(home / ".local/opt/thps-p8/game/default.xex", "xex");
  Check(linux_root() == home / ".local/opt/thps-p8/game", "the installed copy's disc is used when it is the only one");
  Check(thps::DesktopGameRoot(root, env, thps::DesktopPlatform::kMacOS, {}) == root / "game" &&
            thps::DesktopGameRoot(root, env, thps::DesktopPlatform::kWindows, {}) == root / "game",
        "only Linux has an installed copy to share");
  Put(tree.path / "elsewhere/game/default.xex", "xex");
  Check(linux_root((tree.path / "elsewhere").string()) == tree.path / "elsewhere/game",
        "THPS_P8_ROOT names the install root, as for the wrapper");
  Check(linux_root("relative/root") == home / ".local/opt/thps-p8/game", "a relative override is ignored");
  Put(root / "game/default.xex", "xex");
  Check(linux_root() == root / "game", "the folder's own copy always wins");
}

int main() {
  TestDesktopGameRootSharesTheInstalledDiscCopy();
  TestResolution();
  TestLegacyCandidatesPerPlatform();
  TestSelectLegacyRuntimeRoot();
  TestMacV03SaveAdopted();
  TestUnwritable();
  TestFreshInstall();
  TestPortableOnly();
  TestLegacyOnly();
  TestBothPresent();
  TestMarkerIdempotence();
  TestXdgWins();
  TestInstallUserdataMerge();
  TestDeckMarkerRespected();
  if (failures) std::cerr << failures << " failure(s)\n";
  return failures ? 1 : 0;
}
