// The launcher's first-launch step for the native renderer: "Prepare graphics
// for this device" (first-launch translation plan, milestone M5).
//
// This is the native counterpart of ShaderPreparationSession and keeps its
// rules:
//   * explicit consent: nothing runs until BeginReview() has put the session in
//     Review and Confirm() is called from the visible affirmative action. There
//     is no way to reach Running any other way (no --play, no auto-start);
//   * a NEW work directory every run (<key>.partial), never reused, removed on
//     any failure; the published set appears only by an atomic rename;
//   * compare-and-swap publication of active.json under an exclusive store lock;
//   * every launch reopens and checks the set (receipt + file count), it never
//     trusts a remembered success.
// What differs: the work is the C++ tool thps_p8_translate (no Python), run
// through the platform's owned-process runner, and the output is the per-user
// set the native renderer reads (native_translation_dir).
//
// Everything here is UI-free and SDL-free; the worker thread never touches
// RmlUi. The UI polls Snapshot() once per frame.

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "native_pipeline_cook.h"
#include "native_translation_set.h"
#include "platform.h"

namespace thps {

struct NativeTranslationConfig {
  std::filesystem::path store;      // <user data root>/native-translations
  std::filesystem::path game_data;  // the extracted DATA directory (read only)
  std::filesystem::path recipe;     // native-pair-recipe-v1.tsv
  std::filesystem::path translator; // thps_p8_translate
  std::string sdk_identity;         // build-id.json sdk_rev (part of the key)
  // Injected for tests; null = platform::FreeSpaceBytes. 0 means "unknown".
  std::function<std::uint64_t(const std::filesystem::path&)> free_space;
  // Fault injection for tests: called at "before_rename" and "before_publish"
  // with the store lock held.
  std::function<void(std::string_view)> hook;
  // Translator worker threads (--workers). 0 leaves the tool's own default (min(4, cores)).
  // The launcher sets min(cores, 8): the Steam Deck measured 5.7 s at 4 and 4.4 s at 8.
  int workers = 0;
  int tool_nice = 10;  // keeps the launcher's frame loop responsive
  // Shader cooking (native_pipeline_cook.h): after the
  // set is ready the step also cooks this device's pipelines, and the set is
  // "Ready" only once they are. Empty paths (tests, a stage without the recipe)
  // leave the step translation-only.
  pipeline_cook::CookInstall cook;
  std::filesystem::path pipelines_store;  // <user data root>/native-pipelines
};

// --- evaluation (read only, cheap) -------------------------------------------------

enum class TranslationStatus : std::uint8_t {
  Ready = 0,    // the active set is the expected one and passes the cheap check
  Needed,       // nothing prepared yet for this install
  Stale,        // a set exists, for different inputs (recipe, tool, disc or SDK changed)
  Damaged,      // the expected set is selected but fails its check (receipt/count)
  Unavailable,  // the install cannot prepare: recipe, tool or game data missing
};

enum class UnavailableReason : std::uint8_t { None = 0, NoRecipe, NoTranslator, NoGameData };

struct TranslationEvaluation {
  TranslationStatus status = TranslationStatus::Unavailable;
  UnavailableReason reason = UnavailableReason::NoRecipe;
  native_translation::SetKeyInputs inputs;
  std::string key;         // the expected set key ("" when Unavailable)
  std::string active_key;  // what active.json selects ("" when none)
  std::filesystem::path set_dir;  // the expected set's directory
  std::string detail;      // short diagnostic for logs
  // The pipeline cook for that set on this device (state NotRequired when the
  // install has no recipe). A set that is ready but not cooked reports Needed
  // (or Stale after a driver / device / build change), so Play waits for it.
  pipeline_cook::CookEvaluation cook;
  // The translated set itself checks out (status may still be Needed / Stale for
  // the cook): the launch arguments name it, and the supervisor gates the cook.
  bool set_ready = false;
};

// Hashes the recipe, translator and MaterialLibrary.bin.xen (about 5 MB), so it
// costs tens of milliseconds; callers cache it and re-run it after a change.
[[nodiscard]] TranslationEvaluation EvaluateTranslation(const NativeTranslationConfig& config);

// Bytes the step needs free before it starts: the recipe's rows at the
// undeduplicated size (~94 KB a pair measured; the deduplicated set is ~130 MB
// but the tool may not link on every filesystem) plus a fixed margin.
[[nodiscard]] std::uint64_t EstimateRequiredBytes(const std::filesystem::path& recipe);
inline constexpr std::uint64_t kBytesPerRecipeRow = 100 * 1000;
inline constexpr std::uint64_t kSpaceMarginBytes = 64ull * 1024 * 1024;

// Bytes the pipeline cook needs free in the pipelines store: the pipeline
// recipe's rows at 48 KB (a Steam Deck cook of 815 rows wrote 27.5 MB: the
// prewarm file 23.1 MB, the VkPipelineCache 4.3 MB) plus a margin for the
// driver's own shader cache. 0 when the install has no cook step.
[[nodiscard]] std::uint64_t EstimateCookBytes(const pipeline_cook::CookInstall& cook);
inline constexpr std::uint64_t kBytesPerPipelineRow = 48 * 1000;
inline constexpr std::uint64_t kCookMarginBytes = 32ull * 1024 * 1024;
// What "Prepare graphics" may write in all: the translated set and the cook.
[[nodiscard]] std::uint64_t EstimatePrepareBytes(const NativeTranslationConfig& config);

// Sets in the store other than `keep_key` (the active one): the old keys left
// after an update. They are never removed by the step itself (no silent delete);
// a "free space" action may remove them with RemoveStaleSets.
[[nodiscard]] std::vector<std::string> ListStaleSets(const std::filesystem::path& store,
                                                     std::string_view keep_key);
// Removes every directory ListStaleSets names, plus unpublished *.partial work
// directories. Returns the number removed. Takes the store lock; does nothing
// (returns 0) while a preparation is running.
std::size_t RemoveStaleSets(const std::filesystem::path& store, std::string_view keep_key);

// The first M5 build kept the set inside each profile; the set is per device now.
// Moves a profile-local store to the shared location when the shared one is
// absent or empty and the old one has a selector. Never merges, never deletes
// anything else. True when it moved.
bool AdoptLegacyTranslationStore(const std::filesystem::path& legacy_store,
                                 const std::filesystem::path& shared_store);

// --- the tool's protocol ----------------------------------------------------------

struct ToolLine {
  enum class Kind : std::uint8_t { None, Phase, Progress, ResultOk, ResultError, ResultCancelled, Unavailable };
  Kind kind = Kind::None;
  std::string phase;  // Phase: read | generate | translate
  std::uint64_t done = 0, total = 0;                      // Progress
  std::uint64_t pairs = 0, files = 0, bytes = 0, unavailable = 0;  // ResultOk
  std::string manifest_sha256;                            // ResultOk
  int error_code = 0;                                     // ResultError
};
// Unknown lines (the tool's diagnostics go to stderr, but be liberal) yield None.
[[nodiscard]] ToolLine ParseToolLine(std::string_view line);

// ETA from the translate phase's own rate. Pure: the caller supplies the clock.
class ProgressEstimator {
 public:
  void Reset();
  void Update(std::int64_t now_ms, std::uint64_t done, std::uint64_t total);
  // -1 while there is too little signal (under 3% done or under 1.5 s elapsed).
  [[nodiscard]] std::int64_t EtaSeconds() const;

