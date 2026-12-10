// The per-user translated-shader set (first-launch translation plan, M4): where the runtime looks for translated_<vs>_<ps>.* besides the
// install directory, and the ps_param_gen table the in-game miss translation needs. No SDK dependency: native_scene_draw.cpp wires it in,
// the unit test (tests/native_translation_dir_test.cpp) drives it alone.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace thps::native_translation {

// native_translation_dir -> the directory to search first. Empty stays empty (the default behaviour); an absolute value is used as is; a
// relative one is taken under the user data root (empty when there is no root to take it under).
std::filesystem::path ResolveDirectory(std::string_view setting, const std::filesystem::path& user_data_root);

// The first of `roots` holding a regular file `name`, or empty. The caller passes the roots in search order.
std::filesystem::path FindArtifact(const std::vector<std::filesystem::path>& roots, std::string_view name);

// src/config/native-pair-recipe-v1.tsv: "vertex_hash<TAB>pixel_hash<TAB>param_gen" (16 hex digits, 16 hex digits, -1 or the register).
// Lookup by pair first, then by pixel stage alone (a pair no recipe row names, translated on a miss, still has its pixel shader's
// register). A pixel stage whose rows disagree on the register has none (-1), as native_pair_translate.py refuses an ambiguous one.
class ParamGenTable {
 public:
  // Returns false (table left empty) when the file is missing or malformed; `error` says why.
  bool Load(const std::filesystem::path& path, std::string* error = nullptr);
  bool LoadText(std::string_view text, std::string* error = nullptr);
  int Lookup(std::uint64_t vertex_hash, std::uint64_t pixel_hash) const;
  std::size_t rows() const { return rows_; }

 private:
  struct PairHash {
    std::size_t operator()(const std::pair<std::uint64_t, std::uint64_t>& k) const {
      return static_cast<std::size_t>(k.first * 0x9E3779B97F4A7C15ull ^ (k.second + 0x632BE59BD9B4E019ull));
    }
  };
  std::unordered_map<std::pair<std::uint64_t, std::uint64_t>, int, PairHash> pairs_;
  std::unordered_map<std::uint64_t, int> pixels_;   // register, or -2 when the pixel's rows disagree
  std::size_t rows_ = 0;
};

}  // namespace thps::native_translation
