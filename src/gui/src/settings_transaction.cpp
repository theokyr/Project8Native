#include "settings_transaction.h"

#include <algorithm>
#include <utility>

namespace thps::settings_transaction {
namespace {

std::optional<std::string> Lookup(const Values &values, std::string_view key) {
  const auto found = values.find(key);
  if (found == values.end())
    return std::nullopt;
  return found->second;
}

int LifecycleRank(setting_schema::Lifecycle lifecycle) {
  using setting_schema::Lifecycle;
  switch (lifecycle) {
  case Lifecycle::HotApply:
    return 0;
  case Lifecycle::Previewable:
    return 1;
  case Lifecycle::RendererReinit:
    return 2;
  case Lifecycle::TitleReload:
    return 3;
  case Lifecycle::ProcessRestart:
    return 4;
  }
  return 0;
}

} // namespace

Draft::Draft(Snapshot snapshot,
             std::span<const setting_schema::SettingDefinition> schema)
    : baseline_(std::move(snapshot)), requested_(baseline_.requested),
      effective_(baseline_.effective) {
  for (const auto &definition : schema)
    lifecycles_.insert_or_assign(std::string(definition.stable_id),
                                 definition.lifecycle);
  for (const auto &definition : schema)
    domains_.insert_or_assign(std::string(definition.stable_id),
                              definition.domain);
}

std::uint64_t Draft::baseline_revision() const { return baseline_.revision; }

Snapshot Draft::snapshot() const {
  return {baseline_.revision, requested_, effective_};
}

bool Draft::dirty() const {
  return !pending_.empty() || !pending_unsets_.empty() ||
         !preview_applied_.empty();
}

std::vector<std::string> Draft::dirty_ids() const {
  std::vector<std::string> result;
  result.reserve(pending_.size());
  for (const auto &[id, unused] : pending_) {
    (void)unused;
    result.push_back(id);
  }
  result.insert(result.end(), pending_unsets_.begin(), pending_unsets_.end());
  for (const auto &[id, unused] : preview_applied_) {
    (void)unused;
    if (std::find(result.begin(), result.end(), id) == result.end())
      result.push_back(id);
  }
  std::sort(result.begin(), result.end());
  return result;
}

SettingState Draft::state(std::string_view stable_id) const {
  const auto pending = Lookup(pending_, stable_id);
  const bool pending_unset = pending_unsets_.contains(stable_id);
  return {Lookup(baseline_.requested, stable_id), Lookup(requested_, stable_id),
          pending, Lookup(preview_applied_, stable_id),
          Lookup(effective_, stable_id),
          pending.has_value() || pending_unset ||
              Lookup(preview_applied_, stable_id).has_value()};
}

Values Draft::prospective_requested() const {
  Values result = requested_;
  for (const auto &[id, value] : pending_)
    result.insert_or_assign(id, value);
  for (const auto &id : pending_unsets_)
    result.erase(id);
  return result;
}

std::optional<setting_schema::Lifecycle> Draft::required_lifecycle() const {
  std::optional<setting_schema::Lifecycle> result;
  for (const auto &id : dirty_ids()) {
    const auto found = lifecycles_.find(id);
    const auto lifecycle = found == lifecycles_.end()
                               ? setting_schema::Lifecycle::ProcessRestart
                               : found->second;
    if (!result || LifecycleRank(lifecycle) > LifecycleRank(*result))
      result = lifecycle;
  }
  return result;
}

ValidationResult Draft::edit(std::span<const Mutation> mutations,
                             const Validator &prevalidate) {
  Values candidate_pending = pending_;
  auto candidate_unsets = pending_unsets_;
  for (const auto &mutation : mutations) {
    candidate_unsets.erase(mutation.stable_id);
    const auto requested = Lookup(requested_, mutation.stable_id);
    if (requested && *requested == mutation.value)
      candidate_pending.erase(mutation.stable_id);
    else
      candidate_pending.insert_or_assign(mutation.stable_id, mutation.value);
  }

  Values candidate = requested_;
  for (const auto &[id, value] : candidate_pending)
    candidate.insert_or_assign(id, value);
  for (const auto &id : candidate_unsets)
    candidate.erase(id);
  auto validation = prevalidate ? prevalidate(candidate) : ValidationResult{};
  if (validation.ok()) {
    pending_ = std::move(candidate_pending);
    pending_unsets_ = std::move(candidate_unsets);
  }
  return validation;
}

ValidationResult Draft::edit(Mutation mutation, const Validator &prevalidate) {
  return edit(std::span<const Mutation>(&mutation, 1), prevalidate);
}

ValidationResult Draft::unset(std::string stable_id,
                              const Validator &prevalidate) {
  Values candidate_pending = pending_;
  auto candidate_unsets = pending_unsets_;
  candidate_pending.erase(stable_id);
  if (requested_.contains(stable_id))
    candidate_unsets.insert(stable_id);
  else
    candidate_unsets.erase(stable_id);

  Values candidate = requested_;
  for (const auto &[id, value] : candidate_pending)
    candidate.insert_or_assign(id, value);
  for (const auto &id : candidate_unsets)
    candidate.erase(id);
  auto validation = prevalidate ? prevalidate(candidate) : ValidationResult{};
  if (validation.ok()) {
    pending_ = std::move(candidate_pending);
    pending_unsets_ = std::move(candidate_unsets);
  }
  return validation;
}

void Draft::mark_preview_applied(std::string stable_id, std::string value) {
  const auto baseline = Lookup(baseline_.effective, stable_id);
  if (baseline && *baseline == value)
    preview_applied_.erase(stable_id);
  else
    preview_applied_.insert_or_assign(std::move(stable_id), std::move(value));
}

ValidationResult Draft::discard(const PreviewRestorer &restore_preview) {
  if (!preview_applied_.empty()) {
    std::vector<std::string> ids;
    ids.reserve(preview_applied_.size());
    for (const auto &[id, unused] : preview_applied_) {
      (void)unused;
      ids.push_back(id);
    }
    ValidationResult restored;
    if (restore_preview)
      restored = restore_preview(baseline_.effective, ids);
    else
      restored.diagnostics.push_back(
          {"", "preview restore callback is required"});
    if (!restored.ok()) {
      last_recovery_ = make_recovery(
          "preview-restore", ids,
          "preview restore failed; draft remains recoverable");
      return restored;
    }
  }
  pending_.clear();
  pending_unsets_.clear();
  preview_applied_.clear();
  last_recovery_.reset();
  return {};
}

void Draft::update_effective(Values effective) {
  effective_ = std::move(effective);
}

ApplyResult Draft::apply(std::uint64_t current_revision,
                         const Validator &prevalidate,
                         const Committer &commit) {
  if (!dirty())
    return {};

  const auto ids = dirty_ids();
  if (current_revision != baseline_.revision) {
    auto recovery = make_recovery("revision-conflict", ids,
                                  "settings changed after this draft opened");
    last_recovery_ = recovery;
    return {ApplyStatus::RevisionConflict,
            {{"", "expected revision " +
                       std::to_string(baseline_.revision) + " but found " +
                       std::to_string(current_revision)}},
            std::move(recovery)};
  }

  const Values candidate = prospective_requested();
  auto validation = prevalidate ? prevalidate(candidate) : ValidationResult{};
  if (!validation.ok()) {
    auto recovery = make_recovery("prevalidation", ids,
                                  "requested settings were not committed");
    last_recovery_ = recovery;
    return {ApplyStatus::ValidationFailed, std::move(validation.diagnostics),
            std::move(recovery)};
  }

  CommitResult committed = commit(baseline_.revision, candidate);
  if (!committed.committed) {
    if (committed.disposition == CommitDisposition::DurabilityUncertain) {
      requested_ = candidate;
      effective_ = std::move(committed.effective);
      baseline_.revision = committed.revision;
      baseline_.requested = requested_;
      baseline_.effective = effective_;
      pending_.clear();
      pending_unsets_.clear();
      preview_applied_.clear();
      auto recovery = committed.recovery.value_or(make_recovery(
          "durability-uncertain", ids,
          "new settings are visible but crash durability could not be confirmed"));
      last_recovery_ = recovery;
      return {ApplyStatus::CommitFailed, std::move(committed.diagnostics),
              std::move(recovery), CommitDisposition::DurabilityUncertain};
    }
    if (committed.disposition == CommitDisposition::ConcurrentChange) {
      auto recovery = committed.recovery.value_or(make_recovery(
          "revision-conflict", ids,
          "settings changed on disk while this draft was open"));
      last_recovery_ = recovery;
      return {ApplyStatus::RevisionConflict,
              std::move(committed.diagnostics), std::move(recovery),
              CommitDisposition::ConcurrentChange};
    }
    auto recovery = committed.recovery.value_or(make_recovery(
        "commit", ids,
        "commit failed; last known-good settings were retained"));
    last_recovery_ = recovery;
    return {ApplyStatus::CommitFailed, std::move(committed.diagnostics),
            std::move(recovery)};
  }

  requested_ = candidate;
  effective_ = std::move(committed.effective);
  baseline_.revision = committed.revision;
  baseline_.requested = requested_;
  baseline_.effective = effective_;
  pending_.clear();
  pending_unsets_.clear();
  preview_applied_.clear();
  last_recovery_.reset();
  return {ApplyStatus::Applied, std::move(committed.diagnostics), std::nullopt};
}

NavigationResult Draft::resolve_navigation(DirtyNavigationChoice choice,
                                           std::uint64_t current_revision,
                                           const Validator &prevalidate,
                                           const Committer &commit,
                                           const PreviewRestorer &restore_preview) {
  if (!dirty())
    return {};
  if (choice == DirtyNavigationChoice::ContinueEditing)
    return {NavigationStatus::Stay, {}};
  if (choice == DirtyNavigationChoice::Discard) {
    const auto restored = discard(restore_preview);
    if (!restored.ok())
      return {NavigationStatus::ApplyFailed,
              {ApplyStatus::CommitFailed, restored.diagnostics,
               last_recovery_}};
    return {};
  }
  auto result = apply(current_revision, prevalidate, commit);
  return {result.applied() ? NavigationStatus::Navigate
                           : NavigationStatus::ApplyFailed,
          std::move(result)};
}

const std::optional<RecoveryBreadcrumb> &Draft::last_recovery() const {
  return last_recovery_;
}

RecoveryBreadcrumb
Draft::make_recovery(std::string stage, const std::vector<std::string> &ids,
                     std::string detail) const {
  std::vector<std::string> domains;
  for (const auto &id : ids) {
    const auto found = domains_.find(id);
    const std::string domain =
        found == domains_.end()
            ? "unknown"
            : std::string(setting_schema::ToString(found->second));
    if (std::find(domains.begin(), domains.end(), domain) == domains.end())
      domains.push_back(domain);
  }
  return {baseline_.revision, std::move(stage), ids, std::move(domains),
          std::move(detail), true};
}

} // namespace thps::settings_transaction
