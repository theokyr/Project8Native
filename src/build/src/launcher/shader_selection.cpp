#include "shader_selection.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps::launcher {
namespace {
constexpr std::uint64_t kPackLimit = 512ull * 1024 * 1024;
constexpr std::uint64_t kCatalogLimit = 4 * 1024 * 1024;
constexpr std::uint64_t kActivationLimit = 16384;

struct Failure { const char* message; };
void Require(bool value, const char* message) {
  if (!value) throw Failure{message};
}
bool Hex(std::string_view value) {
  return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

// Streaming adaptation of this project's authored profile_migration.cpp SHA256.
// No platform crypto dependency and no pack-sized allocation.
class Sha256 {
 public:
  void Update(std::string_view input) {
    bytes_ += input.size();
    for (unsigned char byte : input) {
      block_[used_++] = byte;
      if (used_ == 64) { Transform(); used_ = 0; }
    }
  }
  std::string Finish() {
    const std::uint64_t bits = bytes_ * 8;
    block_[used_++] = 0x80;
    if (used_ > 56) {
      std::fill(block_.begin() + used_, block_.end(), 0);
      Transform(); used_ = 0;
    }
    std::fill(block_.begin() + used_, block_.begin() + 56, 0);
    for (unsigned i = 0; i < 8; ++i)
      block_[56 + i] = static_cast<std::uint8_t>(bits >> (56 - i * 8));
    Transform();
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (std::uint32_t word : hash_)
      for (int shift = 28; shift >= 0; shift -= 4)
        result.push_back(digits[(word >> shift) & 15]);
    return result;
  }
 private:
  static std::uint32_t R(std::uint32_t v, unsigned n) {
    return (v >> n) | (v << (32 - n));
  }
  void Transform() {
    constexpr std::array<std::uint32_t, 64> k{
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::array<std::uint32_t, 64> w{};
    for (unsigned i = 0; i < 16; ++i)
      for (unsigned j = 0; j < 4; ++j) w[i] = (w[i] << 8) | block_[i * 4 + j];
    for (unsigned i = 16; i < 64; ++i) {
      const auto a = w[i-15], b = w[i-2];
      w[i] = w[i-16] + (R(a,7)^R(a,18)^(a>>3)) + w[i-7] + (R(b,17)^R(b,19)^(b>>10));
    }
    auto [a,b,c,d,e,f,g,h] = hash_;
    for (unsigned i = 0; i < 64; ++i) {
      const auto t1 = h + (R(e,6)^R(e,11)^R(e,25)) + ((e&f)^(~e&g)) + k[i] + w[i];
      const auto t2 = (R(a,2)^R(a,13)^R(a,22)) + ((a&b)^(a&c)^(b&c));
      h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    hash_[0]+=a; hash_[1]+=b; hash_[2]+=c; hash_[3]+=d;
    hash_[4]+=e; hash_[5]+=f; hash_[6]+=g; hash_[7]+=h;
  }
  std::array<std::uint32_t, 8> hash_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  std::array<std::uint8_t, 64> block_{};
  std::size_t used_ = 0;
  std::uint64_t bytes_ = 0;
};
std::string Digest(std::string_view raw) {
  Sha256 hash; hash.Update(raw); return hash.Finish();
}

// Exact canonical language emitted by shader_prelaunch.py. No accepted field
// can contain an escape, nested arbitrary value, whitespace, or duplicate key.
class Parser {
 public:
  explicit Parser(std::string_view raw) : raw_(raw) {}
  void Take(std::string_view literal) {
    Require(raw_.substr(at_).starts_with(literal), "noncanonical selection schema");
    at_ += literal.size();
  }
  std::string Hash() {
    Take("\"");
    auto value = raw_.substr(at_, 64);
    Require(Hex(value), "invalid selection digest");
    at_ += 64; Take("\""); return std::string(value);
  }
  std::string Identity() {
    Take("\""); const auto begin = at_;
    while (at_ < raw_.size() && raw_[at_] != '"') {
      const char c = raw_[at_++];
      Require((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' || c == '-',
              "invalid SDK identity");
      Require(at_ - begin <= 256, "SDK identity exceeds limit");
    }
    Require(at_ > begin, "empty SDK identity");
    auto value = std::string(raw_.substr(begin, at_ - begin)); Take("\""); return value;
  }
  std::uint64_t Number(std::uint64_t maximum) {
    const auto begin = at_;
    while (at_ < raw_.size() && raw_[at_] >= '0' && raw_[at_] <= '9') ++at_;
    Require(at_ > begin && raw_[begin] != '0' && at_ - begin <= 10, "noncanonical positive count");
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(raw_.data()+begin, raw_.data()+at_, value);
    Require(parsed.ec == std::errc{} && value <= maximum, "selection count exceeds limit");
    return value;
  }
  std::size_t position() const { return at_; }
  void End() { Require(at_ == raw_.size(), "trailing selection data"); }
 private:
  std::string_view raw_;
  std::size_t at_ = 0;
};

struct Selection {
  std::uint64_t pack_bytes;
  std::string pack, catalog, request, sdk;
};
Selection Parse(std::string_view raw, std::string_view expected) {
  Parser p(raw); Selection s;
  p.Take("{\"pack_bytes\":"); s.pack_bytes = p.Number(kPackLimit);
  p.Take(",\"pack_sha256\":"); s.pack = p.Hash();
  p.Take(",\"request\":"); const auto start = p.position();
  p.Take("{\"catalog_sha256\":"); s.catalog = p.Hash();
  p.Take(",\"media_sha256\":"); p.Hash();
  p.Take(",\"profile_sha256\":"); p.Hash();
  p.Take(",\"schema\":\"thp8.shader-prelaunch-request/v1\",\"sdk_identity\":"); s.sdk = p.Identity();
  p.Take(",\"translator_sha256\":"); p.Hash();
  p.Take(",\"validator_sha256\":"); p.Hash();
  p.Take(",\"variant_count\":"); p.Number(4096); p.Take("}");
  const auto request_raw = std::string(raw.substr(start, p.position() - start)) + "\n";
  p.Take(",\"request_sha256\":"); s.request = p.Hash();
  p.Take(",\"schema\":\"thp8.shader-prelaunch-activation/v1\",\"toolchain_assumption\":\"owner_keeps_pinned_executable_paths_and_dynamic_dependencies_immutable\"}\n");
  p.End();
  Require(s.request == expected && Digest(request_raw) == expected, "stale or mismatched selection request");
  return s;
}

#if defined(__linux__) || defined(__APPLE__)
struct Handle {
  int fd = -1;
  explicit Handle(int value = -1) : fd(value) {}
  ~Handle() { if (fd >= 0) close(fd); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  Handle(Handle&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
};
bool Same(const struct stat& a, const struct stat& b) {
#if defined(__APPLE__)
  const auto am = a.st_mtimespec, bm = b.st_mtimespec, ac = a.st_ctimespec, bc = b.st_ctimespec;
#else
  const auto am = a.st_mtim, bm = b.st_mtim, ac = a.st_ctim, bc = b.st_ctim;
#endif
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode &&
    a.st_uid == b.st_uid && a.st_nlink == b.st_nlink && a.st_size == b.st_size &&
    am.tv_sec == bm.tv_sec && am.tv_nsec == bm.tv_nsec && ac.tv_sec == bc.tv_sec && ac.tv_nsec == bc.tv_nsec;
}
struct Node {
  Handle handle;
  std::string name;
  bool directory;
  struct stat before{};
  Node(int parent, const std::string& value, bool is_directory) : name(value), directory(is_directory) {
    handle.fd = openat(parent, value.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK |
                        (directory ? O_DIRECTORY : 0));
    Require(handle.fd >= 0 && fstat(handle.fd, &before) == 0, "cannot open selection artifact");
  }
  void Verify(int parent) const {
    struct stat now{}, named{};
    Require(fstat(handle.fd, &now) == 0 && fstatat(parent, name.c_str(), &named, AT_SYMLINK_NOFOLLOW) == 0,
            "selection changed during read");
    // Unrelated directory entries may change (including other preparations).
    // Directory identity/permissions must not; every held artifact additionally
    // checks size/link count and nanosecond modification/change timestamps.
    const auto matches = [&](const struct stat& value) {
      return directory ? before.st_dev == value.st_dev && before.st_ino == value.st_ino &&
        before.st_mode == value.st_mode && before.st_uid == value.st_uid : Same(before,value);
    };
    Require(matches(now) && matches(named), "selection changed during read");
  }
};
void PrivateFile(const Node& node, std::uint64_t maximum) {
  const auto& s = node.before;
  Require(S_ISREG(s.st_mode) && s.st_uid == geteuid() && s.st_nlink == 1 &&
          ((s.st_mode & 07777) == 0600 || (s.st_mode & 07777) == 0400), "unsafe selection file permissions");
  Require(s.st_size > 0 && static_cast<std::uint64_t>(s.st_size) <= maximum, "selection file exceeds size bound");
}
std::string Read(Node& node, bool keep_bytes) {
  std::array<char, 65536> buffer{};
  std::uint64_t count = 0;
  unsigned interruptions = 0;
  std::string bytes;
  Sha256 hash;
  for (;;) {
    const auto remaining = static_cast<std::uint64_t>(node.before.st_size) + 1 - count;
    const auto read_size = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, buffer.size()));
    const auto got = read(node.handle.fd, buffer.data(), read_size);
    if (got < 0 && errno == EINTR) {
      Require(++interruptions <= 64, "selection read interruption limit exceeded");
      continue;
    }
    Require(got >= 0, "selection read failed");
    if (!got) break;
    count += static_cast<std::uint64_t>(got);
    Require(count <= static_cast<std::uint64_t>(node.before.st_size), "selection grew during read");
    const std::string_view chunk(buffer.data(), static_cast<std::size_t>(got));
    hash.Update(chunk);
    if (keep_bytes) bytes.append(chunk);
  }
  Require(count == static_cast<std::uint64_t>(node.before.st_size), "selection truncated during read");
  return keep_bytes ? bytes : hash.Finish();
}

ShaderSelectionResult ReadPosix(const std::filesystem::path& input, std::string_view expected) {
  Require(!input.empty() && input.is_absolute() && input.native().size() <= 4096 && input.native().find('\0') == std::string::npos,
          "invalid selection store path");
  const auto absolute = std::filesystem::absolute(input);
  Require(absolute.native().size() <= 4096, "selection path exceeds limit");
  std::vector<Node> directories;
  directories.reserve(128);
  directories.emplace_back(AT_FDCWD, "/", true);
  for (const auto& part : absolute.relative_path()) {
    const auto name = part.string();
    Require(name != "..", "selection path traversal rejected");
    if (name == "." || name.empty()) continue;
    Require(directories.size() < 128, "selection path depth exceeds limit");
    directories.emplace_back(directories.back().handle.fd, name, true);
  }
  Require(directories.size() >= 2, "invalid selection store root");
  const auto& parent = directories[directories.size()-2].before;
  const auto& store = directories.back().before;
  Require(parent.st_uid == geteuid() && !(parent.st_mode & 0022), "unsafe selection parent permissions");
  Require(store.st_uid == geteuid() && (store.st_mode & 07777) == 0700, "unsafe selection store permissions");
  const int fd = directories.back().handle.fd;
  Node active(fd, "active.json", false); PrivateFile(active, kActivationLimit);
  const auto raw = Read(active, true);
  const auto selection = Parse(raw, expected);
  Node catalog(fd, "catalog-" + selection.catalog + ".json", false); PrivateFile(catalog, kCatalogLimit);
  Node pack(fd, "pack-" + selection.pack + ".zip", false); PrivateFile(pack, kPackLimit);
  Require(static_cast<std::uint64_t>(pack.before.st_size) == selection.pack_bytes, "selected pack size mismatch");
  Require(Read(catalog, false) == selection.catalog, "selected catalog digest mismatch");
  Require(Read(pack, false) == selection.pack, "selected pack digest mismatch");
  active.Verify(fd); catalog.Verify(fd); pack.Verify(fd);
  for (std::size_t i = 0; i < directories.size(); ++i)
    directories[i].Verify(i ? directories[i-1].handle.fd : AT_FDCWD);
  ShaderSelectionResult result;
  result.activation_sha256 = Digest(raw);
  result.request_sha256 = selection.request;
  result.pack_sha256 = selection.pack;
  result.sdk_identity = selection.sdk;
  const auto pack_path = (absolute / ("pack-" + selection.pack + ".zip")).string();
  result.game_args = {"--gpu_shader_pack_strict=true", "--async_shader_compilation=false",
    "--gpu_shader_pack_path=" + pack_path, "--gpu_shader_pack_sha256=" + selection.pack,
    "--gpu_shader_pack_sdk_identity=" + selection.sdk};
  result.ok = true;
  return result;
}
#endif
}  // namespace

ShaderSelectionResult ReadShaderSelection(const std::filesystem::path& store,
                                        std::string_view expected_request_sha256) {
  try {
    Require(Hex(expected_request_sha256), "invalid expected selection request");
#if defined(__linux__) || defined(__APPLE__)
    return ReadPosix(store, expected_request_sha256);
#else
    (void)store;
    throw Failure{"shader selection unsupported on this platform"};
#endif
  } catch (const Failure& failure) {
    ShaderSelectionResult result; result.error = failure.message; return result;
  } catch (const std::exception&) {
    ShaderSelectionResult result; result.error = "shader selection resource or filesystem failure"; return result;
  }
}
}  // namespace thps::launcher
