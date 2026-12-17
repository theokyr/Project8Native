#include "native_translation_session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;
namespace nt = thps::native_translation;

namespace thps {

namespace {

std::int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::uint64_t RecipeRows(const fs::path& recipe) {
  std::ifstream in(recipe);
  if (!in) return 0;
  std::uint64_t rows = 0;
  bool header = true;
  for (std::string line; std::getline(in, line);) {
    if (line.empty() || line[0] == '#') continue;
    if (header) {  // the column header
      header = false;
      continue;
    }
    ++rows;
  }
  return rows;
}

bool IsRegularFile(const fs::path& path) {
  std::error_code ec;
  return fs::is_regular_file(path, ec);
}

bool ParseU64(std::string_view text, std::uint64_t* out) {
  if (text.empty() || text.size() > 19) return false;
  std::uint64_t n = 0;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
    n = n * 10 + static_cast<std::uint64_t>(c - '0');
  }
  *out = n;
  return true;
}

// "k=v k=v ..." after the leading words.
bool KeyValue(std::string_view token, std::string_view key, std::string_view* value) {
  if (token.size() <= key.size() + 1 || token.substr(0, key.size()) != key ||
      token[key.size()] != '=')
    return false;
  *value = token.substr(key.size() + 1);
  return true;
}

fs::path PartialDir(const fs::path& store, const std::string& key) {
  return store / (key + nt::kPartialSuffix);
}

void RemoveAll(const fs::path& path) {
  std::error_code ec;
  fs::remove_all(path, ec);
}

bool EndsWith(const std::string& text, std::string_view suffix) {
  return text.size() >= suffix.size() &&
         text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Directories and files an interrupted run leaves: <key>.partial and the
// manifest the tool was told to write beside it. Never selected; always ours.
void RemoveUnpublishedWork(const fs::path& store) {
  std::error_code ec;
  std::vector<fs::path> doomed;
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (EndsWith(name, nt::kPartialSuffix) || EndsWith(name, ".manifest.tmp") ||
        EndsWith(name, ".tmp"))
      doomed.push_back(it->path());
  }
  for (const fs::path& path : doomed) RemoveAll(path);
}

}  // namespace

// --- evaluation --------------------------------------------------------------------

std::uint64_t EstimateRequiredBytes(const fs::path& recipe) {
  return RecipeRows(recipe) * kBytesPerRecipeRow + kSpaceMarginBytes;
}

std::uint64_t EstimateCookBytes(const pipeline_cook::CookInstall& cook) {
  if (!cook.required()) return 0;
  // The pipeline recipe has comment lines and no column header.
  std::ifstream in(cook.recipe);
  std::uint64_t rows = 0;
  for (std::string line; std::getline(in, line);)
    if (!line.empty() && line[0] != '#') ++rows;
  return rows * kBytesPerPipelineRow + kCookMarginBytes;
}

std::uint64_t EstimatePrepareBytes(const NativeTranslationConfig& config) {
  return EstimateRequiredBytes(config.recipe) + EstimateCookBytes(config.cook);
}

