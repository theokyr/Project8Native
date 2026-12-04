#include "shader_selection.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using thps::launcher::ReadShaderSelection;
void Check(bool value, const char* message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
constexpr std::string_view kCatalog = "ca3d163bab055381827226140568f3bef7eaac187cebd76878e0b63e9e442356";
constexpr std::string_view kRequest = "f22e26fb04ed70d0b64ca0646d8378f98691563ef85712ec7d0055af3943c494";
constexpr std::string_view kAbc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

// Independent Python hashlib known fixture hashes; no runtime crypto/tool call.
// Opaque synthetic pack bytes deliberately are NOT a valid SDK shader archive.
std::string Activation(std::string_view pack_hash, std::size_t size) {
  return "{\"pack_bytes\":" + std::to_string(size) + ",\"pack_sha256\":\"" + std::string(pack_hash) +
    "\",\"request\":{\"catalog_sha256\":\"" + std::string(kCatalog) +
    "\",\"media_sha256\":\"" + std::string(64, 'a') + "\",\"profile_sha256\":\"" + std::string(64, 'b') +
    "\",\"schema\":\"thp8.shader-prelaunch-request/v1\",\"sdk_identity\":\"synthetic-receipt\",\"translator_sha256\":\"" +
    std::string(64, 'c') + "\",\"validator_sha256\":\"" + std::string(64, 'd') +
    "\",\"variant_count\":1},\"request_sha256\":\"" + std::string(kRequest) +
    "\",\"schema\":\"thp8.shader-prelaunch-activation/v1\",\"toolchain_assumption\":\"owner_keeps_pinned_executable_paths_and_dynamic_dependencies_immutable\"}\n";
}
void Replace(std::string& value, std::string_view old, std::string_view replacement) {
  const auto at = value.find(old);
  Check(at != std::string::npos, "synthetic mutation target missing");
  value.replace(at, old.size(), replacement);
}

#if defined(__linux__) || defined(__APPLE__)
void Write(const fs::path& path, std::string_view bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close(); Check(!out.fail(), "synthetic write failed");
  Check(chmod(path.c_str(), 0600) == 0, "synthetic chmod failed");
}
struct Fixture {
  fs::path root, store;
  Fixture() {
    std::string pattern = (fs::temp_directory_path() / "shader-selection-test-XXXXXX").string();
    const auto created = mkdtemp(pattern.data());
    Check(created != nullptr, "synthetic directory creation failed");
    // macOS /var may be a system symlink. The API still rejects symlinks; use
    // the actual physical temporary root when preparing these fixtures.
    root = fs::canonical(created); store = root / "store";
    fs::create_directory(store); chmod(store.c_str(), 0700);
    Reset();
  }
  ~Fixture() { std::error_code ignored; fs::remove_all(root, ignored); }
  fs::path Pack(std::string_view digest = kAbc) const { return store / ("pack-" + std::string(digest) + ".zip"); }
  fs::path Catalog() const { return store / ("catalog-" + std::string(kCatalog) + ".json"); }
  void Reset(std::string_view bytes = "abc", std::string_view digest = kAbc) {
    Write(store / "active.json", Activation(digest, bytes.size()));
    Write(Catalog(), "{}\n"); Write(Pack(digest), bytes);
  }
  void Reject(const char* message) const {
    const auto result = ReadShaderSelection(store, kRequest);
    Check(!result.ok && result.game_args.empty() && !result.error.empty() && result.error.size() < 128, message);
    Check(result.error.find(root.string()) == std::string::npos, "error must not expose owner paths");
  }
};

void TestVectorsAndReread() {
  Fixture f;
  const std::vector<std::pair<std::size_t, std::string_view>> vectors{
    {3,kAbc},
    {55,"9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
    {56,"b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
    {63,"7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
    {64,"ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
    {65,"635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
    {65535,"6e1bebca6a8229364a162a72ef064826c4cd7457bf54f190ef782bd9deff3e42"},
    {65536,"bf718b6f653bebc184e1479f1935b8da974d701b893afcf49e701f3e2f9f9c5a"},
    {65537,"008ffc88d3c96a9f307524eb361e47c5222a887fc45fa0c1fb8d429c5c23b430"},
    {1000000,"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"}};
  for (const auto& [size, digest] : vectors) {
    const auto bytes = size == 3 ? std::string("abc") : std::string(size, 'a');
    f.Reset(bytes, digest);
    const auto result = ReadShaderSelection(f.store, kRequest);
    Check(result.ok && result.error.empty() && result.pack_sha256 == digest, "streaming SHA vector failed");
    Check(result.request_sha256 == kRequest && result.activation_sha256.size() == 64, "canonical request hashing failed");
    Check(result.game_args.size() == 5 && result.game_args[0] == "--gpu_shader_pack_strict=true" &&
          result.game_args[1] == "--async_shader_compilation=false" &&
          result.game_args[3] == "--gpu_shader_pack_sha256=" + std::string(digest) &&
          result.game_args[4] == "--gpu_shader_pack_sdk_identity=synthetic-receipt", "fixed strict arguments differ");
  }
  f.Reset();
  Check(!ReadShaderSelection(f.store, std::string(64, '0')).ok, "external request skew accepted");
  Write(f.store / "active.json", "{}");
  f.Reject("fresh call reused old successful selection");
}

void TestSchema() {
  Fixture f;
  std::vector<std::string> invalid{"", "[]\n", "{}\n", Activation(kAbc,3) + "\n", std::string(16385, 'x')};
  for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
      {"\"pack_bytes\":3", "\"pack_bytes\":03"},
      {"\"pack_bytes\":3", "\"pack_bytes\":0"},
      {"\"pack_bytes\":3", "\"pack_bytes\":536870913"},
      {"\"pack_bytes\":3", "\"pack_bytes\":true"},
      {"\"pack_bytes\":3", "\"pack_bytes\":3.0"},
      {"\"pack_bytes\":3", "\"pack_bytes\":-3"},
      {"\"pack_bytes\":3", "\"pack_bytes\":3,\"pack_bytes\":3"},
      {"\"pack_bytes\":3", "\"pack_bytes\": 3"},
      {"\"variant_count\":1", "\"variant_count\":4097"},
      {"\"variant_count\":1", "\"variant_count\":0"},
      {"\"variant_count\":1", "\"variant_count\":1,\"unknown\":0"},
      {"synthetic-receipt", ""}, {"synthetic-receipt", "synthetic\\u002dreceipt"},
      {"synthetic-receipt", std::string(257,'a')}, {"synthetic-receipt", "wrong-receipt"},
      {"request/v1", "request/v2"}, {"activation/v1", "activation/v2"},
      {"dependencies_immutable", "dependencies_unchecked"},
      {std::string(kAbc), std::string(64,'A')}, {std::string(kRequest),std::string(64,'0')}}) {
    auto raw = Activation(kAbc,3); Replace(raw,from,to); invalid.push_back(raw);
  }
  for (const auto& raw : invalid) { Write(f.store / "active.json", raw); f.Reject("malformed schema accepted"); }
  for (const auto& expected : {std::string(), std::string(63,'a'), std::string(64,'A'), std::string(65,'a')})
    Check(!ReadShaderSelection(f.store, expected).ok, "malformed external digest accepted");
}

void TestArtifactsAndPaths() {
  Fixture f;
  for (const auto& path : {f.store / "active.json", f.Catalog(), f.Pack()}) {
    fs::remove(path); f.Reject("missing artifact accepted"); f.Reset();
    Write(path,"bad"); f.Reject("changed artifact accepted"); f.Reset();
    chmod(path.c_str(),0644); f.Reject("public-readable artifact accepted"); f.Reset();
    chmod(path.c_str(),0660); f.Reject("group-writable artifact accepted"); f.Reset();
    chmod(path.c_str(),0400);
    Check(ReadShaderSelection(f.store,kRequest).ok, "private read-only artifact refused");
    chmod(path.c_str(),0600);
    const auto other = f.root / "other";
    fs::create_hard_link(path,other); f.Reject("multiply linked artifact accepted"); fs::remove(other);
    fs::rename(path,other); fs::create_symlink(other,path); f.Reject("symlink artifact accepted");
    fs::remove(path); fs::rename(other,path);
    fs::remove(path); Check(mkfifo(path.c_str(),0600)==0, "FIFO fixture creation failed");
    f.Reject("nonregular artifact accepted"); fs::remove(path); f.Reset();
  }
  fs::resize_file(f.Pack(),512ull*1024*1024+1); f.Reject("oversized sparse pack accepted"); f.Reset();
  fs::resize_file(f.Catalog(),4*1024*1024+1); f.Reject("oversized catalog accepted"); f.Reset();
  Write(f.Pack(),"abcd"); f.Reject("pack size mismatch accepted"); f.Reset();
  chmod(f.store.c_str(),0755); f.Reject("nonprivate store accepted"); chmod(f.store.c_str(),0700);
  chmod(f.root.c_str(),0770); f.Reject("writable parent accepted"); chmod(f.root.c_str(),0700);
  fs::create_directory_symlink(f.store,f.root / "alias");
  Check(!ReadShaderSelection(f.root / "alias",kRequest).ok,"store symlink accepted");
  const auto previous_cwd = fs::current_path();
  fs::current_path(f.root);
  Check(fs::exists("store/active.json"),"existing relative fixture missing");
  Check(!ReadShaderSelection("store",kRequest).ok,"existing relative store accepted");
  fs::current_path(previous_cwd);
  Check(!ReadShaderSelection(f.store / ".." / "store",kRequest).ok,"traversal accepted");
  Check(!ReadShaderSelection(fs::path(std::string("/tmp/a\0b",8)),kRequest).ok,"NUL path accepted");
}
#endif
}  // namespace

int main(int argc, char** argv) {
  // Root may independently verify a real prepared store without any game/tool.
  if (argc == 3) {
    const auto result = ReadShaderSelection(argv[1],argv[2]);
    if (!result.ok) { std::cerr << result.error << '\n'; return 1; }
    std::cout << "request=" << result.request_sha256 << " pack=" << result.pack_sha256
              << " activation=" << result.activation_sha256 << '\n';
    return 0;
  }
#if defined(__linux__) || defined(__APPLE__)
  TestVectorsAndReread(); TestSchema(); TestArtifactsAndPaths();
#else
  Check(!ReadShaderSelection("store",std::string(64,'a')).ok,"unsupported platform accepted");
#endif
  std::cout << "launcher shader selection tests PASS\n";
  return 0;
}
