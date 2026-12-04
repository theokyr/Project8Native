#pragma once

#include "setting_schema.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace thps::settings_transaction {

using Values = std::map<std::string, std::string, std::less<>>;

struct Snapshot {
  std::uint64_t revision = 0;
  Values requested;
  Values effective;
};

struct Mutation {
  std::string stable_id;
  std::string value;
};

struct Diagnostic {
  std::string stable_id;
  std::string message;
};

struct ValidationResult {
  std::vector<Diagnostic> diagnostics;

  [[nodiscard]] bool ok() const { return diagnostics.empty(); }
};

enum class CommitDisposition {
  None,
  ConcurrentChange,
  DurabilityUncertain,
};

// A durable, non-sensitive explanation of an interrupted or rejected apply.
// The persistence layer decides where and how to store these records.
struct RecoveryBreadcrumb {
  std::uint64_t baseline_revision = 0;
  std::string stage;
  std::vector<std::string> stable_ids;
  std::vector<std::string> domains;
  std::string detail;
  bool last_known_good_retained = true;
};

struct CommitResult {
  bool committed = false;
  std::uint64_t revision = 0;
  Values effective;
  std::vector<Diagnostic> diagnostics;
  std::optional<RecoveryBreadcrumb> recovery;
  CommitDisposition disposition = CommitDisposition::None;
};

enum class ApplyStatus {
  NoChanges,
  Applied,
  ValidationFailed,
  RevisionConflict,
  CommitFailed,
};

struct ApplyResult {
  ApplyStatus status = ApplyStatus::NoChanges;
  std::vector<Diagnostic> diagnostics;
  std::optional<RecoveryBreadcrumb> recovery;
  CommitDisposition disposition = CommitDisposition::None;

  [[nodiscard]] bool applied() const { return status == ApplyStatus::Applied; }
};

enum class DirtyNavigationChoice { ContinueEditing, Discard, Apply };
enum class NavigationStatus { Navigate, Stay, ApplyFailed };

struct NavigationResult {
  NavigationStatus status = NavigationStatus::Navigate;
  ApplyResult apply;
};

struct SettingState {
  std::optional<std::string> baseline;
  std::optional<std::string> requested;
  std::optional<std::string> pending;
  std::optional<std::string> preview_applied;
  std::optional<std::string> effective;
  bool dirty = false;
};

using Validator = std::function<ValidationResult(const Values &)>;
using Committer = std::function<CommitResult(std::uint64_t expected_revision,
                                             const Values &requested)>;
using PreviewRestorer =
    std::function<ValidationResult(const Values &page_entry_effective,
                                   std::span<const std::string> stable_ids)>;

// Platform-neutral optimistic transaction over a profile settings snapshot.
// Page navigation never mutates it; callers explicitly choose Apply, Discard,
// or ContinueEditing when leaving a dirty page.
class Draft {
public:
  explicit Draft(Snapshot snapshot,
                 std::span<const setting_schema::SettingDefinition> schema = {});

  [[nodiscard]] std::uint64_t baseline_revision() const;
  [[nodiscard]] Snapshot snapshot() const;
  [[nodiscard]] bool dirty() const;
  [[nodiscard]] std::vector<std::string> dirty_ids() const;
  [[nodiscard]] SettingState state(std::string_view stable_id) const;
  [[nodiscard]] Values prospective_requested() const;
  [[nodiscard]] std::optional<setting_schema::Lifecycle>
  required_lifecycle() const;

  // Single edits and composite presets share the same all-or-nothing path.
  // Validation sees the complete prospective requested map. On failure no
  // member of the edit is installed in pending state.
  ValidationResult edit(std::span<const Mutation> mutations,
                        const Validator &prevalidate);
  ValidationResult edit(Mutation mutation, const Validator &prevalidate);
  // Removes one requested key from the prospective map without disturbing
  // edits to other settings. This represents sparse "use game default" state.
  ValidationResult unset(std::string stable_id,
                         const Validator &prevalidate);

  // Records a successfully applied live preview. It remains distinct from the
  // authoritative effective state until Apply commits it.
  void mark_preview_applied(std::string stable_id, std::string value);
  ValidationResult discard(const PreviewRestorer &restore_preview = {});
  void update_effective(Values effective);

  ApplyResult apply(std::uint64_t current_revision,
                    const Validator &prevalidate, const Committer &commit);
  NavigationResult resolve_navigation(DirtyNavigationChoice choice,
                                      std::uint64_t current_revision,
                                      const Validator &prevalidate,
                                      const Committer &commit,
                                      const PreviewRestorer &restore_preview = {});

  [[nodiscard]] const std::optional<RecoveryBreadcrumb> &last_recovery() const;

private:
  Snapshot baseline_;
  Values requested_;
  Values pending_;
  std::set<std::string, std::less<>> pending_unsets_;
  Values preview_applied_;
  Values effective_;
  std::map<std::string, setting_schema::Lifecycle, std::less<>> lifecycles_;
  std::map<std::string, setting_schema::Domain, std::less<>> domains_;
  std::optional<RecoveryBreadcrumb> last_recovery_;

  [[nodiscard]] RecoveryBreadcrumb
  make_recovery(std::string stage, const std::vector<std::string> &ids,
                std::string detail) const;
};

} // namespace thps::settings_transaction
