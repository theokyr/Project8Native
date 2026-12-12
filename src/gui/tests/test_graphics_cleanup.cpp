// Old graphics files: which prepared sets and cooked pipelines are stale, and the
// guard around removing them. Real files under a scratch data root (POSIX: atime
// and mtime are set with utimensat, links with symlink). The data root is
// temporary and removed at the end.

#include "../src/graphics_cleanup.h"
#include "../src/native_pipeline_cook.h"
#include "../src/native_translation_set.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
namespace nt = thps::native_translation;
namespace pc = thps::pipeline_cook;
namespace gc = thps::graphics_cleanup;

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

void Write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << text;
}

constexpr std::int64_t kDay = 24 * 60 * 60;
const std::int64_t kNow = static_cast<std::int64_t>(std::time(nullptr));

// Sets atime and mtime of one path (never following a link).
void Stamp(const fs::path& p, std::int64_t mtime, std::int64_t atime = -1) {
  timespec times[2];
  times[0].tv_sec = atime < 0 ? mtime : atime;
  times[0].tv_nsec = 0;
  times[1].tv_sec = mtime;
  times[1].tv_nsec = 0;
  ::utimensat(AT_FDCWD, p.c_str(), times, AT_SYMLINK_NOFOLLOW);
}

// Every file inside, then the directory itself.
void Age(const fs::path& dir, std::int64_t when) {
  for (const auto& entry : fs::directory_iterator(dir)) Stamp(entry.path(), when);
  Stamp(dir, when);
}

std::string Hex64(char c) { return std::string(64, c); }

// A valid set: receipt + four files a pair. `tag` makes the key unique.
std::string MakeSet(const fs::path& store, char tag, int pairs = 2) {
  nt::Receipt r;
  r.inputs.recipe_sha256 = Hex64('a');
  r.inputs.translator_sha256 = Hex64(tag);
  r.inputs.game_data_sha256 = Hex64('c');
  r.inputs.sdk_identity = "sdk";
  r.set_key = nt::ComputeSetKey(r.inputs);
  r.pairs = static_cast<std::uint64_t>(pairs);
  r.files = r.pairs * 4;
  r.bytes = 1000;
  r.manifest_sha256 = Hex64('d');
  const fs::path dir = store / r.set_key;
  for (int i = 0; i < pairs; ++i)
    for (const char* ext : {"vert.spv", "frag.spv", "json", "abi"})
      Write(dir / ("translated_" + std::to_string(i) + "_0." + ext), std::string(100, 'x'));
  Write(dir / nt::kReceiptName, nt::RenderReceipt(r));
  return r.set_key;
}

// A valid cook of `set_key`. `tag` makes the key unique.
std::string MakeCook(const fs::path& store, const std::string& set_key, char tag) {
  pc::CookReceipt r;
  r.inputs.set_key = set_key;
  r.inputs.recipe_sha256 = Hex64('e');
  r.inputs.tool_sha256 = Hex64(tag);
  r.inputs.device.vendor_id = 0x1002;
  r.inputs.device.device_id = 0x163f;
  r.inputs.device.driver_version = 1;
  r.inputs.device.cache_uuid = std::string(32, 'f');
  r.cook_key = pc::ComputeCookKey(r.inputs);
  r.pipelines = 10;
  r.created = 10;
  const fs::path dir = store / r.cook_key;
  Write(dir / pc::kReceiptName, pc::RenderCookReceipt(r));
  Write(dir / pc::kPrewarmName, std::string(500, 'p'));
  Write(dir / pc::kVkCacheName, std::string(700, 'v'));
  return r.cook_key;
}

