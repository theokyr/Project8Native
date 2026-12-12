#pragma once

#include "settings_transaction.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace thps {

// Frozen. Every launcher shipped (1.0.0-beta .. 1.0.0-beta3) moves a file with a higher
// schema_version aside as "newer" and runs on defaults, so a bump would wipe the settings of a
// player who keeps an older version beside a newer one. Grow the store additively instead (see
// the forward rule in settings_store.cpp); a format that cannot be additive needs a new file name.
inline constexpr std::uint32_t kSettingsStoreSchemaVersion = 2;

enum class SettingsLoadStatus {
  Missing,
  Valid,
  InvalidOrCorrupt,
  NewerVersion,
  IoError,
};

struct SettingsDiagnostic {
  std::string key;
  std::size_t line = 0;
  std::string message;
};

// Retains the source document so SaveSettingsStore can rewrite the values this
// build owns without discarding comments or keys/sections owned by a newer
// component. Callers should retain this only for a Valid result.
struct SettingsStoreDocument {
  settings_transaction::Values values;
  std::uint32_t schema_version = kSettingsStoreSchemaVersion;
  std::string source_text;
};

struct SettingsLoadResult {
  SettingsLoadStatus status = SettingsLoadStatus::Missing;
  SettingsStoreDocument document;
  std::vector<SettingsDiagnostic> diagnostics;
  // Settings this build knows whose value it does not (a newer version wrote a value it added).
  // Not an error: this build uses its default for them and keeps the line in the file, so the
  // version that wrote it still finds it. Only a player's own change to that setting replaces it.
  std::vector<SettingsDiagnostic> ignored;
  // Invalid and newer documents are moved aside before this result is
  // returned. An empty path means quarantine itself failed; the original was
  // left in place and the failure is present in diagnostics.
  std::filesystem::path quarantine_path;
  // True only after the move and its containing-directory durability boundary
  // both succeed. A nonempty path with false means the bytes are visible at
  // that path but crash durability was not proven; callers must not treat it
  // as permission to continue with defaults.
  bool quarantine_complete = false;
};

// A save may fail because its optimistic on-disk basis is no longer current.
// Keep these distinct from ordinary I/O/validation failures so callers can
// retain the user's draft and offer conflict recovery without parsing prose.
enum class SettingsWriteDisposition {
  None,
  BasisChanged,
  BasisDisappeared,
  BasisRecheckMismatch,
};

struct SettingsWriteResult {
  bool ok = false;
  std::string error;
  std::filesystem::path backup_path;
  bool replaced = false;
  bool durability_uncertain = false;
  std::string written_text;
  SettingsWriteDisposition disposition = SettingsWriteDisposition::None;
};

// Loads and validates the complete small TOML subset used by the launcher.
// Invalid/corrupt and unsupported-newer documents are moved to a unique
// same-directory quarantine name without overwriting an earlier recovery.
SettingsLoadResult LoadSettingsStore(const std::filesystem::path& file);

// Writes schema v2 atomically. If basis is a previously Valid load, unknown
// text is preserved. A valid existing file is copied to <file>.bak before the
// replacement, also through a flushed same-directory temporary.
SettingsWriteResult SaveSettingsStore(
    const std::filesystem::path& file,
    const settings_transaction::Values& values,
    const SettingsStoreDocument* basis = nullptr);

// Exact rollback primitive: restores source_text rather than rendering it.
SettingsWriteResult RestoreSettingsStoreBasis(
    const std::filesystem::path& file, const SettingsStoreDocument& basis);

// Inspects <file>.bak under the same advisory lock as the primary settings
// file. Invalid backup bytes are reported but never quarantined or rewritten.
SettingsLoadResult InspectPreviousSettingsStore(
    const std::filesystem::path& file);

// Restores a valid, non-symlink <file>.bak only while the primary file is still
// missing. The backup is revalidated under the normal settings lock, copied
// byte-for-byte through the atomic writer, and read back before success.
SettingsWriteResult RestorePreviousSettingsStore(
    const std::filesystem::path& file);

// Removes the sparse settings file. A missing file is already reset. Failures
// are returned rather than silently treated as success.
SettingsWriteResult ResetSettingsStore(const std::filesystem::path& file);

struct SettingsTransactionHooks {
  // Test seam called only after a real nonblocking POSIX lock attempt proves
  // another transaction holds the lock, immediately before the blocking retry.
  std::function<void()> after_blocked_lock_attempt;
  std::function<std::error_code(const std::filesystem::path&,
                                std::filesystem::file_status*)> inspect_leaf;
  std::function<void()> after_basis_compare;
  std::function<void(SettingsLoadResult&)> after_readback;
  std::function<void()> before_rollback_compare;
  std::function<bool()> fail_directory_flush_after_replace;
  std::function<bool()> fail_directory_flush_after_quarantine;
};

// One same-path cross-process advisory lock for the complete commit/readback/
// rollback transaction. Readback never quarantines while this lock is held.
class SettingsStoreTransaction final {
 public:
  explicit SettingsStoreTransaction(std::filesystem::path file,
                                    SettingsTransactionHooks hooks = {});
  ~SettingsStoreTransaction();
  SettingsStoreTransaction(const SettingsStoreTransaction&) = delete;
  SettingsStoreTransaction& operator=(const SettingsStoreTransaction&) = delete;

  bool locked() const;
  const std::string& error() const;
  SettingsWriteResult Save(const settings_transaction::Values& values,
                           const SettingsStoreDocument* basis);
  SettingsLoadResult Load() const;
  SettingsLoadResult ReadBack() const;
  SettingsLoadResult LoadPrevious() const;
  SettingsWriteResult RestoreBasis(const SettingsStoreDocument& basis,
                                   std::string_view expected_current);
  SettingsWriteResult RestorePrevious();
  SettingsWriteResult RestoreMissing(std::string_view expected_current);
  SettingsWriteResult Reset();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace thps