TranslationEvaluation EvaluateTranslation(const NativeTranslationConfig& config) {
  TranslationEvaluation out;
  const fs::path material = config.game_data / "FXFILES" / "MaterialLibrary.bin.xen";
  const auto unavailable = [&](UnavailableReason reason, const char* why) {
    out.status = TranslationStatus::Unavailable;
    out.reason = reason;
    out.detail = why;
    return out;
  };
  out.reason = UnavailableReason::None;
  if (!IsRegularFile(config.recipe)) return unavailable(UnavailableReason::NoRecipe, "no recipe");
  if (!IsRegularFile(config.translator))
    return unavailable(UnavailableReason::NoTranslator, "no translator");
  if (!IsRegularFile(material)) return unavailable(UnavailableReason::NoGameData, "no game data");
  if (!nt::Sha256File(config.recipe, &out.inputs.recipe_sha256) ||
      !nt::Sha256File(config.translator, &out.inputs.translator_sha256))
    return unavailable(UnavailableReason::NoTranslator, "cannot read the recipe or translator");
  if (!nt::Sha256File(material, &out.inputs.game_data_sha256))
    return unavailable(UnavailableReason::NoGameData, "cannot read the game data");
  // The sdk identity travels into a hash and a JSON string; reduce it to the
  // receipt's alphabet rather than refuse an odd build id.
  for (char c : config.sdk_identity) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    c == '.' || c == '-' || c == '_' || c == '+';
    out.inputs.sdk_identity.push_back(ok ? c : '_');
  }
  out.key = nt::ComputeSetKey(out.inputs);
  out.set_dir = nt::SetDirectory(config.store, out.key);
  out.active_key = nt::ReadActiveKey(config.store);

  // This install's set is found by its key, not through active.json: players may
  // keep several versions side by side, and one whose inputs differ selects its
  // own set there. A valid set of this key is ready whatever is selected.
  const nt::SetCheckResult own = nt::CheckSetCheap(out.set_dir, out.key);
  if (out.active_key == out.key || own.ok()) {
    const nt::SetCheckResult& check = own;
    out.status = check.ok() ? TranslationStatus::Ready : TranslationStatus::Damaged;
    out.set_ready = check.ok();
    out.detail = check.detail;
    // The set is there: Play still waits for this device's pipelines (shader
    // cooking). A device the loader cannot name is not blocked here:
    // nothing could cook on it, and the game reports its own device failure.
    if (out.status == TranslationStatus::Ready && config.cook.required()) {
      out.cook = pipeline_cook::EvaluateCook(config.pipelines_store, out.key, config.cook);
      if (out.cook.state == pipeline_cook::CookState::Needed) {
        out.status = TranslationStatus::Needed;
        out.detail = "the set is ready; its pipelines are not cooked on this device";
      } else if (out.cook.state == pipeline_cook::CookState::Stale) {
        out.status = TranslationStatus::Stale;
        out.detail = "the set is ready; its pipelines were cooked for another driver, device or build";
      }
    }
    return out;
  }
  std::error_code ec;
  if (!out.active_key.empty() && fs::is_directory(nt::SetDirectory(config.store, out.active_key), ec)) {
    out.status = TranslationStatus::Stale;
    out.detail = "the selected set is for different inputs";
    return out;
  }
  out.status = TranslationStatus::Needed;
  out.detail = "no set selected";
  return out;
}

std::vector<std::string> ListStaleSets(const fs::path& store, std::string_view keep_key) {
  std::vector<std::string> keys;
  std::error_code ec;
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code type_ec;
    if (!it->is_directory(type_ec)) continue;
    const std::string name = it->path().filename().string();
    if (nt::IsSetKey(name) && name != keep_key) keys.push_back(name);
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

std::size_t RemoveStaleSets(const fs::path& store, std::string_view keep_key) {
  nt::StoreLock lock;
  bool busy = false;
  std::string error;
  if (!nt::StoreLock::Acquire(store, &lock, &busy, &error)) return 0;
  std::size_t removed = 0;
  for (const std::string& key : ListStaleSets(store, keep_key)) {
    RemoveAll(nt::SetDirectory(store, key));
    ++removed;
  }
  RemoveUnpublishedWork(store);
  return removed;
}

bool AdoptLegacyTranslationStore(const fs::path& legacy_store, const fs::path& shared_store) {
  std::error_code ec;
  if (legacy_store.empty() || shared_store.empty() || legacy_store == shared_store) return false;
  if (!fs::is_directory(legacy_store, ec) || !fs::is_regular_file(legacy_store / nt::kActiveName, ec))
    return false;
  // Never merge or overwrite: a shared store that already holds anything wins.
  if (fs::exists(shared_store, ec)) {
    if (!fs::is_directory(shared_store, ec) || !fs::is_empty(shared_store, ec)) return false;
    fs::remove(shared_store, ec);  // an empty directory only
    if (ec) return false;
  }
  fs::create_directories(shared_store.parent_path(), ec);
  if (ec) return false;
  fs::rename(legacy_store, shared_store, ec);  // one atomic move keeps the hardlinks
  return !ec;
}

// --- protocol ----------------------------------------------------------------------

ToolLine ParseToolLine(std::string_view line) {
  ToolLine out;
  std::vector<std::string_view> words;
  for (std::size_t i = 0; i < line.size();) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    const std::size_t start = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
    if (i > start) words.push_back(line.substr(start, i - start));
  }
  if (words.empty()) return out;
  if (words[0] == "phase" && words.size() == 2) {
    out.kind = ToolLine::Kind::Phase;
    out.phase = std::string(words[1]);
  } else if (words[0] == "progress" && words.size() == 3) {
    if (ParseU64(words[1], &out.done) && ParseU64(words[2], &out.total) && out.total > 0 &&
        out.done <= out.total)
      out.kind = ToolLine::Kind::Progress;
  } else if (words[0] == "unavailable" && words.size() == 2) {
    out.kind = ToolLine::Kind::Unavailable;
  } else if (words[0] == "result" && words.size() >= 2) {
    if (words[1] == "cancelled") {
      out.kind = ToolLine::Kind::ResultCancelled;
    } else if (words[1] == "error" && words.size() == 3) {
      std::uint64_t code = 0;
      if (ParseU64(words[2], &code) && code < 256) {
        out.kind = ToolLine::Kind::ResultError;
        out.error_code = static_cast<int>(code);
      }
    } else if (words[1] == "ok") {
      bool pairs = false, files = false, bytes = false, unavailable = false, manifest = false;
      for (std::size_t i = 2; i < words.size(); ++i) {
        std::string_view v;
        if (KeyValue(words[i], "pairs", &v)) pairs = ParseU64(v, &out.pairs);
        else if (KeyValue(words[i], "files", &v)) files = ParseU64(v, &out.files);
        else if (KeyValue(words[i], "bytes", &v)) bytes = ParseU64(v, &out.bytes);
        else if (KeyValue(words[i], "unavailable", &v)) unavailable = ParseU64(v, &out.unavailable);
        else if (KeyValue(words[i], "manifest_sha256", &v)) {
          manifest = nt::IsHex64(v);
          if (manifest) out.manifest_sha256 = std::string(v);
        }
      }
      if (pairs && files && bytes && unavailable && manifest) out.kind = ToolLine::Kind::ResultOk;
    }
  }
  return out;
}