 private:
  std::int64_t started_ms_ = -1;
  std::int64_t last_ms_ = 0;
  std::uint64_t done_ = 0, total_ = 0;
};

// --- the session ------------------------------------------------------------------

enum class PrepareState : std::uint8_t { Idle = 0, Review, Running, Succeeded, Failed, Cancelled };

enum class PrepareFailure : std::uint8_t {
  None = 0,
  NoSpace,          // not enough free disk
  Busy,             // another preparation holds the store
  Unavailable,      // recipe / tool / game data missing
  ToolMissing,      // the tool did not start
  BadInput,         // tool exit 2: the game data or recipe was not usable
  Refused,          // tool exit 3: the translator refused a pair
  WriteError,       // tool exit 4 (or our own write failed): disk full / permissions
  ToolFailed,       // any other exit, a signal, or no result line
  PublishConflict,  // active.json changed under us
  Internal,         // the finished set failed its own check
  CookFailed,       // the pipeline cook did not finish (no device, a driver error, a write error)
};

struct PrepareSnapshot {
  PrepareState state = PrepareState::Idle;
  PrepareFailure failure = PrepareFailure::None;
  std::string phase;  // check | read | generate | translate | finish | cook
  std::uint64_t done = 0, total = 0;  // translate phase, then the cook phase's pipelines
  double fraction = 0.0;              // overall, 0..1, monotonic
  std::int64_t eta_seconds = -1;
  std::uint64_t pairs = 0, unavailable = 0;
  std::uint64_t needed_bytes = 0, free_bytes = 0;  // NoSpace
  // NoSpace / WriteError: the folder that ran out of room or could not be written.
  std::filesystem::path space_folder;
  int tool_exit = -2;                              // -2 never ran, -1 no exit code
  bool adopted = false;  // the expected set already existed; only active.json was written
  std::string key;
  bool cook_planned = false;     // this run also cooks pipelines (the progress bar splits)
  std::uint64_t cooked = 0, cook_failed = 0, cook_unresolved = 0;  // the cook's result
};

// player-facing catalog key for a failure ("launcher.prepare.fail.<kind>.body")
[[nodiscard]] const char* PrepareFailureName(PrepareFailure failure) noexcept;
// Maps the tool's documented exit codes (README) to a failure. 0 is not a failure.
[[nodiscard]] PrepareFailure FailureForToolExit(int exit_code) noexcept;

class NativeTranslationSession {
 public:
  explicit NativeTranslationSession(NativeTranslationConfig config);
  ~NativeTranslationSession();
  NativeTranslationSession(const NativeTranslationSession&) = delete;
  NativeTranslationSession& operator=(const NativeTranslationSession&) = delete;

