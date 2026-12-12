#include "settings_authority.h"
#include "runtime_launch_settings.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace thps::settings_authority {
namespace {

using setting_schema::SettingDefinition;
using settings_transaction::Diagnostic;
using settings_transaction::ValidationResult;

const SettingDefinition *FindDefinition(std::string_view stable_id) {
  const auto found = setting_schema::LookupCurrentLauncherSetting(stable_id);
  return found && !found->matched_alias ? found->definition : nullptr;
}

Diagnostic StoreDiagnostic(const SettingsDiagnostic &diagnostic) {
  std::string message = diagnostic.message;
  if (diagnostic.line != 0)
    message += " (line " + std::to_string(diagnostic.line) + ")";
  return {diagnostic.key, std::move(message)};
}

std::vector<Diagnostic> StoreDiagnostics(const SettingsLoadResult &loaded) {
  std::vector<Diagnostic> result;
  result.reserve(loaded.diagnostics.size());
  for (const auto &diagnostic : loaded.diagnostics)
    result.push_back(StoreDiagnostic(diagnostic));
  return result;
}

settings_transaction::RecoveryBreadcrumb Recovery(
    std::uint64_t revision, std::string stage, const Values &requested,
    std::string detail, bool last_known_good_retained = true) {
  std::vector<std::string> ids;
  std::vector<std::string> domains;
  ids.reserve(requested.size());
  for (const auto &[id, unused] : requested) {
    (void)unused;
    ids.push_back(id);
    if (const auto *definition = FindDefinition(id)) {
      const std::string domain(setting_schema::ToString(definition->domain));
      if (std::find(domains.begin(), domains.end(), domain) == domains.end())
        domains.push_back(domain);
    }
  }
  return {revision, std::move(stage), std::move(ids), std::move(domains),
          std::move(detail), last_known_good_retained};
}

Values CanonicalSparse(Values values) {
  for (auto it = values.begin(); it != values.end();) {
    const auto lookup = setting_schema::LookupCurrentLauncherSetting(it->first);
    if (lookup && lookup->definition->default_value.semantics ==
                      setting_schema::DefaultSemantics::ProductDefault &&
        it->second == lookup->definition->default_value.value) {
      it = values.erase(it);
    } else {
      ++it;
    }
  }
  return values;
}

} // namespace

Authority::Authority(std::filesystem::path file, Capabilities capabilities,
                     Loader loader, Saver saver, Resetter resetter, Restorer restorer,
                     TransactionFactory transaction_factory,
                     std::optional<Values> startup_effective)
    : file_(std::move(file)), capabilities_(capabilities),
      custom_store_(static_cast<bool>(loader) || static_cast<bool>(saver) ||
                    static_cast<bool>(resetter) || static_cast<bool>(restorer)),
      loader_(loader ? std::move(loader) : Loader(LoadSettingsStore)),
      saver_(saver ? std::move(saver) : Saver(SaveSettingsStore)),
      resetter_(resetter ? std::move(resetter)
                         : Resetter(ResetSettingsStore)),
      restorer_(restorer ? std::move(restorer)
                         : Restorer(RestoreSettingsStoreBasis)),
      transaction_factory_(transaction_factory
          ? std::move(transaction_factory)
          : TransactionFactory([](const std::filesystem::path &path) {
              return std::make_unique<SettingsStoreTransaction>(path);
            })), startup_effective_(std::move(startup_effective)) {
  if (startup_effective_)
    snapshot_.effective = *startup_effective_;
}

const settings_transaction::Snapshot &Authority::snapshot() const {
  return snapshot_;
}

const std::optional<Values> &Authority::effective() const {
  return startup_effective_;
}

ValidationResult Authority::Validate(const Values &requested) const {
  ValidationResult result;
  for (const auto &[id, value] : requested) {
    const SettingDefinition *definition = FindDefinition(id);
    if (!definition) {
      result.diagnostics.push_back({id, "unknown or unproven setting ID"});
      continue;
    }
    if (definition->stable_id == "internal.compatibility_sync" &&
        !capabilities_.diagnostic_build) {
      result.diagnostics.push_back(
          {id, "internal compatibility setting requires a diagnostic build"});
      continue;
    }
    const auto normalized =
        setting_schema::NormalizeCurrentLauncherScalar(id, value);
    if (!normalized || *normalized != value)
      result.diagnostics.push_back({id, "value violates the schema validator"});
  }
  return result;
}

