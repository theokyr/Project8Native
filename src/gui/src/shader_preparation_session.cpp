#include "shader_preparation_session.h"

#include <algorithm>
#include <utility>

namespace thps {
namespace {
bool Hex(std::string_view value) {
  return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}
bool Path(const std::filesystem::path& value) {
  const auto raw = value.string();
  if (raw.empty() || raw.size() > 4096 || raw.find('\0') != std::string::npos ||
      !value.is_absolute() || value == value.root_path() || value.filename().empty() ||
      value.lexically_normal().string() != raw || raw.find("//") != std::string::npos) return false;
  for (const auto& part : value) if (part == "." || part == "..") return false;
  return true;
}
bool Within(const std::filesystem::path& child, const std::filesystem::path& parent) {
  auto c = child.begin();
  for (auto p = parent.begin(); p != parent.end(); ++p, ++c)
    if (c == child.end() || *c != *p) return false;
  return true;
}
std::string_view Name(std::string_view arg) {
  if (!arg.starts_with("--")) return {};
  arg.remove_prefix(2);
  arg = arg.substr(0, arg.find('='));
  if (arg.starts_with("no-")) arg.remove_prefix(3);
  return arg;
}
bool Forbidden(std::string_view name) {
  return name.starts_with("launcher-shader-prepare") || name.starts_with("prepare-shader") ||
         name.starts_with("prepared-shader") || name.starts_with("launcher-profile") ||
         name.starts_with("launcher-capture") || name == "gpu_shader_pack_strict" ||
         name == "gpu_shader_pack_path" || name == "gpu_shader_pack_sha256" ||
         name == "gpu_shader_pack_sdk_identity" || name == "async_shader_compilation" ||
         name == "check" || name == "json" || name == "sweep" || name == "force" ||
         name == "help";
}
}  // namespace

ShaderPreparationSession::ShaderPreparationSession(ShaderPreparationAuthority authority,
    std::filesystem::path store, std::string request)
    : authority_(std::move(authority)), store_(std::move(store)), request_(std::move(request)) {
  if (!authority_.configured()) return;
  state_ = ShaderPreparationState::kInvalid;
  if (!Path(authority_.recipe) || !Path(authority_.work) || !Path(store_) ||
      !Hex(authority_.recipe_sha256) || !Hex(request_) ||
      Within(authority_.work, store_) || Within(store_, authority_.work) ||
      Within(authority_.recipe, store_) || Within(authority_.recipe, authority_.work)) return;
  state_ = ShaderPreparationState::kReady;
}

bool ShaderPreparationSession::ValidArgv(const std::vector<std::string>& argv) const {
  if (argv.empty() || argv.size() > 4096 || !Path(argv.front())) return false;
  std::size_t bytes = 0;
  unsigned stores = 0, requests = 0, separators = 0;
  for (std::size_t i = 0; i < argv.size(); ++i) {
    const auto& arg = argv[i];
    if (arg.size() > 16384 || arg.find('\0') != std::string::npos) return false;
    bytes += arg.size();
    if (bytes > 1024 * 1024) return false;
    if (!i) continue;
    if (arg == "--") { if (++separators > 1) return false; continue; }
    const auto name = Name(arg);
    if (Forbidden(name)) return false;
    if (name == "launcher-shader-store") {
      if (separators || ++stores != 1 || arg != "--launcher-shader-store=" + store_.string()) return false;
    } else if (name == "launcher-shader-request") {
      if (separators || ++requests != 1 || arg != "--launcher-shader-request=" + request_) return false;
    } else if (name.starts_with("launcher-shader")) return false;
  }
  return stores == 1 && requests == 1;
}

void ShaderPreparationSession::ClearApproval() {
  reviewed_argv_.clear();
  if (state_ == ShaderPreparationState::kReview || state_ == ShaderPreparationState::kApproved)
    state_ = ShaderPreparationState::kReady;
}
bool ShaderPreparationSession::BeginReview(const std::vector<std::string>& argv) {
  ClearApproval();
  if (state_ != ShaderPreparationState::kReady || !ValidArgv(argv)) return false;
  reviewed_argv_ = argv;
  state_ = ShaderPreparationState::kReview;
  return true;
}
bool ShaderPreparationSession::Confirm(const std::vector<std::string>& argv) {
  if (state_ != ShaderPreparationState::kReview || argv != reviewed_argv_ || !ValidArgv(argv)) {
    ClearApproval();
    return false;
  }
  state_ = ShaderPreparationState::kApproved;
  return true;
}
void ShaderPreparationSession::Cancel() { ClearApproval(); }

std::vector<std::string> ShaderPreparationSession::TakeLaunchArgv(const std::vector<std::string>& argv) {
  if (state_ != ShaderPreparationState::kApproved || argv != reviewed_argv_ || !ValidArgv(argv)) {
    ClearApproval();
    return {};
  }
  auto result = argv;
  const auto at = std::find(result.begin(), result.end(), "--");
  result.insert(at, {"--launcher-shader-prepare-recipe=" + authority_.recipe.string(),
                    "--launcher-shader-prepare-sha256=" + authority_.recipe_sha256,
                    "--launcher-shader-prepare-work=" + authority_.work.string(),
                    "--launcher-shader-prepare-trust"});
  reviewed_argv_.clear();
  state_ = ShaderPreparationState::kDispatched;
  return result;
}
}  // namespace thps
