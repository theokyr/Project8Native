// "Old graphics files" (Help > Where are my files?): finds the prepared graphics
// sets and cooked pipelines no version uses any more, and removes them on the
// player's press.
//
// Players may keep several versions side by side (AppImages and the installed
// copy), all sharing one data root. Each version keeps its own set
// (native-translations/<set-key>, ~150 MB) and its own cook per device
// (native-pipelines/<cook-key>, ~26 MB), and nothing else ever removes them.
//
// What is stale (ScanStale):
//   * never this version's own set or cook (when its cook key is unknown - the set
//     is not ready, or no device - no cook made from its set either: a repaired set
//     has the same key and reuses it);
//   * a <key>.partial work directory or <key>.manifest.tmp file (a preparation
//     that failed or was cancelled) - only ever seen here with no preparation
//     running, because removal re-scans under the store lock;
//   * a set or cook directory without its receipt.json, or a set whose receipt
//     says it has more files than it holds (unfinished or damaged);
//   * a set or cook no version has used for kStaleAfter. "Used" is the newest of:
//       - .last-used inside it: touched by this version (and later ones) at every
//         Play and every printed launch argv (thps-p8-run game);
//       - receipt.json's mtime (prepared or cooked);
//       - the directory's own mtime (the in-game miss path adds a pair to a set);
//       - for a cook: mtime and, where the OS has it, atime of its two .bin files.
//         The game opens both at every start and rewrites the Vulkan cache when a
//         session adds pipelines. Shipped versions (up to 1.0.0-beta3) write
//         no marker, so this is their evidence; with relatime (the Linux and
//         SteamOS default) a read refreshes atime at most once a day, which is
//         plenty against kStaleAfter;
//       - for a set: the newest use of any cook made from it.
//   A receipt that exists but does not parse may be a later version's format: it
//   is never "unfinished", only judged by its age.
//
// The launcher offers removal only while this version still needs Prepare graphics
// (it is about to write ~180 MB); the gate (ScanInput::prepare_needed) is asked
// again under the lock.
//
// Removal (RemoveStale) holds native-translations/.lock (the lock every version's
// Prepare graphics holds, cook included), refuses while a game runs, re-scans
// under the lock, touches only those entry kinds directly inside the two stores,
// never follows a link (a linked store or entry is skipped), and deletes a
// receipt first so an interrupted removal leaves an "unfinished" entry that the
// next scan offers again.
//
// UI-free and SDL-free. CleanupWorker runs both on a worker thread.

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace thps::graphics_cleanup {

inline constexpr const char* kLastUsedName = ".last-used";
inline constexpr std::chrono::seconds kStaleAfter{30 * 24 * 60 * 60};
inline constexpr int kStaleAfterDays = 30;

enum class Kind : std::uint8_t { Set = 0, Cook, Work };
enum class Reason : std::uint8_t { Unused = 0, Unfinished };

struct Entry {
  Kind kind = Kind::Set;
  Reason reason = Reason::Unused;
  std::filesystem::path path;   // <store>/<name>
  std::uint64_t bytes = 0;
  std::int64_t last_used = 0;   // seconds since the epoch; 0 for Work
};

struct ScanInput {
  std::filesystem::path data_root;  // the shared user data root (both stores under it)
  std::string own_set_key;          // this version's set ("" when it cannot tell)
  std::string own_cook_key;         // this version's cook on this device ("" when none)
  std::int64_t now = 0;             // seconds since the epoch
  std::int64_t stale_after = kStaleAfter.count();
  // RemoveStale only: asked under the lock; false refuses (NotNeeded). Empty: no gate.
  std::function<bool()> prepare_needed;
};

struct ScanResult {
  std::vector<Entry> stale;
  std::uint64_t bytes = 0;  // sum of stale[].bytes
  std::size_t kept = 0;     // sets and cooks left alone
};

[[nodiscard]] ScanResult ScanStale(const ScanInput& input);

// Newest use of one set or cook directory, as ScanStale sees it (0 when nothing
// can be read). Exposed for tests.
[[nodiscard]] std::int64_t LastUsed(const std::filesystem::path& dir, Kind kind);

// Creates or refreshes <dir>/.last-used. Does nothing when `dir` is not a real
// directory. Best effort: a read-only data root is not an error.
void TouchLastUsed(const std::filesystem::path& dir);

enum class GameCheck : std::uint8_t { Clear = 0, Running, Unknown };

enum class RemoveStatus : std::uint8_t {
  Removed = 0,   // everything offered is gone
  Partial,       // some entries could not be removed (failed > 0)
  Nothing,       // the re-scan under the lock found nothing to remove
  GameRunning,   // a game runs: nothing removed
  CheckFailed,   // could not tell whether a game runs: nothing removed
  Busy,          // a preparation holds the store lock: nothing removed
  Failed,        // the store lock could not be taken for another reason
  NotNeeded,     // this version no longer needs Prepare graphics: nothing removed
};

struct RemoveResult {
  RemoveStatus status = RemoveStatus::Nothing;
  std::size_t removed = 0;
  std::size_t failed = 0;
  std::uint64_t freed = 0;
};

// Takes the lock, asks `game_check` (after the lock: a game that starts later
// waits for its launcher, which waits for nothing here but cannot prepare while
// the lock is held), re-scans and removes. `before_remove` is a test seam called
// for each entry just before it is removed (may be null).
[[nodiscard]] RemoveResult RemoveStale(
    const ScanInput& input, const std::function<GameCheck()>& game_check,
    const std::function<void(const Entry&)>& before_remove = {});

// --- worker ------------------------------------------------------------------------

struct Update {
  bool removal = false;  // the result of a RequestRemove (else a scan)
  RemoveResult removed;  // valid when `removal`
  ScanResult scan;       // always: what is stale now (a removal re-scans after)
};

class CleanupWorker final {
 public:
  CleanupWorker() = default;
  ~CleanupWorker();
  CleanupWorker(const CleanupWorker&) = delete;
  CleanupWorker& operator=(const CleanupWorker&) = delete;

  // UI thread. False when a job is already running (nothing queued).
  bool RequestScan(ScanInput input);
  bool RequestRemove(ScanInput input, std::function<GameCheck()> game_check);
  [[nodiscard]] bool busy() const;
  [[nodiscard]] bool removing() const;
  // UI thread, once per frame.
  [[nodiscard]] std::optional<Update> Take();

 private:
  bool Start(std::function<Update()> job, bool removal);

  mutable std::mutex mutex_;
  std::thread worker_;
  bool busy_ = false;
  bool removing_ = false;
  std::optional<Update> result_;
};

}  // namespace thps::graphics_cleanup