LoadResult Authority::Reload() {
  SettingsLoadResult loaded = loader_(file_);
  for (const SettingsDiagnostic &ignored : loaded.ignored)
    std::fprintf(stderr,
                 "thps_p8_gui: settings [%s] line %zu: %s; using the default and "
                 "keeping it in the file\n",
                 ignored.key.c_str(), ignored.line, ignored.message.c_str());
  LoadResult result;
  result.store_status = loaded.status;
  if (loaded.status != SettingsLoadStatus::Missing &&
      loaded.status != SettingsLoadStatus::Valid) {
    result.snapshot = snapshot_;
    result.diagnostics = StoreDiagnostics(loaded);
    if (result.diagnostics.empty())
      result.diagnostics.push_back({{}, "settings reload failed"});
    result.recovery = LoadResult::RecoveryIncident{
        loaded.status, file_, std::move(loaded.quarantine_path),
        loaded.quarantine_complete, std::move(loaded.diagnostics)};
    return result;
  }

  Values requested = loaded.status == SettingsLoadStatus::Valid
                         ? loaded.document.values
                         : Values{};
  if (!capabilities_.diagnostic_build)
    requested.erase("internal.compatibility_sync");
  requested = CanonicalSparse(std::move(requested));
  const ValidationResult validation = Validate(requested);
  if (!validation.ok()) {
    result.snapshot = snapshot_;
    result.diagnostics = validation.diagnostics;
    return result;
  }

  ++snapshot_.revision;
  snapshot_.requested = std::move(requested);
  snapshot_.effective = startup_effective_.value_or(Values{});
  if (loaded.status == SettingsLoadStatus::Valid)
    basis_ = std::move(loaded.document);
  else
    basis_.reset();
  baseline_known_ = true;
  result.loaded = true;
  result.snapshot = snapshot_;
  return result;
}

bool Authority::HasValidPrevious() const {
  SettingsStoreTransaction transaction(file_);
  return transaction.LoadPrevious().status == SettingsLoadStatus::Valid &&
         transaction.ReadBack().status == SettingsLoadStatus::Missing;
}

LoadResult Authority::RestorePrevious() {
  const SettingsWriteResult restored = RestorePreviousSettingsStore(file_);
  if (!restored.ok || restored.durability_uncertain) {
    LoadResult result;
    result.store_status = SettingsLoadStatus::IoError;
    result.snapshot = snapshot_;
    const std::string detail =
        !restored.error.empty()
            ? restored.error
            : (restored.durability_uncertain
                   ? "previous settings were restored but durability is uncertain"
                   : "previous settings restore failed");
    result.diagnostics.push_back({{}, detail});
    result.recovery = LoadResult::RecoveryIncident{
        SettingsLoadStatus::IoError, file_, {}, false, {{{}, 0, detail}}};
    return result;
  }
  return Reload();
}

