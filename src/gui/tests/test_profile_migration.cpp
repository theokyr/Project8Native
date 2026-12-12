#include <barrier>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "../src/profile_migration.h"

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
      ("thps-profile-migration-" + std::to_string(std::rand()) + "-" +
       std::to_string(reinterpret_cast<std::uintptr_t>(this)));
  TempTree() { fs::create_directories(path); }
  ~TempTree() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void Put(const fs::path& path, std::string_view bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string Get(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}

thps::ResolvedProfilePaths Paths(const fs::path& program,
                                 const fs::path& profiles,
                                 std::string profile = "default") {
  thps::ProfilePathRequest request;
  request.program_root = program;
  request.profiles_root = profiles;
  request.profile_name = std::move(profile);
  return thps::ResolveProfilePaths(request);
}

thps::DefaultProfileMigrationSources Sources(const fs::path& launcher,
                                              const fs::path& runtime) {
  return {.launcher_root = launcher, .user_data_root = runtime};
}

void TestCombinedCopyAndIdempotence() {
  TempTree tree;
  const fs::path program = tree.path / "portable";
  const fs::path launcher = tree.path / "launcher-state";
  const fs::path runtime = tree.path / "xdg/thps_p8";
  const fs::path profiles = tree.path / "profiles";
  Put(launcher / "config/settings.toml", std::string("a\0b\n", 4));
  Put(launcher / "config/hash-vector", "abc");
  Put(launcher / "config/install.toml", "install-wide");
  Put(program / "config/wrong.toml", "not the explicit launcher source");
  Put(program / "saves/wrong.dat", "not a ReXGlue career source");
  Put(runtime / "0000000000000001/career/slot.dat", "SAVE-BYTES");
  Put(runtime / "achievements.json", "ACHIEVEMENTS");
  Put(runtime / "future-state/nested.bin", "FUTURE");
  Put(runtime / "cache/blob", "CACHE");
  Put(runtime / "config/runtime.toml", "RUNTIME-CONFIG");
  Put(runtime / "logs/old.log", "LOG");
  Put(runtime / ".thp8-staging/private", "INTERNAL");

  const auto paths = Paths(program, profiles);
  const auto first = thps::AdoptPortableDefaultProfile(
      paths, Sources(launcher, runtime));
  const fs::path destination = profiles / "default";
  Check(first.ok && first.adopted, "combined first adoption succeeds");
  Check(Get(destination / "config/settings.toml") ==
            std::string("a\0b\n", 4),
        "launcher settings copy is byte exact");
  Check(Get(destination / "0000000000000001/career/slot.dat") ==
            "SAVE-BYTES" &&
            Get(destination / "achievements.json") == "ACHIEVEMENTS" &&
            Get(destination / "future-state/nested.bin") == "FUTURE",
        "all safe runtime top-level state maps directly into profile root");
  Check(!fs::exists(destination / "cache") &&
            !fs::exists(destination / "logs") &&
            !fs::exists(destination / ".thp8-staging") &&
            !fs::exists(destination / "config/runtime.toml") &&
            !fs::exists(destination / "config/install.toml") &&
            !fs::exists(destination / "saves/wrong.dat"),
        "cache/config/logs/internal/install and portable saves are excluded");
  Check(Get(runtime / "0000000000000001/career/slot.dat") == "SAVE-BYTES",
        "migration is copy-only");
  Check(Get(destination / ".thp8-default-profile").find(
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") !=
            std::string::npos,
        "marker retains the known SHA-256 abc vector");

  Put(destination / "0000000000000001/career/slot.dat", "NEW-SAVE");
  const auto second = thps::AdoptPortableDefaultProfile(
      paths, Sources(launcher, runtime));
  Check(second.ok && !second.adopted &&
            Get(destination / "0000000000000001/career/slot.dat") == "NEW-SAVE",
        "idempotence preserves authoritative destination evolution");
  Put(runtime / "0000000000000001/career/slot.dat", "LATE-WRITE");
  const auto drift = thps::AdoptPortableDefaultProfile(
      paths, Sources(launcher, runtime));
  Check(drift.ok && !drift.adopted &&
            Get(destination / "0000000000000001/career/slot.dat") == "NEW-SAVE",
        "a valid V2 receipt makes later legacy source drift irrelevant");
  std::error_code ec;
  fs::create_symlink(tree.path / "outside", runtime / "unsafe-after-adoption", ec);
  if (!ec) {
    const auto unsafe_drift = thps::AdoptPortableDefaultProfile(
        paths, Sources(launcher, runtime));
    Check(unsafe_drift.ok && !unsafe_drift.adopted &&
              Get(destination / "0000000000000001/career/slot.dat") ==
                  "NEW-SAVE",
          "V2 receipt bypasses even unsafe post-adoption legacy changes");
  }

  // Side by side: whatever a version later writes into the adopted profile (a link here) and a
  // later version's receipt never make this one refuse to start or adopt again.
  ec.clear();
  fs::create_symlink(tree.path / "outside", destination / "later-link", ec);
  if (!ec) {
    const auto with_link = thps::AdoptPortableDefaultProfile(paths, Sources(launcher, runtime));
    Check(with_link.ok && !with_link.adopted,
          "a closed profile is not inspected: a non-regular entry inside it is not a failure");
    fs::remove(destination / "later-link", ec);
  }
  const std::string v2 = Get(destination / ".thp8-default-profile");
  std::string v3 = v2;
  v3.replace(v3.find("= 2\n"), 4, "= 3\n");
  Put(destination / ".thp8-default-profile", v3 + "a later version's own lines\n");
  const auto newer = thps::AdoptPortableDefaultProfile(paths, Sources(launcher, runtime));
  Check(newer.ok && !newer.adopted &&
            Get(destination / "0000000000000001/career/slot.dat") == "NEW-SAVE" &&
            Get(destination / ".thp8-default-profile") == v3 + "a later version's own lines\n",
        "a later version's receipt closes adoption here too, and is left untouched");
  Put(destination / ".thp8-default-profile", v2);
}

static_assert(thps::kDefaultProfileMigrationVersion == 2,
              "frozen: shipped launchers refuse to start on a receipt version they do not know");

void TestEmptyIdenticalAndDivergentDestinations() {
  TempTree empty;
  Put(empty.path / "runtime/uid/slot", "one");
  fs::create_directories(empty.path / "profiles/default");
  auto result = thps::AdoptPortableDefaultProfile(
      Paths(empty.path / "portable", empty.path / "profiles"),
      Sources(empty.path / "launcher", empty.path / "runtime"));
  Check(result.ok && result.adopted &&
            Get(empty.path / "profiles/default/uid/slot") == "one",
        "an existing empty destination is populated");

  TempTree identical;
  Put(identical.path / "launcher/config/settings", "same");
  Put(identical.path / "profiles/default/config/settings", "same");
  result = thps::AdoptPortableDefaultProfile(
      Paths(identical.path / "portable", identical.path / "profiles"),
      Sources(identical.path / "launcher", identical.path / "runtime"));
  Check(result.ok && result.adopted &&
            fs::exists(identical.path / "profiles/default/.thp8-default-profile"),
        "an exact pre-existing copy is adopted by marker only");

  TempTree divergent;
  Put(divergent.path / "runtime/uid/slot", "source");
  Put(divergent.path / "profiles/default/uid/slot", "different");
  result = thps::AdoptPortableDefaultProfile(
      Paths(divergent.path / "portable", divergent.path / "profiles"),
      Sources(divergent.path / "launcher", divergent.path / "runtime"));
  Check(!result.ok &&
            Get(divergent.path / "profiles/default/uid/slot") == "different" &&
            !fs::exists(divergent.path / "profiles/default/.thp8-default-profile"),
        "divergent destination is untouched and unmarked");
}

// The Deck wrapper's route: a partial dev-era profiles/default (header, cache) beside the real save in
// the legacy root. Missing source files are copied in, existing ones win, and the result is marked.
void TestMergeIntoExistingKeepsExistingAndAddsMissing() {
  TempTree tree;
  Put(tree.path / "runtime/uid/slot/save", "real save");
  Put(tree.path / "runtime/uid/header", "source header");
  Put(tree.path / "profiles/default/uid/header", "existing header");
  Put(tree.path / "profiles/default/cache/shader", "dev cache");
  auto sources = Sources(tree.path / "launcher", tree.path / "runtime");
  sources.merge_into_existing = true;
  auto result = thps::AdoptPortableDefaultProfile(
      Paths(tree.path / "portable", tree.path / "profiles"), sources);
  Check(result.ok && result.adopted &&
            Get(tree.path / "profiles/default/uid/slot/save") == "real save" &&
            Get(tree.path / "profiles/default/uid/header") == "existing header" &&
            Get(tree.path / "profiles/default/cache/shader") == "dev cache" &&
            Get(tree.path / "runtime/uid/slot/save") == "real save" &&
            fs::exists(tree.path / "profiles/default/.thp8-default-profile"),
        "merge copies the missing save, keeps existing files, leaves the source");
  Put(tree.path / "runtime/uid/later", "written after adoption");
  result = thps::AdoptPortableDefaultProfile(
      Paths(tree.path / "portable", tree.path / "profiles"), sources);
  Check(result.ok && !result.adopted &&
            !fs::exists(tree.path / "profiles/default/uid/later"),
        "a merged profile is closed: later legacy writes are not imported");

  TempTree clash;
  Put(clash.path / "runtime/uid/slot", "file in source");
  Put(clash.path / "profiles/default/uid/slot/inner", "directory at destination");
  auto clash_sources = Sources(clash.path / "launcher", clash.path / "runtime");
  clash_sources.merge_into_existing = true;
  result = thps::AdoptPortableDefaultProfile(
      Paths(clash.path / "portable", clash.path / "profiles"), clash_sources);
  Check(!result.ok &&
            !fs::exists(clash.path / "profiles/default/.thp8-default-profile"),
        "a file/directory clash refuses and stays unmarked");
}

void TestUnsafeOverlapScopeAndMarker() {
  TempTree unsafe;
  fs::create_directories(unsafe.path / "runtime/uid");
  std::error_code ec;
  fs::create_symlink(unsafe.path / "outside", unsafe.path / "runtime/uid/link", ec);
  if (!ec) {
    const auto linked = thps::AdoptPortableDefaultProfile(
        Paths(unsafe.path / "portable", unsafe.path / "profiles"),
        Sources(unsafe.path / "launcher", unsafe.path / "runtime"));
    Check(!linked.ok && !fs::exists(unsafe.path / "profiles/default"),
          "source symlink fails before publication");
  }

  TempTree sibling;
  Put(sibling.path / "runtime/uid/slot", "safe");
  fs::create_directories(sibling.path / "profiles");
  fs::create_symlink(sibling.path / "outside",
                     sibling.path / "profiles/unrelated", ec);
  const auto isolated = thps::AdoptPortableDefaultProfile(
      Paths(sibling.path / "portable", sibling.path / "profiles"),
      Sources(sibling.path / "launcher", sibling.path / "runtime"));
  Check(isolated.ok &&
            Get(sibling.path / "profiles/default/uid/slot") == "safe",
        "unsafe unrelated sibling profile does not block adoption");

  TempTree overlap;
  Put(overlap.path / "runtime/uid/slot", "state");
  const auto nested = thps::AdoptPortableDefaultProfile(
      Paths(overlap.path / "portable",
            overlap.path / "runtime/uid/profiles"),
      Sources(overlap.path / "launcher", overlap.path / "runtime"));
  Check(!nested.ok &&
            !fs::exists(overlap.path / "runtime/uid/profiles/default"),
        "source/destination overlap fails before mutation");

  TempTree scope;
  Put(scope.path / "runtime/uid/slot", "state");
  const auto named = thps::AdoptPortableDefaultProfile(
      Paths(scope.path / "portable", scope.path / "profiles", "skater"),
      Sources(scope.path / "launcher", scope.path / "runtime"));
  Check(named.ok && !named.adopted && !fs::exists(scope.path / "profiles"),
        "named profiles do not adopt default state");
  thps::ProfilePathRequest legacy_request;
  legacy_request.program_root = scope.path / "portable";
  const auto legacy = thps::AdoptPortableDefaultProfile(
      thps::ResolveProfilePaths(legacy_request),
      Sources({}, scope.path / "runtime"));
  Check(legacy.ok && !legacy.adopted,
        "implicit portable selection remains a no-op");

  TempTree corrupt;
  Put(corrupt.path / "profiles/default/.thp8-default-profile",
      "version = 999\n");
  const auto invalid = thps::AdoptPortableDefaultProfile(
      Paths(corrupt.path / "portable", corrupt.path / "profiles"));
  Check(!invalid.ok, "unknown or corrupt migration marker fails closed");
}

void TestPortableFallbackAndV1Upgrade() {
  TempTree fallback;
  Put(fallback.path / "portable/config/settings", "P");
  Put(fallback.path / "portable/saves/slot", "DO-NOT-COPY");
  const auto adopted = thps::AdoptPortableDefaultProfile(
      Paths(fallback.path / "portable", fallback.path / "profiles"));
  Check(adopted.ok &&
            Get(fallback.path / "profiles/default/config/settings") == "P" &&
            !fs::exists(fallback.path / "profiles/default/saves"),
        "portable fallback adopts config but never claims portable saves");

  TempTree upgrade;
  const fs::path program = upgrade.path / "portable";
  const fs::path profiles = upgrade.path / "profiles";
  Put(program / "config/settings", "P");
  Put(program / "saves/slot", "OLD");
  Put(profiles / "default/config/settings", "P");
  Put(profiles / "default/saves/slot", "OLD");
  Put(upgrade.path / "runtime/uid/career", "NEW");
  Put(profiles / "default/.thp8-default-profile",
      "thp8_default_profile_migration = 1\n"
      "source = \"portable-default\"\n"
      "5c62e091b8c0565f1bafad0dad5934276143ae2ccef7a5381e8ada5b1a8d26d2  15:config/settings\n"
      "099d90cbee62f89e6478e153eb3240efcbe4ac2231bedc3e84549bbeaaba87e8  10:saves/slot\n");
  Put(profiles / "default/config/settings", "EVOLVED");
  std::error_code ec;
  fs::remove_all(program, ec);
  const auto upgraded = thps::AdoptPortableDefaultProfile(
      Paths(program, profiles),
      Sources(upgrade.path / "missing-launcher", upgrade.path / "runtime"));
  Check(upgraded.ok && upgraded.adopted &&
            Get(profiles / "default/config/settings") == "EVOLVED" &&
            Get(profiles / "default/saves/slot") == "OLD" &&
            Get(profiles / "default/uid/career") == "NEW" &&
            Get(profiles / "default/.thp8-default-profile").find(
                "migration = 2") != std::string::npos,
        "valid V1 profile upgrades after source removal preserve evolved state");
}

void TestConcurrentFirstPublication() {
  TempTree tree;
  Put(tree.path / "launcher/config/settings", "settings");
  Put(tree.path / "runtime/uid/slot", std::string(1024 * 1024, 's'));
  const auto paths = Paths(tree.path / "portable", tree.path / "profiles");
  const auto sources = Sources(tree.path / "launcher", tree.path / "runtime");
  constexpr std::size_t kWorkers = 8;
  std::barrier start(static_cast<std::ptrdiff_t>(kWorkers));
  std::vector<thps::ProfileMigrationResult> results(kWorkers);
  std::vector<std::thread> workers;
  for (std::size_t i = 0; i < kWorkers; ++i) {
    workers.emplace_back([&, i] {
      start.arrive_and_wait();
      results[i] = thps::AdoptPortableDefaultProfile(paths, sources);
    });
  }
  for (auto& worker : workers) worker.join();
  bool all_ok = true;
  for (const auto& result : results) all_ok = all_ok && result.ok;
  Check(all_ok && Get(tree.path / "profiles/default/uid/slot") ==
                         std::string(1024 * 1024, 's'),
        "concurrent launches accept one complete matching winner");
}

void TestFailedMarkerWriteLeavesNoTemporary() {
#ifndef _WIN32
  if (::geteuid() == 0) return;
  TempTree tree;
  Put(tree.path / "launcher/config/settings", "same");
  Put(tree.path / "profiles/default/config/settings", "same");
  std::error_code ec;
  fs::permissions(tree.path / "profiles/default",
                  fs::perms::owner_read | fs::perms::owner_exec,
                  fs::perm_options::replace, ec);
  const auto result = thps::AdoptPortableDefaultProfile(
      Paths(tree.path / "portable", tree.path / "profiles"),
      Sources(tree.path / "launcher", tree.path / "runtime"));
  fs::permissions(tree.path / "profiles/default", fs::perms::owner_all,
                  fs::perm_options::replace, ec);
  bool temporary = false;
  for (const auto& entry : fs::directory_iterator(tree.path / "profiles/default")) {
    temporary |= entry.path().filename().string().starts_with(
        ".thp8-default-profile.tmp-");
  }
  Check(!result.ok && !temporary,
        "failed marker write removes its temporary file");
#endif
}
}  // namespace

int main() {
  TestCombinedCopyAndIdempotence();
  TestEmptyIdenticalAndDivergentDestinations();
  TestMergeIntoExistingKeepsExistingAndAddsMissing();
  TestUnsafeOverlapScopeAndMarker();
  TestPortableFallbackAndV1Upgrade();
  TestConcurrentFirstPublication();
  TestFailedMarkerWriteLeavesNoTemporary();
  if (failures != 0) {
    std::cerr << failures << " profile migration test(s) failed\n";
    return 1;
  }
  std::cout << "profile migration tests passed\n";
  return 0;
}