void ProgressEstimator::Reset() {
  started_ms_ = -1;
  last_ms_ = 0;
  done_ = total_ = 0;
}

void ProgressEstimator::Update(std::int64_t now_ms, std::uint64_t done, std::uint64_t total) {
  if (started_ms_ < 0) started_ms_ = now_ms;
  last_ms_ = now_ms;
  done_ = done;
  total_ = total;
}

std::int64_t ProgressEstimator::EtaSeconds() const {
  if (started_ms_ < 0 || total_ == 0 || done_ == 0) return -1;
  const std::int64_t elapsed = last_ms_ - started_ms_;
  if (elapsed < 1500 || done_ * 100 < total_ * 3) return -1;
  const double per_pair = static_cast<double>(elapsed) / static_cast<double>(done_);
  const double remaining_ms = per_pair * static_cast<double>(total_ - done_);
  return static_cast<std::int64_t>(remaining_ms / 1000.0 + 0.5);
}

const char* PrepareFailureName(PrepareFailure failure) noexcept {
  switch (failure) {
    case PrepareFailure::None: return "none";
    case PrepareFailure::NoSpace: return "no_space";
    case PrepareFailure::Busy: return "busy";
    case PrepareFailure::Unavailable: return "unavailable";
    case PrepareFailure::ToolMissing: return "tool_missing";
    case PrepareFailure::BadInput: return "bad_input";
    case PrepareFailure::Refused: return "refused";
    case PrepareFailure::WriteError: return "write_error";
    case PrepareFailure::ToolFailed: return "tool_failed";
    case PrepareFailure::PublishConflict: return "conflict";
    case PrepareFailure::Internal: return "internal";
    case PrepareFailure::CookFailed: return "cook";
  }
  return "tool_failed";
}

PrepareFailure FailureForToolExit(int exit_code) noexcept {
  switch (exit_code) {
    case 1: return PrepareFailure::ToolFailed;  // usage: our argv was wrong, not the player's fault
    case 2: return PrepareFailure::BadInput;
    case 3: return PrepareFailure::Refused;
    case 4: return PrepareFailure::WriteError;
    default: return PrepareFailure::ToolFailed;
  }
}

// --- the session -------------------------------------------------------------------

NativeTranslationSession::NativeTranslationSession(NativeTranslationConfig config)
    : config_(std::move(config)) {}

NativeTranslationSession::~NativeTranslationSession() {
  Cancel();
  Join();
}

const TranslationEvaluation& NativeTranslationSession::Evaluate() {
  evaluation_ = EvaluateTranslation(config_);
  return evaluation_;
}

PrepareSnapshot NativeTranslationSession::Snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_;
}