struct Root {
  fs::path root;
  fs::path sets, cooks;
  explicit Root(const char* name) {
    const char* home = std::getenv("HOME");
    root = fs::path(home ? home : "/tmp") / ".cache" / "project8-native" / "tmp" /
           (std::string("graphics-cleanup-") + name + "-" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(root, ec);
    sets = root / nt::kStoreDirName;
    cooks = root / pc::kStoreDirName;
    fs::create_directories(sets);
    fs::create_directories(cooks);
  }
  ~Root() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
};

const gc::Entry* Find(const gc::ScanResult& scan, const fs::path& path) {
  for (const gc::Entry& e : scan.stale)
    if (e.path == path) return &e;
  return nullptr;
}

gc::ScanInput Input(const Root& r, const std::string& own_set, const std::string& own_cook) {
  gc::ScanInput in;
  in.data_root = r.root;
  in.own_set_key = own_set;
  in.own_cook_key = own_cook;
  in.now = kNow;
  return in;
}

void TestClassification() {
  Root r("classify");
  const std::int64_t old = kNow - 40 * kDay;
  const std::int64_t recent = kNow - 2 * kDay;

  // This version: old files everywhere, never offered.
  const std::string own = MakeSet(r.sets, '1');
  const std::string own_cook = MakeCook(r.cooks, own, '1');
  Age(r.sets / own, old);
  Age(r.cooks / own_cook, old);
  // A cook of this version's set for an old driver: not this version's cook, judged by age.
  const std::string own_old_driver = MakeCook(r.cooks, own, '9');
  Age(r.cooks / own_old_driver, old);

  // A newer version that writes the marker and played two days ago.
  const std::string marked = MakeSet(r.sets, '2');
  Age(r.sets / marked, old);
  gc::TouchLastUsed(r.sets / marked);
  Stamp(r.sets / marked / gc::kLastUsedName, recent);
  Stamp(r.sets / marked, old);

  // A shipped version (no marker): set and cook files old, but the game read the
  // cook's Vulkan cache two days ago (atime), so the set is in use too.
  const std::string shipped = MakeSet(r.sets, '3');
  const std::string shipped_cook = MakeCook(r.cooks, shipped, '3');
  Age(r.sets / shipped, old);
  Age(r.cooks / shipped_cook, old);
  Stamp(r.cooks / shipped_cook / pc::kVkCacheName, old, recent);
  Stamp(r.cooks / shipped_cook, old);

  // A version nobody has run for 40 days, with its cook.
  const std::string unused = MakeSet(r.sets, '4');
  const std::string unused_cook = MakeCook(r.cooks, unused, '4');
  Age(r.sets / unused, old);
  Age(r.cooks / unused_cook, old);

  // The in-game miss path added a pair to an otherwise old set: its directory mtime.
  const std::string grown = MakeSet(r.sets, '5');
  Age(r.sets / grown, old);
  Stamp(r.sets / grown, recent);

  // Unfinished: a work directory, a manifest left beside it, a set without a
  // receipt, a set short of files, a cook without its cache file. All recent.
  Write(r.sets / (std::string(32, 'a') + ".partial") / "translated_x", "x");
  Write(r.sets / (std::string(32, 'a') + ".manifest.tmp"), "m");
  Write(r.cooks / (std::string(32, 'b') + ".partial") / "x", "x");
  Write(r.sets / std::string(32, 'c') / "translated_0_0.abi", "x");
  const std::string short_set = MakeSet(r.sets, '6');
  fs::remove(r.sets / short_set / "translated_0_0.abi");
  const std::string short_cook = MakeCook(r.cooks, short_set, '6');
  fs::remove(r.cooks / short_cook / pc::kVkCacheName);

  // A receipt this build cannot read (a later version's?): recent, kept; old, offered.
  Write(r.sets / std::string(32, 'd') / nt::kReceiptName, "{\n \"schema\": \"v9\"\n}\n");
  Write(r.sets / std::string(32, 'e') / nt::kReceiptName, "{\n \"schema\": \"v9\"\n}\n");
  Age(r.sets / std::string(32, 'e'), old);

  // Not ours: names outside the two kinds, and links, are never listed.
  Write(r.sets / "active.json", nt::RenderActive(own));
  Write(r.sets / "notes" / "x", "x");
  Write(r.root / "elsewhere" / std::string(32, '7') / "keep.bin", "outside");
  Age(r.root / "elsewhere" / std::string(32, '7'), old);
  fs::create_directory_symlink(r.root / "elsewhere" / std::string(32, '7'),
                               r.sets / std::string(32, '7'));
  fs::create_directory_symlink(r.root / "elsewhere", r.sets / (std::string(32, '8') + ".partial"));

  const gc::ScanResult scan = gc::ScanStale(Input(r, own, own_cook));
  Check(!Find(scan, r.sets / own) && !Find(scan, r.cooks / own_cook),
        "this version's set and cook are never stale, however old");
  Check(Find(scan, r.cooks / own_old_driver) &&
            Find(scan, r.cooks / own_old_driver)->reason == gc::Reason::Unused,
        "an old cook of this version's set for another driver ages out");
  Check(!Find(scan, r.sets / marked), "a set another version marked two days ago is kept");
  Check(!Find(scan, r.sets / shipped) && !Find(scan, r.cooks / shipped_cook),
        "a shipped version's set and cook are kept while the game still reads the cook");
  Check(Find(scan, r.sets / unused) && Find(scan, r.cooks / unused_cook),
        "a set and cook nobody used for 40 days are stale");
  Check(Find(scan, r.sets / unused)->reason == gc::Reason::Unused &&
            Find(scan, r.sets / unused)->bytes >= 800,
        "unused, with its size");
  Check(!Find(scan, r.sets / grown), "a set the miss path grew recently is kept");
  Check(Find(scan, r.sets / (std::string(32, 'a') + ".partial")) &&
            Find(scan, r.sets / (std::string(32, 'a') + ".manifest.tmp")) &&
            Find(scan, r.cooks / (std::string(32, 'b') + ".partial")),
        "work a failed or cancelled preparation left is stale");
  const gc::Entry* no_receipt = Find(scan, r.sets / std::string(32, 'c'));
  Check(no_receipt && no_receipt->reason == gc::Reason::Unfinished, "a set without a receipt is unfinished");
  Check(Find(scan, r.sets / short_set) && Find(scan, r.sets / short_set)->reason == gc::Reason::Unfinished,
        "a set short of files is unfinished");
  Check(Find(scan, r.cooks / short_cook) &&
            Find(scan, r.cooks / short_cook)->reason == gc::Reason::Unfinished,
        "a cook without its cache file is unfinished");
  Check(!Find(scan, r.sets / std::string(32, 'd')),
        "a receipt this build cannot read is not 'unfinished': kept while recent");
  Check(Find(scan, r.sets / std::string(32, 'e')) &&
            Find(scan, r.sets / std::string(32, 'e'))->reason == gc::Reason::Unused,
        "... and offered once old");
  Check(!Find(scan, r.sets / std::string(32, '7')) &&
            !Find(scan, r.sets / (std::string(32, '8') + ".partial")),
        "links are never listed");
  std::uint64_t sum = 0;
  for (const gc::Entry& e : scan.stale) sum += e.bytes;
  Check(sum == scan.bytes && scan.bytes > 0, "total is the sum of the entries");
  Check(scan.stale.size() == 10, "ten stale entries");

  // Unknown own cook (the set is not ready here): cooks of this version's set are kept.
  const gc::ScanResult no_cook_key = gc::ScanStale(Input(r, own, ""));
  Check(!Find(no_cook_key, r.cooks / own_old_driver) && !Find(no_cook_key, r.cooks / own_cook),
        "with no cook key, every cook of this version's set is kept");

  // A linked store is skipped whole.
  Root linked("linked");
  fs::remove(linked.cooks);
  fs::create_directory_symlink(r.cooks, linked.cooks);
  const gc::ScanResult via_link = gc::ScanStale(Input(linked, "", ""));
  Check(via_link.stale.empty(), "a linked store is never scanned");
}

void TestTouch() {
  Root r("touch");
  const std::string key = MakeSet(r.sets, '1');
  Age(r.sets / key, kNow - 100 * kDay);
  Check(gc::LastUsed(r.sets / key, gc::Kind::Set) <= kNow - 99 * kDay, "old before the touch");
  gc::TouchLastUsed(r.sets / key);
  Check(fs::is_regular_file(r.sets / key / gc::kLastUsedName), "the marker is created");
  Check(gc::LastUsed(r.sets / key, gc::Kind::Set) >= kNow - 5, "and counts as a use now");
  Check(nt::CheckSetCheap(r.sets / key, key).ok(), "the marker does not disturb the set's own check");
  gc::TouchLastUsed(r.sets / std::string(32, '0'));
  Check(!fs::exists(r.sets / std::string(32, '0')), "touching a missing set creates nothing");
}

void TestRemoval() {
  Root r("remove");
  const std::int64_t old = kNow - 40 * kDay;
  const std::string own = MakeSet(r.sets, '1');
  const std::string own_cook = MakeCook(r.cooks, own, '1');
  const std::string stale = MakeSet(r.sets, '2');
  const std::string stale_cook = MakeCook(r.cooks, stale, '2');
  const std::string kept = MakeSet(r.sets, '3');
  Age(r.sets / own, old);
  Age(r.sets / stale, old);
  Age(r.cooks / stale_cook, old);
  Write(r.sets / (std::string(32, 'a') + ".partial") / "x", "x");
  // A link inside a stale set to a file outside: removed as a link, the target stays.
  Write(r.root / "outside.txt", "keep me");
  fs::create_symlink(r.root / "outside.txt", r.sets / stale / "link");
  Stamp(r.sets / stale, old);
  Check(nt::WriteActiveAtomic(r.sets, stale, nullptr), "active.json names the stale set");
  const gc::ScanInput in = Input(r, own, own_cook);

  // The guard: nothing is removed while a game runs, or when that cannot be told.
  const auto before = gc::ScanStale(in);
  Check(before.stale.size() == 3, "three entries offered");
  auto running = gc::RemoveStale(in, [] { return gc::GameCheck::Running; });
  Check(running.status == gc::RemoveStatus::GameRunning && running.removed == 0 &&
            fs::exists(r.sets / stale / nt::kReceiptName),
        "a running game: nothing removed");
  auto unknown = gc::RemoveStale(in, [] { return gc::GameCheck::Unknown; });
  Check(unknown.status == gc::RemoveStatus::CheckFailed && fs::exists(r.sets / stale),
        "an unanswered check: nothing removed");
  // The gate: once this version's graphics are ready, nothing is removed, and the
  // game is not even asked about.
  {
    gc::ScanInput gated = in;
    bool asked = false;
    gated.prepare_needed = [] { return false; };
    auto ready = gc::RemoveStale(gated, [&] { asked = true; return gc::GameCheck::Clear; });
    Check(ready.status == gc::RemoveStatus::NotNeeded && ready.removed == 0 && !asked &&
              fs::exists(r.sets / stale / nt::kReceiptName),
          "graphics ready: nothing removed");
    bool locked_during_gate = false;
    gated.prepare_needed = [&] {
      nt::StoreLock other;
      bool busy = false;
      std::string error;
      locked_during_gate = !nt::StoreLock::Acquire(r.sets, &other, &busy, &error) && busy;
      return true;
    };
    auto refused = gc::RemoveStale(gated, [] { return gc::GameCheck::Running; });
    Check(locked_during_gate && refused.status == gc::RemoveStatus::GameRunning,
          "the gate is asked under the store lock");
  }
  auto no_check = gc::RemoveStale(in, {});
  Check(no_check.status == gc::RemoveStatus::CheckFailed, "no check at all: nothing removed");
  {
    nt::StoreLock lock;
    bool busy = false;
    Check(nt::StoreLock::Acquire(r.sets, &lock, &busy, nullptr), "a preparation holds the lock");
    bool asked = false;
    auto locked = gc::RemoveStale(in, [&] {
      asked = true;
      return gc::GameCheck::Clear;
    });
    Check(locked.status == gc::RemoveStatus::Busy && !asked && fs::exists(r.sets / stale),
          "a preparation running: nothing removed, nothing asked");
  }

  // Partial failure: one entry cannot be removed (its folder is read-only).
  const fs::path stuck = r.cooks / stale_cook;
  auto partial = gc::RemoveStale(in, [] { return gc::GameCheck::Clear; }, [&](const gc::Entry& e) {
    if (e.path == stuck) ::chmod(stuck.c_str(), 0500);
  });
  ::chmod(stuck.c_str(), 0700);
  const bool root_user = ::geteuid() == 0;
  if (!root_user) {
    Check(partial.status == gc::RemoveStatus::Partial && partial.removed == 2 && partial.failed == 1,
          "one entry failed: partial, the rest removed");
    const auto again = gc::ScanStale(in);
    Check(again.stale.size() == 1 && again.stale[0].path == stuck,
          "the failed entry is offered again");
    Check(fs::exists(stuck / pc::kReceiptName),
          "a read-only folder kept its receipt (nothing inside could go)");
  }
  Check(!fs::exists(r.sets / stale) && !fs::exists(r.sets / (std::string(32, 'a') + ".partial")),
        "the stale set and the work directory are gone");
  Check(fs::exists(r.root / "outside.txt"), "a link's target outside the store is untouched");
  Check(fs::exists(r.sets / own / nt::kReceiptName) && fs::exists(r.cooks / own_cook) &&
            fs::exists(r.sets / kept),
        "this version's set and cook and a recent set are untouched");
  Check(nt::ReadActiveKey(r.sets) == own, "active.json that named a removed set names this version's");

  auto rest = gc::RemoveStale(in, [] { return gc::GameCheck::Clear; });
  if (!root_user)
    Check(rest.status == gc::RemoveStatus::Removed && rest.removed == 1 && rest.freed > 0,
          "the second press removes what is left");
  Check(gc::ScanStale(in).stale.empty(), "nothing left to remove");
  auto nothing = gc::RemoveStale(in, [] { return gc::GameCheck::Clear; });
  Check(nothing.status == gc::RemoveStatus::Nothing, "a press with nothing stale removes nothing");
}

void TestWorker() {
  Root r("worker");
  const std::string stale = MakeSet(r.sets, '2');
  Age(r.sets / stale, kNow - 40 * kDay);
  gc::CleanupWorker worker;
  Check(worker.RequestScan(Input(r, "", "")), "a scan starts");
  std::optional<gc::Update> update;
  for (int i = 0; i < 500 && !update; ++i) {
    update = worker.Take();
    if (!update) ::usleep(10000);
  }
  Check(update && !update->removal && update->scan.stale.size() == 1, "the scan reports the set");
  Check(worker.RequestRemove(Input(r, "", ""), [] { return gc::GameCheck::Clear; }), "a removal starts");
  update.reset();
  for (int i = 0; i < 500 && !update; ++i) {
    update = worker.Take();
    if (!update) ::usleep(10000);
  }
  Check(update && update->removal && update->removed.status == gc::RemoveStatus::Removed &&
            update->scan.stale.empty(),
        "the removal reports and re-scans");
  Check(!worker.busy(), "idle afterwards");
}

}  // namespace

int main() {
  TestClassification();
  TestTouch();
  TestRemoval();
  TestWorker();
  if (g_failures) {
    std::cerr << g_failures << " failure(s)\n";
    return 1;
  }
  std::cout << "graphics_cleanup: ok\n";
  return 0;
}