  // Re-reads the world (hashes, active.json, the set's receipt). UI thread.
  const TranslationEvaluation& Evaluate();
  const TranslationEvaluation& evaluation() const { return evaluation_; }

  // Idle/Failed/Cancelled/Succeeded -> Review. False while Running.
  bool BeginReview();
  // Review -> Running, starts the worker. The ONLY way to run: call it from the
  // visible affirmative confirmation, never from a startup flag.
  bool Confirm();
  // Review -> Idle. Running: asks the tool to stop (SIGTERM; it removes what it
  // created and exits 5); the state becomes Cancelled when the worker returns.
  void Cancel();
  // Succeeded/Failed/Cancelled -> Idle once the UI has shown the outcome.
  void Acknowledge();

  [[nodiscard]] PrepareSnapshot Snapshot() const;
  [[nodiscard]] bool running() const;
  [[nodiscard]] const NativeTranslationConfig& config() const { return config_; }

  // Blocks until the worker (if any) has finished. For tests and teardown.
  void Join();

 private:
  void Work();
  // The cook phase for the published set `set_key`: false when it failed or was
  // cancelled (the snapshot says which). Called with the store lock held.
  bool Cook(const std::string& set_key);
  // Ends the run as Failed. A failure that may come from a full disk (a write
  // error, a tool that stopped, a cook that failed) is reported as NoSpace when
  // `folder` now has less free than `need`, so a full disk is never called a
  // tool failure; WriteError and NoSpace name the folder.
  void FailWithSpaceCheck(PrepareFailure failure, const std::filesystem::path& folder,
                          std::uint64_t need);
  [[nodiscard]] std::uint64_t FreeBytes(const std::filesystem::path& folder) const;
  void SetSnapshot(const std::function<void(PrepareSnapshot&)>& edit);

  NativeTranslationConfig config_;
  TranslationEvaluation evaluation_;
  mutable std::mutex mutex_;
  PrepareSnapshot snapshot_;
  std::thread worker_;
  std::mutex child_mutex_;
  platform::Child* child_ = nullptr;  // owned by Work(); guarded by child_mutex_
  std::atomic<bool> cancel_{false};
};

}  // namespace thps

namespace thps {

// True when `<program_root>/launch.args` names --native_translation_dir: the
// stage is a native product build whose launch contract needs the per-user set.
// A dev stage that does not name it is outside the step entirely.
[[nodiscard]] bool LaunchArgsNameTranslationDir(const std::filesystem::path& program_root);

}  // namespace thps
