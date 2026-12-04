#include "native_translation_dir.h"

#include <charconv>
#include <fstream>
#include <sstream>

namespace thps::native_translation {

std::filesystem::path ResolveDirectory(std::string_view setting, const std::filesystem::path& user_data_root) {
  if (setting.empty()) return {};
  std::filesystem::path path{std::string(setting)};
  if (path.is_absolute()) return path;
  if (user_data_root.empty()) return {};
  return user_data_root / path;
}

std::filesystem::path FindArtifact(const std::vector<std::filesystem::path>& roots, std::string_view name) {
  std::error_code ignored;
  for (const auto& root : roots) {
    auto candidate = root / std::string(name);
    if (std::filesystem::is_regular_file(candidate, ignored)) return candidate;
  }
  return {};
}

namespace {
bool Hex16(std::string_view text, std::uint64_t& out) {
  if (text.size() != 16) return false;
  const auto r = std::from_chars(text.data(), text.data() + text.size(), out, 16);
  return r.ec == std::errc() && r.ptr == text.data() + text.size();
}
}  // namespace

bool ParamGenTable::Load(const std::filesystem::path& path, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    pairs_.clear(); pixels_.clear(); rows_ = 0;
    if (error) *error = "cannot open " + path.string();
    return false;
  }
  std::stringstream text;
  text << file.rdbuf();
  return LoadText(text.str(), error);
}

bool ParamGenTable::LoadText(std::string_view text, std::string* error) {
  pairs_.clear(); pixels_.clear(); rows_ = 0;
  auto fail = [&](const std::string& why) {
    pairs_.clear(); pixels_.clear(); rows_ = 0;
    if (error) *error = why;
    return false;
  };
  std::size_t line_no = 0;
  while (!text.empty()) {
    const auto eol = text.find('\n');
    std::string_view line = text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view() : text.substr(eol + 1);
    ++line_no;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    if (line_no == 1 && line.starts_with("vertex_hash")) continue;
    const auto t1 = line.find('\t');
    const auto t2 = t1 == std::string_view::npos ? t1 : line.find('\t', t1 + 1);
    if (t2 == std::string_view::npos) return fail("line " + std::to_string(line_no) + ": expected 3 tab-separated columns");
    std::uint64_t vs = 0, ps = 0;
    int gen = 0;
    const std::string_view g = line.substr(t2 + 1);
    if (!Hex16(line.substr(0, t1), vs) || !Hex16(line.substr(t1 + 1, t2 - t1 - 1), ps) ||
        std::from_chars(g.data(), g.data() + g.size(), gen).ptr != g.data() + g.size() || gen < -1)
      return fail("line " + std::to_string(line_no) + ": bad row");
    pairs_[{vs, ps}] = gen;
    auto [it, fresh] = pixels_.emplace(ps, gen);
    if (!fresh && it->second != gen) {
      // Rows of one pixel stage with different registers: no single answer.
      it->second = -2;
    }
    ++rows_;
  }
  return true;
}

int ParamGenTable::Lookup(std::uint64_t vertex_hash, std::uint64_t pixel_hash) const {
  if (pairs_.empty()) return -1;
  if (const auto it = pairs_.find({vertex_hash, pixel_hash}); it != pairs_.end()) return it->second;
  if (const auto it = pixels_.find(pixel_hash); it != pixels_.end() && it->second >= 0) return it->second;
  return -1;
}

}  // namespace thps::native_translation
