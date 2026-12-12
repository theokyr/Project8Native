#include "graphics_cleanup.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <system_error>

#include "file_locations.h"
#include "native_pipeline_cook.h"
#include "native_translation_set.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;
namespace nt = thps::native_translation;
namespace pc = thps::pipeline_cook;

namespace thps::graphics_cleanup {

namespace {

constexpr const char* kManifestTmpSuffix = ".manifest.tmp";

bool EndsWith(const std::string& text, std::string_view suffix) {
  return text.size() >= suffix.size() &&
         text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// The newest of mtime (and atime when asked) of one path, never following a link.
// 0 when it cannot be read.
std::int64_t Stamp(const fs::path& path, bool with_atime) {
#if defined(_WIN32)
  (void)with_atime;
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  if (ec || fs::is_symlink(status) || !fs::exists(status)) return 0;
  const auto t = fs::last_write_time(path, ec);
  if (ec) return 0;
  // Its age on the file clock, applied to the system clock: no calendar or time
  // zone lookup.
  const auto age = fs::file_time_type::clock::now() - t;
  return std::chrono::duration_cast<std::chrono::seconds>(
             (std::chrono::system_clock::now() -
              std::chrono::duration_cast<std::chrono::system_clock::duration>(age))
                 .time_since_epoch())
      .count();
#else
  struct stat st {};
  if (::lstat(path.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) return 0;
  std::int64_t t = static_cast<std::int64_t>(st.st_mtime);
  if (with_atime) t = std::max(t, static_cast<std::int64_t>(st.st_atime));
  return t;
#endif
}

bool RealDirectory(const fs::path& path) {
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  return !ec && status.type() == fs::file_type::directory;
}

bool RealFile(const fs::path& path) {
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  return !ec && status.type() == fs::file_type::regular;
}

std::uint64_t FileBytes(const fs::path& path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  return ec ? 0 : static_cast<std::uint64_t>(size);
}

// A set's or cook's own state, read without following links.
enum class Health : std::uint8_t { Ok = 0, Unfinished, Unknown };

Health SetHealth(const fs::path& dir) {
  if (!RealFile(dir / nt::kReceiptName)) return Health::Unfinished;
  const nt::SetCheckResult check = nt::CheckSetCheap(dir);
  if (check.ok()) return Health::Ok;
  // A receipt that parsed but holds fewer files than it lists: damaged or cut short.
  if (check.check == nt::SetCheck::CountMismatch) return Health::Unfinished;
  return Health::Unknown;  // maybe a later version's receipt: judged by age only
}

Health CookHealth(const fs::path& dir, std::string* set_key) {
  if (!RealFile(dir / pc::kReceiptName)) return Health::Unfinished;
  pc::CookReceipt receipt;
  const pc::CookCheck check = pc::CheckCookCheap(dir, {}, &receipt);
  if (check == pc::CookCheck::Ok) {
    *set_key = receipt.inputs.set_key;
    return Health::Ok;
  }
  if (check == pc::CookCheck::FilesMissing) return Health::Unfinished;
  return Health::Unknown;
}

struct Found {
  Kind kind;
  fs::path path;
  Health health = Health::Ok;
  std::string set_key;  // a cook's set, when its receipt parsed
  std::int64_t last_used = 0;
};

// Direct children of `store` that are ours to judge. A linked store is skipped as a
// whole; a linked entry is never listed.
void List(const fs::path& store, Kind kind, std::vector<Found>* out) {
  if (!RealDirectory(store)) return;
  std::error_code ec;
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (nt::IsSetKey(name)) {
      if (RealDirectory(it->path())) out->push_back({kind, it->path()});
    } else if (EndsWith(name, nt::kPartialSuffix) &&
               nt::IsSetKey(name.substr(0, name.size() - std::string_view(nt::kPartialSuffix).size()))) {
      if (RealDirectory(it->path())) out->push_back({Kind::Work, it->path()});
    } else if (kind == Kind::Set && EndsWith(name, kManifestTmpSuffix) &&
               nt::IsSetKey(name.substr(0, name.size() - std::string_view(kManifestTmpSuffix).size()))) {
      if (RealFile(it->path())) out->push_back({Kind::Work, it->path()});
    }
  }
}

}  // namespace

std::int64_t LastUsed(const fs::path& dir, Kind kind) {
  std::int64_t t = std::max({Stamp(dir, false), Stamp(dir / kLastUsedName, false),
                             Stamp(dir / nt::kReceiptName, false)});
  if (kind == Kind::Cook)
    t = std::max({t, Stamp(dir / pc::kPrewarmName, true), Stamp(dir / pc::kVkCacheName, true)});
  return t;
}

void TouchLastUsed(const fs::path& dir) {
  if (dir.empty() || !RealDirectory(dir)) return;
  const fs::path marker = dir / kLastUsedName;
  std::error_code ec;
  const auto status = fs::symlink_status(marker, ec);
  if (fs::exists(status) && status.type() != fs::file_type::regular) return;
  // Rewriting the marker sets its modification time; file times are never set
  // directly.
  std::ofstream out(marker, std::ios::binary | std::ios::trunc);
  if (out) out << "used\n";
}

ScanResult ScanStale(const ScanInput& input) {
  ScanResult result;
  if (input.data_root.empty()) return result;
  std::vector<Found> found;
  List(input.data_root / nt::kStoreDirName, Kind::Set, &found);
  List(input.data_root / pc::kStoreDirName, Kind::Cook, &found);

  // Health and own use first, then a set takes the newest use of its cooks.
  std::set<std::string> protected_cooks;
  for (Found& f : found) {
    if (f.kind == Kind::Set) f.health = SetHealth(f.path);
    if (f.kind == Kind::Cook) f.health = CookHealth(f.path, &f.set_key);
    if (f.kind != Kind::Work) f.last_used = LastUsed(f.path, f.kind);
  }
  for (Found& set : found) {
    if (set.kind != Kind::Set) continue;
    const std::string key = set.path.filename().string();
    for (const Found& cook : found)
      if (cook.kind == Kind::Cook && cook.set_key == key)
        set.last_used = std::max(set.last_used, cook.last_used);
  }

  for (const Found& f : found) {
    const std::string name = f.path.filename().string();
    bool own = false;
    if (f.kind == Kind::Set) own = !input.own_set_key.empty() && name == input.own_set_key;
    if (f.kind == Kind::Cook)
      own = (!input.own_cook_key.empty() && name == input.own_cook_key) ||
            (input.own_cook_key.empty() && !input.own_set_key.empty() &&
             f.set_key == input.own_set_key);
    if (f.kind == Kind::Work) {
      // A work entry of this version's own key is still somebody's unfinished work;
      // it is only ever offered with no preparation running (the lock re-scan).
      Entry entry{Kind::Work, Reason::Unfinished, f.path, 0, 0};
      entry.bytes = RealFile(f.path) ? FileBytes(f.path) : DirectoryBytes(f.path);
      result.stale.push_back(std::move(entry));
      continue;
    }
    if (own) {
      ++result.kept;
      continue;
    }
    std::optional<Reason> reason;
    if (f.health == Health::Unfinished) reason = Reason::Unfinished;
    else if (f.last_used <= 0 || input.now - f.last_used >= input.stale_after) reason = Reason::Unused;
    if (!reason) {
      ++result.kept;
      continue;
    }
    result.stale.push_back({f.kind, *reason, f.path, DirectoryBytes(f.path), f.last_used});
  }
  std::sort(result.stale.begin(), result.stale.end(),
            [](const Entry& a, const Entry& b) { return a.path < b.path; });
  for (const Entry& e : result.stale) result.bytes += e.bytes;
  return result;
}

namespace {

// Removes one entry. A set or cook loses its receipt first: whatever happens after,
// every version sees it as unfinished (Prepare graphics again) and never as valid.
bool RemoveEntry(const Entry& entry, const fs::path& store) {
  // Only a direct child of the store, and only what the scan said it was.
  if (entry.path.parent_path() != store) return false;
  std::error_code ec;
  if (entry.kind == Kind::Work && RealFile(entry.path)) return fs::remove(entry.path, ec) && !ec;
  if (!RealDirectory(entry.path)) return false;
  if (entry.kind != Kind::Work) {
    const fs::path receipt = entry.path / nt::kReceiptName;  // same name in both stores
    if (RealFile(receipt) && (!fs::remove(receipt, ec) || ec)) return false;
  }
  fs::remove_all(entry.path, ec);  // never follows a link: links inside are removed as links
  return !ec && !fs::exists(fs::symlink_status(entry.path, ec));
}

}  // namespace

RemoveResult RemoveStale(const ScanInput& input, const std::function<GameCheck()>& game_check,
                         const std::function<void(const Entry&)>& before_remove) {
  RemoveResult result;
  const fs::path sets = input.data_root / nt::kStoreDirName;
  const fs::path cooks = input.data_root / pc::kStoreDirName;
  if (input.data_root.empty() || !RealDirectory(sets)) {
    result.status = RemoveStatus::Nothing;
    return result;
  }
  // Every version's Prepare graphics (translation and cook) holds this lock.
  nt::StoreLock lock;
  bool busy = false;
  std::string error;
  if (!nt::StoreLock::Acquire(sets, &lock, &busy, &error)) {
    result.status = busy ? RemoveStatus::Busy : RemoveStatus::Failed;
    return result;
  }
  if (input.prepare_needed && !input.prepare_needed()) {
    result.status = RemoveStatus::NotNeeded;
    return result;
  }
  const GameCheck game = game_check ? game_check() : GameCheck::Unknown;
  if (game == GameCheck::Running) {
    result.status = RemoveStatus::GameRunning;
    return result;
  }
  if (game != GameCheck::Clear) {
    result.status = RemoveStatus::CheckFailed;
    return result;
  }
  const ScanResult scan = ScanStale(input);
  if (scan.stale.empty()) {
    result.status = RemoveStatus::Nothing;
    return result;
  }
  // Work first: a set's <key>.partial must not be in the way of anything later.
  std::vector<Entry> order = scan.stale;
  std::stable_partition(order.begin(), order.end(),
                        [](const Entry& e) { return e.kind == Kind::Work; });
  const std::string active = nt::ReadActiveKey(sets);
  bool active_removed = false;
  for (const Entry& entry : order) {
    const std::string name = entry.path.filename().string();
    // Belt and braces: the scan never offers these.
    if ((entry.kind == Kind::Set && name == input.own_set_key) ||
        (entry.kind == Kind::Cook && name == input.own_cook_key))
      continue;
    if (before_remove) before_remove(entry);
    const fs::path store = entry.path.parent_path() == cooks ? cooks : sets;
    if (RemoveEntry(entry, store)) {
      ++result.removed;
      result.freed += entry.bytes;
      if (entry.kind == Kind::Set && name == active) active_removed = true;
    } else {
      ++result.failed;
    }
  }
  // Launchers up to 1.0.0-beta3 and the supervisor's @TRANSLATIONS@ fallback read
  // active.json: point it at this version's set rather than at nothing.
  if (active_removed && !input.own_set_key.empty() &&
      nt::CheckSetCheap(nt::SetDirectory(sets, input.own_set_key), input.own_set_key).ok()) {
    std::string why;
    (void)nt::WriteActiveAtomic(sets, input.own_set_key, &why);
  }
  result.status = result.failed == 0 ? RemoveStatus::Removed : RemoveStatus::Partial;
  return result;
}

// --- worker ------------------------------------------------------------------------

CleanupWorker::~CleanupWorker() {
  if (worker_.joinable()) worker_.join();
}

bool CleanupWorker::Start(std::function<Update()> job, bool removal) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (busy_) return false;
    busy_ = true;
    removing_ = removal;
  }
  if (worker_.joinable()) worker_.join();
  worker_ = std::thread([this, job = std::move(job)] {
    Update update = job();
    std::lock_guard<std::mutex> lock(mutex_);
    result_ = std::move(update);
    busy_ = false;
    removing_ = false;
  });
  return true;
}

bool CleanupWorker::RequestScan(ScanInput input) {
  return Start([input = std::move(input)] { return Update{false, {}, ScanStale(input)}; }, false);
}

bool CleanupWorker::RequestRemove(ScanInput input, std::function<GameCheck()> game_check) {
  return Start(
      [input = std::move(input), check = std::move(game_check)] {
        Update update;
        update.removal = true;
        update.removed = RemoveStale(input, check);
        update.scan = ScanStale(input);
        return update;
      },
      true);
}

bool CleanupWorker::busy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return busy_;
}

bool CleanupWorker::removing() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return removing_;
}

std::optional<Update> CleanupWorker::Take() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::optional<Update> out = std::move(result_);
  result_.reset();
  return out;
}

}  // namespace thps::graphics_cleanup