bool NativeTranslationSession::running() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_.state == PrepareState::Running;
}

void NativeTranslationSession::SetSnapshot(const std::function<void(PrepareSnapshot&)>& edit) {
  std::lock_guard<std::mutex> lock(mutex_);
  edit(snapshot_);
}

void NativeTranslationSession::Join() {
  if (worker_.joinable()) worker_.join();
}

bool NativeTranslationSession::BeginReview() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (snapshot_.state == PrepareState::Running) return false;
  snapshot_ = PrepareSnapshot{};
  snapshot_.state = PrepareState::Review;
  snapshot_.key = evaluation_.key;
  return true;
}

bool NativeTranslationSession::Confirm() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (snapshot_.state != PrepareState::Review) return false;
    const std::string key = snapshot_.key;
    snapshot_ = PrepareSnapshot{};
    snapshot_.state = PrepareState::Running;
    snapshot_.phase = "check";
    snapshot_.key = key;
  }
  Join();  // a finished worker from an earlier run
  cancel_ = false;
  worker_ = std::thread([this] { Work(); });
  return true;
}

void NativeTranslationSession::Cancel() {
  PrepareState state;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    state = snapshot_.state;
    if (state == PrepareState::Review) snapshot_ = PrepareSnapshot{};
  }
  if (state != PrepareState::Running) return;
  cancel_ = true;
  std::lock_guard<std::mutex> lock(child_mutex_);
  if (child_) child_->RequestStop();
}

void NativeTranslationSession::Acknowledge() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (snapshot_.state == PrepareState::Succeeded || snapshot_.state == PrepareState::Failed ||
      snapshot_.state == PrepareState::Cancelled)
    snapshot_ = PrepareSnapshot{};
}

namespace {

// Overall progress is a monotonic blend: the tool's phases are short and
// uneven, the translate phase is the long, evenly-paced one. With a pipeline
// cook after it (the longer step on a Steam Deck: one driver compile per
// pipeline), translation takes the first third and the cook the rest.
double OverallFraction(const std::string& phase, std::uint64_t done, std::uint64_t total,
                       bool cook_planned = false) {
  const double f = total ? static_cast<double>(done) / static_cast<double>(total) : 0.0;
  const double span = cook_planned ? 0.30 : 1.0;
  if (phase == "check") return 0.01;
  if (phase == "read") return 0.03 * span;
  if (phase == "generate") return 0.06 * span;
  if (phase == "translate") return (0.08 + 0.87 * f) * span;
  if (phase == "finish") return cook_planned ? 0.31 : 0.97;
  if (phase == "cook") return 0.32 + 0.66 * f;
  return 0.0;
}

}  // namespace