settings_transaction::CommitResult
Authority::Commit(std::uint64_t expected_revision, const Values &requested) {
  if (!baseline_known_) {
    return {false,
            snapshot_.revision,
            {},
            {{"", "settings authority must load before commit"}},
            Recovery(snapshot_.revision, "not-loaded", requested,
                     "no last-known-good store baseline has been established",
                     false)};
  }
  if (expected_revision != snapshot_.revision) {
    return {false,
            snapshot_.revision,
            {},
            {{"", "expected revision " + std::to_string(expected_revision) +
                      " but found " + std::to_string(snapshot_.revision)}},
            Recovery(snapshot_.revision, "revision-conflict", requested,
                     "settings changed before commit")};
  }
  ValidationResult validation = Validate(requested);
  if (!validation.ok()) {
    return {false,
            snapshot_.revision,
            {},
            std::move(validation.diagnostics),
            Recovery(snapshot_.revision, "prevalidation", requested,
                     "requested settings were not saved")};
  }
  const Values canonical_requested = CanonicalSparse(requested);
  Values persisted = canonical_requested;
  // An ordinary product build cannot read or write the diagnostic row. Keep a
  // pre-existing legacy value byte-semantically stable when saving another
  // setting instead of treating invisibility as permission to erase it.
  if (!capabilities_.diagnostic_build && basis_) {
    const auto hidden = basis_->values.find("internal.compatibility_sync");
    if (hidden != basis_->values.end()) persisted[hidden->first] = hidden->second;
  }
  std::unique_ptr<SettingsStoreTransaction> transaction;
  if (!custom_store_) transaction = transaction_factory_(file_);
  const SettingsWriteResult saved = transaction
      ? transaction->Save(persisted, basis_ ? &*basis_ : nullptr)
      : saver_(file_, persisted, basis_ ? &*basis_ : nullptr);
  if (!saved.ok && !saved.replaced) {
    const bool concurrent_change =
        saved.disposition != SettingsWriteDisposition::None;
    return {false,
            snapshot_.revision,
            {},
            {{"", saved.error.empty() ? "settings save failed" : saved.error}},
            Recovery(snapshot_.revision,
                     concurrent_change ? "revision-conflict" : "save", requested,
                     concurrent_change
                         ? "settings changed on disk; draft was not persisted"
                         : "save failed; last-known-good settings retained"),
            concurrent_change
                ? settings_transaction::CommitDisposition::ConcurrentChange
                : settings_transaction::CommitDisposition::None};
  }

  SettingsLoadResult read_back =
      transaction ? transaction->ReadBack() : loader_(file_);
  Values decoded;
  bool read_back_ok = read_back.status == SettingsLoadStatus::Valid;
  if (read_back_ok) {
    decoded = read_back.document.values;
    if (!capabilities_.diagnostic_build)
      decoded.erase("internal.compatibility_sync");
    read_back_ok = decoded == canonical_requested;
  }
  if (read_back_ok && saved.durability_uncertain) {
    ++snapshot_.revision;
    snapshot_.requested = canonical_requested;
    snapshot_.effective = startup_effective_.value_or(Values{});
    basis_ = std::move(read_back.document);
    return {false,
            snapshot_.revision,
            snapshot_.effective,
            {{"", "settings were replaced and read back, but directory durability is uncertain"}},
            Recovery(snapshot_.revision, "durability-uncertain", canonical_requested,
                     "new settings are visible but crash durability could not be confirmed",
                     false),
            settings_transaction::CommitDisposition::DurabilityUncertain};
  }
  if (!read_back_ok) {
    auto diagnostics = StoreDiagnostics(read_back);
    const bool mismatch = read_back.status == SettingsLoadStatus::Valid;
    if (diagnostics.empty())
      diagnostics.push_back(
          {{}, mismatch
                   ? "saved settings read-back did not match the request"
                   : "saved settings could not be reloaded"});

    const SettingsWriteResult rollback = transaction
        ? (basis_ ? transaction->RestoreBasis(*basis_, saved.written_text)
                  : transaction->RestoreMissing(saved.written_text))
        : (basis_ ? restorer_(file_, *basis_) : resetter_(file_));
    const bool retained = rollback.ok;
    if (!retained)
      diagnostics.push_back(
          {{}, "rollback failed: " +
                   (rollback.error.empty() ? std::string("unknown error")
                                           : rollback.error)});
    const std::string stage = mismatch ? "read-back-mismatch" : "reload";
    const std::string detail = retained
                                   ? (basis_ ? "read-back failed; prior settings were restored"
                                             : "read-back failed; prior missing state was restored")
                                   : "read-back failed and rollback failed; persisted state may differ from last-known-good";
    return {false, snapshot_.revision, {}, std::move(diagnostics),
            Recovery(snapshot_.revision, stage, requested, detail, retained)};
  }

  ++snapshot_.revision;
  snapshot_.requested = canonical_requested;
  snapshot_.effective = startup_effective_.value_or(Values{});
  basis_ = std::move(read_back.document);
  return {true, snapshot_.revision, snapshot_.effective, {}, std::nullopt};
}

ArgvResult Authority::RenderArgv(const LaunchPaths &paths,
                                 const Values &requested) const {
  ArgvResult result;
  auto projection = ProjectRuntimeLaunchSettings(
      requested, {.diagnostic_build = capabilities_.diagnostic_build,
                   .native_stage = capabilities_.native_stage});
  result.diagnostics = projection.diagnostics();
  if (result.diagnostics.empty())
    result.argv = projection.Render(paths);
  return result;
}

} // namespace thps::settings_authority
