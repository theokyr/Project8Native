#pragma once

#include "setting_schema.h"
#include "settings.h"
#include "settings_store.h"
#include "settings_transaction.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <vector>

namespace thps::settings_authority {

using Values = settings_transaction::Values;

// Capabilities are facts supplied by the host. The compatibility switch is
// intentionally absent from ordinary product builds: it controls the title's
// internal WAIT/vblank compatibility path, not presentation VSync.
struct Capabilities {
  bool diagnostic_build = false;
  // The stage runs the native renderer; gates native-only argv (frame pacing).
  bool native_stage = false;
};

struct LoadResult {
  bool loaded = false;
  SettingsLoadStatus store_status = SettingsLoadStatus::Missing;
  settings_transaction::Snapshot snapshot;
  std::vector<settings_transaction::Diagnostic> diagnostics;
  // Present only when startup cannot establish a usable settings baseline.
  // This preserves the store's typed failure and recovery location so a
  // player-facing caller never has to infer recovery from diagnostic prose.
  struct RecoveryIncident {
    SettingsLoadStatus status = SettingsLoadStatus::IoError;
    std::filesystem::path settings_path;
    std::filesystem::path quarantine_path;
    bool quarantine_complete = false;
    std::vector<SettingsDiagnostic> diagnostics;

    [[nodiscard]] bool quarantine_succeeded() const {
      return (status == SettingsLoadStatus::InvalidOrCorrupt ||
              status == SettingsLoadStatus::NewerVersion) &&
             quarantine_complete && !quarantine_path.empty();
    }
  };
  std::optional<RecoveryIncident> recovery;
};

struct ArgvResult {
  std::vector<std::string> argv;
  std::vector<settings_transaction::Diagnostic> diagnostics;

  [[nodiscard]] bool ok() const { return diagnostics.empty(); }
};

using Loader = std::function<SettingsLoadResult(const std::filesystem::path &)>;
using Saver = std::function<SettingsWriteResult(
    const std::filesystem::path &, const Values &,
    const SettingsStoreDocument *)>;
using Resetter =
    std::function<SettingsWriteResult(const std::filesystem::path &)>;
using Restorer = std::function<SettingsWriteResult(
    const std::filesystem::path &, const SettingsStoreDocument &)>;
using TransactionFactory = std::function<std::unique_ptr<SettingsStoreTransaction>(
    const std::filesystem::path &)>;

// The authoritative stable-ID persistence and runtime-launch boundary. It
// admits exactly the proven rows in CurrentLauncherSettings and keeps
// requested state distinct from the optional startup-effective witness.
class Authority {
public:
  explicit Authority(std::filesystem::path file,
                     Capabilities capabilities = {}, Loader loader = {},
                     Saver saver = {}, Resetter resetter = {}, Restorer restorer = {},
                     TransactionFactory transaction_factory = {},
                     std::optional<Values> startup_effective = std::nullopt);

  [[nodiscard]] const settings_transaction::Snapshot &snapshot() const;
  [[nodiscard]] const std::optional<Values> &effective() const;
  [[nodiscard]] settings_transaction::ValidationResult
  Validate(const Values &requested) const;

  // Missing is a successful sparse-default load. Any other load failure keeps
  // the prior snapshot and revision as the last-known-good state.
  LoadResult Reload();

  // A previous-file backup is only a recovery candidate when it is valid and
  // nonredirected while the primary is missing. RestorePrevious rechecks that
  // basis and reloads authority only after exact durable read-back.
  [[nodiscard]] bool HasValidPrevious() const;
  LoadResult RestorePrevious();

  // Save and read-back are one logical authority commit. The in-memory
  // revision advances only after both succeed and the read-back is identical.
  settings_transaction::CommitResult Commit(std::uint64_t expected_revision,
                                             const Values &requested);

  [[nodiscard]] ArgvResult RenderArgv(const LaunchPaths &paths,
                                      const Values &requested) const;

private:
  std::filesystem::path file_;
  Capabilities capabilities_;
  bool custom_store_ = false;
  Loader loader_;
  Saver saver_;
  Resetter resetter_;
  Restorer restorer_;
  TransactionFactory transaction_factory_;
  settings_transaction::Snapshot snapshot_;
  std::optional<SettingsStoreDocument> basis_;
  bool baseline_known_ = false;
  std::optional<Values> startup_effective_;
};

} // namespace thps::settings_authority