void NativeTranslationSession::Work() {
  const auto fail = [&](PrepareFailure failure) {
    SetSnapshot([&](PrepareSnapshot& s) {
      s.state = PrepareState::Failed;
      s.failure = failure;
    });
  };
  const auto set_phase = [&](const char* phase) {
    SetSnapshot([&](PrepareSnapshot& s) {
      s.phase = phase;
      s.fraction = std::max(s.fraction, OverallFraction(phase, s.done, s.total, s.cook_planned));
    });
  };
  const auto cancelled_out = [&] {
    SetSnapshot([&](PrepareSnapshot& s) { s.state = PrepareState::Cancelled; });
  };

  // 1. Re-derive the key from the files as they are NOW. The consent screen's
  //    evaluation may be minutes old; what runs is what is on disk at this moment.
  const TranslationEvaluation eval = EvaluateTranslation(config_);
  if (eval.status == TranslationStatus::Unavailable) return fail(PrepareFailure::Unavailable);
  const std::string key = eval.key;
  SetSnapshot([&](PrepareSnapshot& s) {
    s.key = key;
    s.cook_planned = config_.cook.required();
  });

  // 2. One preparation at a time, across processes.
  nt::StoreLock lock;
  bool busy = false;
  std::string error;
  if (!nt::StoreLock::Acquire(config_.store, &lock, &busy, &error)) {
    if (busy) return fail(PrepareFailure::Busy);
    return FailWithSpaceCheck(PrepareFailure::WriteError, config_.store,
                              EstimatePrepareBytes(config_));
  }
  const std::uint64_t cook_need = EstimateCookBytes(config_.cook);

  const fs::path set_dir = nt::SetDirectory(config_.store, key);
  const std::string active_at_start = nt::ReadActiveKey(config_.store);

  // The CAS: active.json must still say what we saw at the start (or already say
  // our own key, if an identical run finished first). Done with the lock held.
  const auto publish = [&]() -> bool {
    if (config_.hook) config_.hook("before_publish");
    const std::string now = nt::ReadActiveKey(config_.store);
    if (now != active_at_start && now != key) {
      fail(PrepareFailure::PublishConflict);
      return false;
    }
    if (now == key) return true;
    // Another version's valid selection stays: this one finds its set by key
    // (EvaluateTranslation), and versions up to 1.0.0-beta3 read only
    // active.json, so replacing it would send them to prepare again.
    if (!now.empty() && nt::CheckSetCheap(nt::SetDirectory(config_.store, now), now).ok())
      return true;
    std::string why;
    if (!nt::WriteActiveAtomic(config_.store, key, &why)) {
      FailWithSpaceCheck(PrepareFailure::WriteError, config_.store, kSpaceMarginBytes);
      return false;
    }
    return true;
  };

  // 3. The expected set may already be on disk (a previous run died between the
  //    rename and the publish): verify and adopt it instead of redoing the work.
  {
    const nt::SetCheckResult existing = nt::CheckSetCheap(set_dir, key);
    if (existing.ok()) {
      if (!publish()) return;
      if (!Cook(key)) return;
      SetSnapshot([&](PrepareSnapshot& s) {
        s.state = PrepareState::Succeeded;
        s.phase = "finish";
        s.fraction = 1.0;
        s.adopted = true;
        s.pairs = existing.receipt.pairs;
        s.unavailable = existing.receipt.unavailable;
      });
      return;
    }
  }

  // 4. Room for it, before anything is written: the set and, when this install
  //    cooks, the pipelines too (both stores live under the user data root).
  const std::uint64_t need = EstimateRequiredBytes(config_.recipe) + cook_need;
  const std::uint64_t free = FreeBytes(config_.store);
  if (free != 0 && free < need) {
    SetSnapshot([&](PrepareSnapshot& s) {
      s.needed_bytes = need;
      s.free_bytes = free;
      s.space_folder = config_.store;
    });
    return fail(PrepareFailure::NoSpace);
  }

  // 5. A NEW work directory: anything an earlier, interrupted run left is
  //    unpublished by definition and is removed first. "Resume" is a clean
  //    restart; the tool takes seconds and keeps no partial state (its README).
  RemoveUnpublishedWork(config_.store);
  const fs::path partial = PartialDir(config_.store, key);
  const fs::path manifest_tmp = config_.store / (key + ".manifest.tmp");

  std::vector<std::string> argv;
#if !defined(_WIN32)
  {
    // The tool's SDK runtime library ships beside it; put that directory first.
    std::string library_path = config_.translator.parent_path().string();
    if (const char* inherited = std::getenv("LD_LIBRARY_PATH"); inherited && *inherited) {
      library_path += ":";
      library_path += inherited;
    }
    argv = {"/usr/bin/env", "LD_LIBRARY_PATH=" + library_path};
  }
#endif
  argv.push_back(config_.translator.string());
  argv.insert(argv.end(), {"--game-data", config_.game_data.string(), "--recipe",
                           config_.recipe.string(), "--output", partial.string(), "--manifest",
                           manifest_tmp.string(), "--nice", std::to_string(config_.tool_nice)});
  if (config_.workers > 0) argv.insert(argv.end(), {"--workers", std::to_string(config_.workers)});

  platform::Child child = platform::Start(argv);
  if (!child.valid()) {
    RemoveUnpublishedWork(config_.store);
    return fail(PrepareFailure::ToolMissing);
  }
  {
    std::lock_guard<std::mutex> guard(child_mutex_);
    child_ = &child;
  }
  // A Cancel that landed between Confirm() and here has no child to stop yet.
  if (cancel_) child.RequestStop();

  ProgressEstimator estimator;
  ToolLine result;
  bool saw_result = false;
  const int exit_code = child.Drain([&](const std::string& line) {
    const ToolLine parsed = ParseToolLine(line);
    switch (parsed.kind) {
      case ToolLine::Kind::Phase:
        set_phase(parsed.phase.c_str());
        if (parsed.phase == "translate") estimator.Reset();
        break;
      case ToolLine::Kind::Progress:
        estimator.Update(NowMs(), parsed.done, parsed.total);
        SetSnapshot([&](PrepareSnapshot& s) {
          s.phase = "translate";
          s.done = parsed.done;
          s.total = parsed.total;
          s.fraction = std::max(s.fraction, OverallFraction("translate", parsed.done, parsed.total,
                                                            s.cook_planned));
          s.eta_seconds = estimator.EtaSeconds();
        });
        break;
      case ToolLine::Kind::ResultOk:
      case ToolLine::Kind::ResultError:
      case ToolLine::Kind::ResultCancelled:
        result = parsed;
        saw_result = true;
        break;
      default:
        break;
    }
  });
  {
    std::lock_guard<std::mutex> guard(child_mutex_);
    child_ = nullptr;
  }
  SetSnapshot([&](PrepareSnapshot& s) { s.tool_exit = exit_code; });

  const auto discard_work = [&] {
    RemoveAll(partial);
    std::error_code ec;
    fs::remove(manifest_tmp, ec);
  };

  // 6. Outcome. The tool removes what it created on exit 3/4/5; the partial
  //    directory and the manifest are ours to remove regardless (a killed tool
  //    leaves them).
  if (cancel_ || exit_code == 5 ||
      (saw_result && result.kind == ToolLine::Kind::ResultCancelled)) {
    discard_work();
    return cancelled_out();
  }
  if (exit_code != 0) {
    discard_work();
    const PrepareFailure failure = FailureForToolExit(exit_code);
    if (failure == PrepareFailure::WriteError || failure == PrepareFailure::ToolFailed)
      return FailWithSpaceCheck(failure, config_.store, need);
    return fail(failure);
  }
  if (!saw_result || result.kind != ToolLine::Kind::ResultOk) {
    discard_work();
    return FailWithSpaceCheck(PrepareFailure::ToolFailed, config_.store, need);
  }

  // 7. Finish: manifest into the set, receipt LAST, atomic rename, CAS publish,
  //    then reopen the published set exactly as a later launch will.
  set_phase("finish");
  std::string manifest_hash;
  std::error_code ec;
  if (!nt::Sha256File(manifest_tmp, &manifest_hash) || manifest_hash != result.manifest_sha256 ||
      nt::CountSetFiles(partial) != result.files || result.files != result.pairs * 4) {
    discard_work();
    return FailWithSpaceCheck(PrepareFailure::ToolFailed, config_.store, need);
  }
  fs::rename(manifest_tmp, partial / nt::kManifestName, ec);
  if (ec) {
    discard_work();
    return FailWithSpaceCheck(PrepareFailure::WriteError, config_.store, need);
  }
  nt::Receipt receipt;
  receipt.set_key = key;
  receipt.inputs = eval.inputs;
  receipt.pairs = result.pairs;
  receipt.files = result.files;
  receipt.bytes = result.bytes;
  receipt.unavailable = result.unavailable;
  receipt.manifest_sha256 = result.manifest_sha256;
  {
    std::ofstream out(partial / nt::kReceiptName, std::ios::binary | std::ios::trunc);
    out << nt::RenderReceipt(receipt);
    out.flush();
    if (!out) {
      discard_work();
      return FailWithSpaceCheck(PrepareFailure::WriteError, config_.store, need);
    }
  }
  if (config_.hook) config_.hook("before_rename");
  // A damaged set of this very key (same inputs, failed check) is replaced; a
  // valid one was adopted above.
  if (fs::exists(set_dir, ec)) RemoveAll(set_dir);
  fs::rename(partial, set_dir, ec);
  if (ec) {
    discard_work();
    return FailWithSpaceCheck(PrepareFailure::WriteError, config_.store, need);
  }
  if (!publish()) return;  // the set stays published-but-unselected; harmless
  const nt::SetCheckResult reopened = nt::CheckSetCheap(set_dir, key);
  if (!reopened.ok()) return fail(PrepareFailure::Internal);
  if (!Cook(key)) return;
  SetSnapshot([&](PrepareSnapshot& s) {
    s.state = PrepareState::Succeeded;
    s.phase = "finish";
    s.fraction = 1.0;
    s.pairs = result.pairs;
    s.unavailable = result.unavailable;
  });
}


