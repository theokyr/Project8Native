// native_translation_dir (M4): the search order with a populated per-user translation directory and an empty "install" directory, the
// resolution of the cvar, and the ps_param_gen table the miss path carries. Game-free.
//   native_translation_dir_test [<thps_p8_translate output dir> <native-pair-recipe-v1.tsv>]
// With both arguments, every recipe row's pair must resolve from the translation directory alone (an empty fake exe dir beside it): the
// game-free pair census. Pairs the set lacks are listed and counted; the plan's known gap is 2 pairs.
#include "native_translation_dir.h"

#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <fstream>
#include <string>

namespace nt = thps::native_translation;
namespace fs = std::filesystem;
namespace {
int g_failures = 0;
#define CHECK(cond)                                                  \
  do {                                                               \
    if (!(cond)) {                                                   \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++g_failures;                                                  \
    }                                                                \
  } while (0)
void Touch(const fs::path& path, const char* content = "x") {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << content;
}
std::string Base(std::uint64_t vs, std::uint64_t ps) {
  char b[64];
  std::snprintf(b, sizeof b, "translated_%016llx_%016llx", (unsigned long long)vs, (unsigned long long)ps);
  return b;
}

void TestResolve() {
  CHECK(nt::ResolveDirectory("", "/u").empty());                                      // empty stays empty (today's behaviour)
  CHECK(nt::ResolveDirectory("", "").empty());
  CHECK(nt::ResolveDirectory("/abs/set", "/u") == fs::path("/abs/set"));              // absolute as is
  CHECK(nt::ResolveDirectory("native-translations/k1", "/u") == fs::path("/u/native-translations/k1"));
  CHECK(nt::ResolveDirectory("native-translations/k1", "").empty());                  // no root to take it under: ignored
}

void TestSearchOrder(const fs::path& scratch) {
  const fs::path exe = scratch / "exe", set = scratch / "set";
  fs::create_directories(exe);
  // An exe dir with no translated files at all, a populated translation dir: every pair resolves, from the set.
  for (std::uint64_t i = 1; i <= 5; ++i)
    for (const char* ext : {".vert.spv", ".frag.spv", ".abi", ".json"}) Touch(set / (Base(i, 0xabc) + ext), "set");
  const std::vector<fs::path> roots{set, exe, exe / "native-shaders"};
  for (std::uint64_t i = 1; i <= 5; ++i)
    for (const char* ext : {".vert.spv", ".frag.spv", ".abi"}) CHECK(nt::FindArtifact(roots, Base(i, 0xabc) + ext) == set / (Base(i, 0xabc) + ext));
  CHECK(nt::FindArtifact(roots, Base(6, 0xabc) + ".abi").empty());                    // a pair in neither: a miss
  CHECK(nt::FindArtifact({exe, exe / "native-shaders"}, Base(1, 0xabc) + ".abi").empty());   // the old search (empty cvar) cannot see the set
  // The translation dir comes first: a pair in both resolves to the set; one only in native-shaders still resolves.
  Touch(exe / (Base(1, 0xabc) + ".abi"), "exe");
  Touch(exe / "native-shaders" / (Base(9, 0xabc) + ".abi"), "ns");
  CHECK(nt::FindArtifact(roots, Base(1, 0xabc) + ".abi") == set / (Base(1, 0xabc) + ".abi"));
  CHECK(nt::FindArtifact(roots, Base(9, 0xabc) + ".abi") == exe / "native-shaders" / (Base(9, 0xabc) + ".abi"));
  CHECK(nt::FindArtifact({exe, exe / "native-shaders"}, Base(1, 0xabc) + ".abi") == exe / (Base(1, 0xabc) + ".abi"));   // old order, unchanged
  fs::create_directories(set / "dir.abi");                                            // a directory is not an artifact
  CHECK(nt::FindArtifact(roots, "dir.abi").empty());
}

void TestParamGen() {
  const char* text =
      "vertex_hash\tpixel_hash\tparam_gen\n"
      "0000000000000001\t871053c761f556b8\t2\n"
      "0000000000000002\t871053c761f556b8\t2\n"
      "0000000000000001\t00000000000000aa\t-1\n"
      "0000000000000003\t00000000000000bb\t-1\n"
      "0000000000000004\t00000000000000bb\t1\n"          // a pixel stage whose rows disagree
      "0000000000000005\t0000000000000000\t-1\n";
  nt::ParamGenTable table;
  std::string error;
  CHECK(table.LoadText(text, &error));
  CHECK(table.rows() == 6);
  CHECK(table.Lookup(1, 0x871053c761f556b8ull) == 2);        // the pair's own row
  CHECK(table.Lookup(0x999, 0x871053c761f556b8ull) == 2);    // a pair no row names: the pixel stage's register
  CHECK(table.Lookup(1, 0xaa) == -1);
  CHECK(table.Lookup(0x999, 0xaa) == -1);
  CHECK(table.Lookup(3, 0xbb) == -1);                        // the row's own value
  CHECK(table.Lookup(4, 0xbb) == 1);
  CHECK(table.Lookup(0x999, 0xbb) == -1);                    // ambiguous pixel: none
  CHECK(table.Lookup(5, 0) == -1);
  CHECK(table.Lookup(1, 0x12345) == -1);                     // unknown pixel
  CHECK(!table.LoadText("zz\t01\t2\n", &error) && !error.empty());
  CHECK(table.rows() == 0 && table.Lookup(1, 0x871053c761f556b8ull) == -1);   // a failed load leaves no table
  CHECK(!table.LoadText("0000000000000001\t0000000000000002\n"));
  CHECK(!table.Load("/nonexistent/recipe.tsv", &error));
  CHECK(table.LoadText("") && table.rows() == 0);
}

// The shipped recipe: 4,482 rows, 27 with register 2 all for one pixel stage; the pixel-level lookup gives a never-seen pair that stage's register.
void TestShippedRecipe(const fs::path& recipe) {
  nt::ParamGenTable table;
  std::string error;
  CHECK(table.Load(recipe, &error));
  CHECK(table.rows() == 4482);
  CHECK(table.Lookup(0x123456789abcdef0ull, 0x871053c761f556b8ull) == 2);
  CHECK(table.Lookup(0x123456789abcdef0ull, 0x52ece84344bda164ull) == -1);
  std::printf("recipe %s: %zu rows\n", recipe.c_str(), table.rows());
}

int Census(const fs::path& set, const fs::path& recipe, const fs::path& scratch) {
  const fs::path exe = scratch / "census-exe";
  fs::create_directories(exe);   // an install dir with no translated_* files
  const std::vector<fs::path> roots{set, exe, exe / "native-shaders"};
  std::ifstream in(recipe);
  std::string line;
  std::getline(in, line);
  std::size_t pairs = 0, resolved = 0;
  std::vector<std::string> refused;
  while (std::getline(in, line)) {
    const auto t1 = line.find('\t');
    if (t1 == std::string::npos) continue;
    const std::string vs = line.substr(0, t1), ps = line.substr(t1 + 1, 16);
    const std::string base = "translated_" + vs + "_" + ps;
    ++pairs;
    bool all = true;
    for (const char* ext : {".vert.spv", ".frag.spv", ".abi"}) all = all && !nt::FindArtifact(roots, base + ext).empty();
    if (all) ++resolved; else refused.push_back(base);
  }
  std::printf("census: %zu recipe pairs, %zu resolve from the translation dir alone, %zu refused\n", pairs, resolved, refused.size());
  for (const auto& r : refused) std::printf("  refused %s\n", r.c_str());
  CHECK(pairs == 4482);
  return int(refused.size());
}
}  // namespace

int main(int argc, char** argv) {
  const char* tmp = std::getenv("TMPDIR");
  const fs::path scratch = fs::path(tmp ? tmp : "/tmp") / ("thps_p8_translation_dir_test_" + std::to_string(::getpid()));
  fs::remove_all(scratch);
  fs::create_directories(scratch);
  TestResolve();
  TestSearchOrder(scratch);
  TestParamGen();
  if (argc >= 3) {
    TestShippedRecipe(argv[2]);
    const int refused = Census(argv[1], argv[2], scratch);
    std::printf("census refusals: %d\n", refused);
  }
  fs::remove_all(scratch);
  if (g_failures) {
    std::fprintf(stderr, "%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("native_translation_dir: all checks passed\n");
  return 0;
}
