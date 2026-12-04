#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// Supplied authority, NOT a validated recipe. There is deliberately no CLI
// trust/approved member. Only an explicit GUI confirmation grants one handoff.
struct ShaderPreparationAuthority {
  std::filesystem::path recipe;
  std::string recipe_sha256;
  std::filesystem::path work;
  bool configured() const {
    return !recipe.empty() || !recipe_sha256.empty() || !work.empty();
  }
};

enum class ShaderPreparationState { kDisabled, kInvalid, kReady, kReview, kApproved, kDispatched };

class ShaderPreparationSession {
 public:
  ShaderPreparationSession() = default;
  ShaderPreparationSession(ShaderPreparationAuthority authority,
                           std::filesystem::path store, std::string request);
  ShaderPreparationSession(const ShaderPreparationSession&) = delete;
  ShaderPreparationSession& operator=(const ShaderPreparationSession&) = delete;
  ShaderPreparationSession(ShaderPreparationSession&&) = delete;
  ShaderPreparationSession& operator=(ShaderPreparationSession&&) = delete;

  // Input is the COMPLETE selection-only supervisor argv: rendered settings,
  // exact store/request pair, optional separator, and child arguments. No I/O or hashing.
  bool BeginReview(const std::vector<std::string>& current_argv);
  // Call ONLY from the visible affirmative confirmation action, never --play.
  bool Confirm(const std::vector<std::string>& current_argv);
  void Cancel();
  // One-shot: only after confirmation and with byte-identical current argv.
  // A changed/invalid handoff clears approval. Dispatched sessions never rearm
  // their NEW work path; restart belongs to the already-running supervisor.
  std::vector<std::string> TakeLaunchArgv(const std::vector<std::string>& current_argv);

  ShaderPreparationState state() const { return state_; }
  const ShaderPreparationAuthority& authority() const { return authority_; }
  const std::filesystem::path& store() const { return store_; }
  const std::string& request() const { return request_; }
  static constexpr std::string_view TrustNotice() {
    return "The supplied recipe is not yet validated. Approve running its pinned "
           "preparation worker and tools before Play. Their executable paths, "
           "interpreter, standard library and dynamic dependencies must remain "
           "immutable, and children must not escape supervision. The native "
           "supervisor validates the recipe and content; the game must still "
           "match the approved device profile. Failure does not permit Play or "
           "renderer fallback. The work directory must be NEW.";
  }

 private:
  bool ValidArgv(const std::vector<std::string>& argv) const;
  void ClearApproval();
  ShaderPreparationAuthority authority_;
  std::filesystem::path store_;
  std::string request_;
  ShaderPreparationState state_ = ShaderPreparationState::kDisabled;
  std::vector<std::string> reviewed_argv_;
};

}  // namespace thps