std::uint64_t NativeTranslationSession::FreeBytes(const fs::path& folder) const {
  return config_.free_space ? config_.free_space(folder) : platform::FreeSpaceBytes(folder);
}

void NativeTranslationSession::FailWithSpaceCheck(PrepareFailure failure, const fs::path& folder,
                                                  std::uint64_t need) {
  // What is free now, after the partial work was removed. A run that started
  // with room and failed with less than the step needs ran out of disk.
  const std::uint64_t free = FreeBytes(folder);
  const bool full = free != 0 && free < need;
  if (full || failure == PrepareFailure::WriteError)
    std::fprintf(stderr, "thps_p8_gui: prepare graphics: %s in %s (free %llu, needed %llu)\n",
                 full ? "not enough disk space" : "write failed", folder.string().c_str(),
                 (unsigned long long)free, (unsigned long long)need);
  SetSnapshot([&](PrepareSnapshot& s) {
    s.state = PrepareState::Failed;
    s.failure = full ? PrepareFailure::NoSpace : failure;
    s.space_folder = folder;
    if (full) {
      s.needed_bytes = need;
      s.free_bytes = free;
    }
  });
}

// --- the pipeline cook (shader cooking) ----------------------------------------------

bool NativeTranslationSession::Cook(const std::string& set_key) {
  namespace pc = pipeline_cook;
  if (!config_.cook.required()) return true;
  const std::uint64_t need = EstimateCookBytes(config_.cook);
  // Any cook failure may be a full disk (the driver's own cache, the prewarm
  // file, the VkPipelineCache): the space check decides what the player reads.
  const auto fail = [&](PrepareFailure failure, const std::string& why) {
    std::fprintf(stderr, "thps_p8_gui: pipeline cook failed: %s\n", why.c_str());
    if (failure == PrepareFailure::Internal) {
      SetSnapshot([&](PrepareSnapshot& s) {
        s.state = PrepareState::Failed;
        s.failure = failure;
      });
    } else {
      FailWithSpaceCheck(failure, config_.pipelines_store, need);
    }
    return false;
  };
  const pc::CookEvaluation eval = pc::EvaluateCook(config_.pipelines_store, set_key, config_.cook);
  if (eval.state == pc::CookState::Ready || eval.state == pc::CookState::NotRequired) return true;
  if (eval.state == pc::CookState::NoDevice) return fail(PrepareFailure::CookFailed, eval.detail);
  // Room for the cook, before it starts (a set that already existed skipped the
  // check in Work()).
  if (const std::uint64_t free = FreeBytes(config_.pipelines_store); free != 0 && free < need) {
    SetSnapshot([&](PrepareSnapshot& s) {
      s.state = PrepareState::Failed;
      s.failure = PrepareFailure::NoSpace;
      s.needed_bytes = need;
      s.free_bytes = free;
      s.space_folder = config_.pipelines_store;
    });
    return false;
  }
  SetSnapshot([&](PrepareSnapshot& s) {
    s.phase = "cook";
    s.done = s.total = 0;
    s.eta_seconds = -1;
    s.fraction = std::max(s.fraction, OverallFraction("cook", 0, 0, true));
  });
  std::error_code ec;
  fs::create_directories(config_.pipelines_store, ec);
  RemoveUnpublishedWork(config_.pipelines_store);
  const fs::path partial = config_.pipelines_store / (eval.key + pc::kPartialSuffix);
  const fs::path set_dir = nt::SetDirectory(config_.store, set_key);

  // Statically linked (C++ runtime, Plume, Vulkan through the loader): no library path to set.
  std::vector<std::string> argv{config_.cook.tool.string()};
  argv.insert(argv.end(), {"--recipe", config_.cook.recipe.string(), "--set", set_dir.string(),
                           "--output", partial.string(), "--nice", std::to_string(config_.tool_nice)});
  if (fs::is_directory(config_.cook.stage_shaders, ec))
    argv.insert(argv.end(), {"--shaders", config_.cook.stage_shaders.string()});
  platform::Child child = platform::Start(argv);
  if (!child.valid()) return fail(PrepareFailure::CookFailed, "the cook tool did not start");
  {
    std::lock_guard<std::mutex> guard(child_mutex_);
    child_ = &child;
  }
  if (cancel_) child.RequestStop();
  ProgressEstimator estimator;
  pc::DeviceIdentity device;
  bool saw_device = false, saw_ok = false, saw_cancel = false;
  std::uint64_t pipelines = 0, created = 0, failed = 0, unresolved = 0, cache_bytes = 0, cook_ms = 0;
  const int exit_code = child.Drain([&](const std::string& line) {
    if (line.rfind("device ", 0) == 0) {
      saw_device = pc::ParseIdentityText(std::string_view(line).substr(7), &device);
      return;
    }
    if (line == "result cancelled") {
      saw_cancel = true;
      return;
    }
    if (line.rfind("result ok ", 0) == 0) {
      int have = 0;
      std::istringstream words(line.substr(10));
      for (std::string word; words >> word;) {
        std::string_view v;
        if (KeyValue(word, "pipelines", &v)) have += ParseU64(v, &pipelines);
        else if (KeyValue(word, "created", &v)) have += ParseU64(v, &created);
        else if (KeyValue(word, "failed", &v)) have += ParseU64(v, &failed);
        else if (KeyValue(word, "unresolved", &v)) have += ParseU64(v, &unresolved);
        else if (KeyValue(word, "cache_bytes", &v)) have += ParseU64(v, &cache_bytes);
        else if (KeyValue(word, "cook_ms", &v)) have += ParseU64(v, &cook_ms);
      }
      saw_ok = have == 6;
      return;
    }
    const ToolLine parsed = ParseToolLine(line);
    if (parsed.kind != ToolLine::Kind::Progress) return;
    estimator.Update(NowMs(), parsed.done, parsed.total);
    SetSnapshot([&](PrepareSnapshot& s) {
      s.phase = "cook";
      s.done = parsed.done;
      s.total = parsed.total;
      s.fraction = std::max(s.fraction, OverallFraction("cook", parsed.done, parsed.total, true));
      s.eta_seconds = estimator.EtaSeconds();
    });
  });
  {
    std::lock_guard<std::mutex> guard(child_mutex_);
    child_ = nullptr;
  }
  if (cancel_ || exit_code == 5 || saw_cancel) {
    RemoveAll(partial);
    SetSnapshot([&](PrepareSnapshot& s) { s.state = PrepareState::Cancelled; });
    return false;
  }
  if (exit_code != 0 || !saw_ok) {
    RemoveAll(partial);
    return fail(exit_code == 4 ? PrepareFailure::WriteError : PrepareFailure::CookFailed,
                "the cook tool exited " + std::to_string(exit_code));
  }
  // The tool writes the receipt from the device it cooked on: its key must be the
  // one this launcher expects (Plume's device choice and the loader query agree),
  // or the key would select a cook this device cannot use.
  pc::CookReceipt receipt;
  {
    std::ifstream in(partial / pc::kReceiptName, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string why;
    if (!in.good() && text.empty()) why = "no receipt";
    if (!pc::ParseCookReceipt(text, &receipt, &why) || receipt.cook_key != eval.key ||
        !saw_device || !device.same_device(eval.inputs.device)) {
      RemoveAll(partial);
      return fail(PrepareFailure::Internal, "the cook's receipt is not this device's key (" + why + ")");
    }
  }
  const fs::path dir = config_.pipelines_store / eval.key;
  if (fs::exists(dir, ec)) RemoveAll(dir);  // a damaged cook of this very key
  fs::rename(partial, dir, ec);
  if (ec) {
    RemoveAll(partial);
    return fail(PrepareFailure::WriteError, "the cook could not be published");
  }
  if (pc::CheckCookCheap(dir, eval.key) != pc::CookCheck::Ok)
    return fail(PrepareFailure::Internal, "the published cook fails its own check");
  std::fprintf(stderr, "thps_p8_gui: pipelines cooked: %llu of %llu (%llu refused, %llu without shaders), %llu bytes, %llu ms\n",
               (unsigned long long)created, (unsigned long long)pipelines, (unsigned long long)failed,
               (unsigned long long)unresolved, (unsigned long long)cache_bytes, (unsigned long long)cook_ms);
  SetSnapshot([&](PrepareSnapshot& s) {
    s.cooked = created;
    s.cook_failed = failed;
    s.cook_unresolved = unresolved;
  });
  return true;
}
}  // namespace thps

namespace thps {

bool LaunchArgsNameTranslationDir(const fs::path& program_root) {
  std::ifstream in(program_root / "launch.args");
  if (!in) return false;
  for (std::string line; std::getline(in, line);) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos || line[first] == '#') continue;
    if (line.compare(first, 25, "--native_translation_dir=") == 0) return true;
  }
  return false;
}

}  // namespace thps
