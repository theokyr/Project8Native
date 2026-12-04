#include "native_translation_set.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace thps::native_translation {

// --- SHA-256 ---------------------------------------------------------------------

namespace {

constexpr std::array<std::uint32_t, 64> kRound = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

inline std::uint32_t Ror(std::uint32_t v, unsigned n) { return (v >> n) | (v << (32 - n)); }

}  // namespace

Sha256::Sha256()
    : state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
      buffer_{} {}

void Sha256::Block(const unsigned char* p) {
  std::uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
           (std::uint32_t(p[i * 4 + 2]) << 8) | std::uint32_t(p[i * 4 + 3]);
  for (int i = 16; i < 64; ++i) {
    const std::uint32_t s0 = Ror(w[i - 15], 7) ^ Ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const std::uint32_t s1 = Ror(w[i - 2], 17) ^ Ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
  std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
  for (int i = 0; i < 64; ++i) {
    const std::uint32_t t1 =
        h + (Ror(e, 6) ^ Ror(e, 11) ^ Ror(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
    const std::uint32_t t2 = (Ror(a, 2) ^ Ror(a, 13) ^ Ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
  state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
}

void Sha256::Update(const void* data, std::size_t size) {
  const auto* bytes = static_cast<const unsigned char*>(data);
  total_ += size;
  while (size > 0) {
    if (buffered_ == 0 && size >= 64) {
      Block(bytes);
      bytes += 64;
      size -= 64;
      continue;
    }
    const std::size_t take = (std::min)(size, std::size_t{64} - buffered_);
    std::memcpy(buffer_ + buffered_, bytes, take);
    buffered_ += take;
    bytes += take;
    size -= take;
    if (buffered_ == 64) {
      Block(buffer_);
      buffered_ = 0;
    }
  }
}

std::string Sha256::HexDigest() {
  const std::uint64_t bits = total_ * 8;
  const unsigned char pad = 0x80;
  Update(&pad, 1);
  const unsigned char zero = 0;
  while (buffered_ != 56) Update(&zero, 1);
  unsigned char length[8];
  for (int i = 0; i < 8; ++i) length[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
  Update(length, 8);
  static const char* digits = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (std::uint32_t word : state_)
    for (int shift = 28; shift >= 0; shift -= 4) out.push_back(digits[(word >> shift) & 0xf]);
  return out;
}

std::string Sha256Hex(std::string_view bytes) {
  Sha256 hash;
  hash.Update(bytes.data(), bytes.size());
  return hash.HexDigest();
}

bool Sha256File(const fs::path& path, std::string* hex, std::uint64_t* size) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  Sha256 hash;
  std::vector<char> buffer(1 << 16);
  std::uint64_t total = 0;
  while (in) {
    in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) {
      hash.Update(buffer.data(), static_cast<std::size_t>(got));
      total += static_cast<std::uint64_t>(got);
    }
  }
  if (!in.eof()) return false;
  if (hex) *hex = hash.HexDigest();
  if (size) *size = total;
  return true;
}

bool IsHex64(std::string_view text) {
  if (text.size() != 64) return false;
  return std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

// --- set key ---------------------------------------------------------------------

std::string ComputeSetKey(const SetKeyInputs& in) {
  // One "name=value" line per input, fixed order. The values are hashes, a
  // version string and an identity, none of which can contain a newline (the
  // receipt parser enforces that for what it reads back).
  std::string text = "thp8-native-translation-set\n";
  text += "recipe_sha256=" + in.recipe_sha256 + "\n";
  text += "translator_sha256=" + in.translator_sha256 + "\n";
  text += "game_data_sha256=" + in.game_data_sha256 + "\n";
  text += "sdk_identity=" + in.sdk_identity + "\n";
  text += "step_version=" + in.step_version + "\n";
  return Sha256Hex(text).substr(0, 32);
}

bool IsSetKey(std::string_view text) {
  if (text.size() != 32) return false;
  return std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

// --- receipt ---------------------------------------------------------------------

namespace {

bool SafeValue(std::string_view v) {
  // The identity strings travel into a JSON string and a hash input; keep them
  // to a boring alphabet so neither needs escaping.
  return std::all_of(v.begin(), v.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '.' || c == '-' || c == '_' || c == '+';
  });
}

}  // namespace

// "key": "value" / "key": 123, one per line, braces on their own lines. Returns
// false on anything else.
bool ParseFlatJson(std::string_view text, std::map<std::string, std::string>* strings,
                   std::map<std::string, std::uint64_t>* numbers) {
  std::istringstream in{std::string(text)};
  std::string line;
  bool open = false, closed = false;
  while (std::getline(in, line)) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos) continue;
    std::string_view v(line);
    v.remove_prefix(first);
    while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.remove_suffix(1);
    if (v == "{") {
      if (open) return false;
      open = true;
      continue;
    }
    if (v == "}") {
      if (!open || closed) return false;
      closed = true;
      continue;
    }
    if (!open || closed) return false;
    if (!v.empty() && v.back() == ',') v.remove_suffix(1);
    if (v.size() < 6 || v.front() != '"') return false;
    const auto end_key = v.find('"', 1);
    if (end_key == std::string_view::npos) return false;
    const std::string key(v.substr(1, end_key - 1));
    std::string_view rest = v.substr(end_key + 1);
    if (rest.size() < 3 || rest.substr(0, 2) != ": ") return false;
    rest.remove_prefix(2);
    if (rest.front() == '"') {
      if (rest.size() < 2 || rest.back() != '"') return false;
      const std::string_view value = rest.substr(1, rest.size() - 2);
      if (value.find('"') != std::string_view::npos || value.find('\\') != std::string_view::npos)
        return false;
      if (!strings->emplace(key, std::string(value)).second) return false;
    } else {
      if (rest.size() > 19) return false;
      std::uint64_t n = 0;
      for (char c : rest) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<std::uint64_t>(c - '0');
      }
      if (!numbers->emplace(key, n).second) return false;
    }
  }
  return open && closed;
}

std::string RenderReceipt(const Receipt& r) {
  std::string out = "{\n";
  const auto str = [&](const char* k, const std::string& v) {
    out += std::string(" \"") + k + "\": \"" + v + "\",\n";
  };
  const auto num = [&](const char* k, std::uint64_t v, bool last = false) {
    out += std::string(" \"") + k + "\": " + std::to_string(v) + (last ? "\n" : ",\n");
  };
  str("schema", std::string(kReceiptSchema));
  str("set_key", r.set_key);
  str("recipe_sha256", r.inputs.recipe_sha256);
  str("translator_sha256", r.inputs.translator_sha256);
  str("game_data_sha256", r.inputs.game_data_sha256);
  str("sdk_identity", r.inputs.sdk_identity);
  str("step_version", r.inputs.step_version);
  str("manifest_sha256", r.manifest_sha256);
  num("pairs", r.pairs);
  num("unavailable", r.unavailable);
  num("bytes", r.bytes);
  num("files", r.files, true);
  out += "}\n";
  return out;
}

bool ParseReceipt(std::string_view text, Receipt* out, std::string* error) {
  const auto fail = [&](const char* why) {
    if (error) *error = why;
    return false;
  };
  if (text.size() > 16 * 1024) return fail("receipt too large");
  std::map<std::string, std::string> s;
  std::map<std::string, std::uint64_t> n;
  if (!ParseFlatJson(text, &s, &n)) return fail("receipt is not the expected JSON shape");
  static const char* kStrings[] = {"schema", "set_key", "recipe_sha256", "translator_sha256",
                                   "game_data_sha256", "sdk_identity", "step_version",
                                   "manifest_sha256"};
  static const char* kNumbers[] = {"pairs", "unavailable", "bytes", "files"};
  if (s.size() != std::size(kStrings) || n.size() != std::size(kNumbers))
    return fail("receipt has missing or unknown keys");
  for (const char* k : kStrings)
    if (!s.count(k)) return fail("receipt has missing or unknown keys");
  for (const char* k : kNumbers)
    if (!n.count(k)) return fail("receipt has missing or unknown keys");
  if (s["schema"] != kReceiptSchema) return fail("unknown receipt schema");
  Receipt r;
  r.set_key = s["set_key"];
  r.inputs.recipe_sha256 = s["recipe_sha256"];
  r.inputs.translator_sha256 = s["translator_sha256"];
  r.inputs.game_data_sha256 = s["game_data_sha256"];
  r.inputs.sdk_identity = s["sdk_identity"];
  r.inputs.step_version = s["step_version"];
  r.manifest_sha256 = s["manifest_sha256"];
  r.pairs = n["pairs"];
  r.unavailable = n["unavailable"];
  r.bytes = n["bytes"];
  r.files = n["files"];
  if (!IsSetKey(r.set_key)) return fail("bad set key");
  if (!IsHex64(r.inputs.recipe_sha256) || !IsHex64(r.inputs.translator_sha256) ||
      !IsHex64(r.inputs.game_data_sha256) || !IsHex64(r.manifest_sha256))
    return fail("bad hash");
  if (!SafeValue(r.inputs.sdk_identity) || !SafeValue(r.inputs.step_version) ||
      r.inputs.step_version.empty())
    return fail("bad identity");
  if (ComputeSetKey(r.inputs) != r.set_key) return fail("key is not the hash of the inputs");
  // Four files a pair (vert, frag, json, abi); a receipt that disagrees with itself is invalid.
  if (r.files == 0 || r.files != r.pairs * 4) return fail("file count is not four per pair");
  if (out) *out = std::move(r);
  return true;
}

// --- reading a set ---------------------------------------------------------------

std::uint64_t CountSetFiles(const fs::path& dir) {
  std::error_code ec;
  std::uint64_t count = 0;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.rfind("translated_", 0) != 0) continue;
    std::error_code type_ec;
    if (it->is_regular_file(type_ec)) ++count;
  }
  return count;
}

namespace {

bool ReadSmallFile(const fs::path& path, std::string* out, std::size_t limit) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return out->size() <= limit;
}

}  // namespace

SetCheckResult CheckSetCheap(const fs::path& set_dir, std::string_view expected_key) {
  SetCheckResult result;
  std::error_code ec;
  if (!fs::is_directory(set_dir, ec)) {
    result.check = SetCheck::MissingDir;
    result.detail = "no set directory";
    return result;
  }
  std::string text;
  if (!fs::is_regular_file(set_dir / kReceiptName, ec)) {
    result.check = SetCheck::MissingReceipt;
    result.detail = "no receipt";
    return result;
  }
  if (!ReadSmallFile(set_dir / kReceiptName, &text, 16 * 1024) ||
      !ParseReceipt(text, &result.receipt, &result.detail)) {
    if (result.detail.empty()) result.detail = "receipt unreadable";
    result.check = SetCheck::InvalidReceipt;
    return result;
  }
  if (result.receipt.set_key != set_dir.filename().string()) {
    result.check = SetCheck::KeyMismatch;
    result.detail = "receipt key is not the directory name";
    return result;
  }
  if (!expected_key.empty() && result.receipt.set_key != expected_key) {
    result.check = SetCheck::KeyMismatch;
    result.detail = "set is for different inputs than this install";
    return result;
  }
  // Fewer files than the receipt is a damaged set. More is the in-game miss path doing its job: the game
  // translates a shader the offline step did not cover and adds its pair (translated_*) to the active set,
  // so an exact count refused every set after the first play session that hit a miss (1.0.0-rc4 on the Deck:
  // "Prepare graphics" again on every launch, and status 78 from the supervisor). The receipt's own files
  // are still what VerifySetFull hashes.
  const std::uint64_t found = CountSetFiles(set_dir);
  if (found < result.receipt.files) {
    result.check = SetCheck::CountMismatch;
    result.detail = "found " + std::to_string(found) + " files, receipt says " +
                    std::to_string(result.receipt.files);
    return result;
  }
  result.check = SetCheck::Ok;
  return result;
}

SetCheckResult VerifySetFull(const fs::path& set_dir, std::string_view expected_key,
                             const std::function<void(std::uint64_t, std::uint64_t)>& progress,
                             const std::function<bool()>& cancelled) {
  SetCheckResult result = CheckSetCheap(set_dir, expected_key);
  if (!result.ok()) return result;
  std::string manifest_hash;
  if (!Sha256File(set_dir / kManifestName, &manifest_hash) ||
      manifest_hash != result.receipt.manifest_sha256) {
    result.check = SetCheck::ManifestMismatch;
    result.detail = "manifest missing or not the receipt's";
    return result;
  }
  std::string manifest;
  if (!ReadSmallFile(set_dir / kManifestName, &manifest, 64u * 1024 * 1024)) {
    result.check = SetCheck::ManifestMismatch;
    result.detail = "manifest unreadable";
    return result;
  }
  std::vector<std::pair<std::string, std::string>> entries;
  std::istringstream in(manifest);
  for (std::string line; std::getline(in, line);) {
    const auto tab = line.find('\t');
    if (tab == std::string::npos || !IsHex64(std::string_view(line).substr(tab + 1))) {
      result.check = SetCheck::ManifestMismatch;
      result.detail = "malformed manifest line";
      return result;
    }
    entries.emplace_back(line.substr(0, tab), line.substr(tab + 1));
  }
  if (entries.size() != result.receipt.files) {
    result.check = SetCheck::ManifestMismatch;
    result.detail = "manifest lists a different number of files than the receipt";
    return result;
  }
  const std::uint64_t total = entries.size();
  const std::uint64_t step = std::max<std::uint64_t>(1, total / 100);
  for (std::uint64_t i = 0; i < total; ++i) {
    if (cancelled && cancelled()) {
      result.check = SetCheck::HashMismatch;
      result.detail = "cancelled";
      return result;
    }
    const auto& [name, want] = entries[i];
    // Names come from our own manifest, but a tampered one must not walk out.
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
        name.rfind("translated_", 0) != 0) {
      result.check = SetCheck::ManifestMismatch;
      result.detail = "manifest names a file outside the set";
      return result;
    }
    std::string got;
    if (!Sha256File(set_dir / name, &got) || got != want) {
      result.check = SetCheck::HashMismatch;
      result.detail = "file " + name + " is missing or changed";
      return result;
    }
    if (progress && (i % step == 0 || i + 1 == total)) progress(i + 1, total);
  }
  result.check = SetCheck::Ok;
  return result;
}

// --- active selector -------------------------------------------------------------

fs::path SetDirectory(const fs::path& store, std::string_view key) {
  return store / std::string(key);
}

std::string RenderActive(std::string_view key) {
  return "{\n \"schema\": \"" + std::string(kActiveSchema) + "\",\n \"set_key\": \"" +
         std::string(key) + "\"\n}\n";
}

std::string ReadActiveKey(const fs::path& store) {
  std::string text;
  if (!ReadSmallFile(store / kActiveName, &text, 4096)) return {};
  std::map<std::string, std::string> s;
  std::map<std::string, std::uint64_t> n;
  if (!ParseFlatJson(text, &s, &n) || !n.empty() || s.size() != 2) return {};
  if (s["schema"] != kActiveSchema || !IsSetKey(s["set_key"])) return {};
  return s["set_key"];
}

bool WriteActiveAtomic(const fs::path& store, std::string_view key, std::string* error) {
  const auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  if (!IsSetKey(key)) return fail("not a set key");
  const fs::path tmp = store / (std::string(kActiveName) + ".tmp");
  const std::string text = RenderActive(key);
#if defined(_WIN32)
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return fail("cannot write active.json.tmp");
    out << text;
    out.flush();
    if (!out) return fail("cannot write active.json.tmp");
  }
  if (!MoveFileExW(tmp.wstring().c_str(), (store / kActiveName).wstring().c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return fail("cannot replace active.json");
  return true;
#else
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return fail("cannot write active.json.tmp");
  std::size_t done = 0;
  while (done < text.size()) {
    const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
    if (n < 0) {
      ::close(fd);
      std::error_code ec;
      fs::remove(tmp, ec);
      return fail("cannot write active.json.tmp");
    }
    done += static_cast<std::size_t>(n);
  }
  const bool synced = ::fsync(fd) == 0;
  ::close(fd);
  std::error_code ec;
  if (!synced) {
    fs::remove(tmp, ec);
    return fail("cannot flush active.json.tmp");
  }
  fs::rename(tmp, store / kActiveName, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return fail("cannot replace active.json");
  }
  return true;
#endif
}

PreflightResult PreflightTranslationDir(std::string_view value,
                                        const fs::path& user_data_root,
                                        const PreflightInstall* install) {
  PreflightResult result;
  const auto refuse = [&](const char* sentence) {
    result.ok = false;
    result.message = sentence;
    return result;
  };
  static const char* kNotPrepared =
      "The graphics data for this device has not been prepared. Open the launcher and "
      "press Play to prepare it.";
  static const char* kDamaged =
      "The prepared graphics data is incomplete. Open the launcher and press Play to "
      "prepare it again.";
  static const char* kStale =
      "The prepared graphics data no longer matches this install (it was made for an "
      "earlier version). Open the launcher and press Play to prepare it again.";
  fs::path dir;
  if (value.find(kTranslationsPlaceholder) != std::string_view::npos) {
    // Launched without the GUI's own substitution: the active selector decides.
    if (user_data_root.empty()) return refuse(kNotPrepared);
    const std::string key = ReadActiveKey(user_data_root / kStoreDirName);
    if (key.empty()) return refuse(kNotPrepared);
    dir = SetDirectory(user_data_root / kStoreDirName, key);
  } else {
    dir = fs::path(std::string(value));
    if (dir.empty()) return refuse(kNotPrepared);
    if (dir.is_relative()) {
      if (user_data_root.empty()) return refuse(kNotPrepared);
      dir = user_data_root / dir;
    }
  }
  const SetCheckResult check = CheckSetCheap(dir.lexically_normal());
  if (check.ok()) {
    if (install) {
      const auto differs = [](const fs::path& file, const std::string& recorded) {
        if (file.empty()) return false;
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) return false;  // not shipped here: not compared
        std::string hex;
        return !Sha256File(file, &hex) || hex != recorded;
      };
      const Receipt& r = check.receipt;
      if (differs(install->recipe, r.inputs.recipe_sha256) ||
          differs(install->translator, r.inputs.translator_sha256) ||
          differs(install->game_material, r.inputs.game_data_sha256) ||
          install->sdk_identity != r.inputs.sdk_identity ||
          r.inputs.step_version != kStepVersion) {
        result.stale = true;
        return refuse(kStale);
      }
    }
    result.ok = true;
    result.set_dir = dir.lexically_normal();
    return result;
  }
  return refuse(check.check == SetCheck::MissingDir || check.check == SetCheck::MissingReceipt
                    ? kNotPrepared
                    : kDamaged);
}

// --- lock ------------------------------------------------------------------------

StoreLock::~StoreLock() { Release(); }

StoreLock::StoreLock(StoreLock&& other) noexcept : handle_(other.handle_) {
  other.handle_ = -1;
}

StoreLock& StoreLock::operator=(StoreLock&& other) noexcept {
  if (this != &other) {
    Release();
    handle_ = other.handle_;
    other.handle_ = -1;
  }
  return *this;
}

void StoreLock::Release() {
  if (handle_ < 0) return;
#if defined(_WIN32)
  CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
  ::close(static_cast<int>(handle_));  // closing drops the flock
#endif
  handle_ = -1;
}

bool StoreLock::Acquire(const fs::path& store, StoreLock* out, bool* busy, std::string* error) {
  if (busy) *busy = false;
  const auto fail = [&](const char* why) {
    if (error) *error = why;
    return false;
  };
  std::error_code ec;
  fs::create_directories(store, ec);
  if (ec) return fail("cannot create the store directory");
#if defined(_WIN32)
  HANDLE h = CreateFileW((store / kLockName).wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (busy) *busy = GetLastError() == ERROR_SHARING_VIOLATION;
    return fail("the store is in use");
  }
  out->Release();
  out->handle_ = reinterpret_cast<std::intptr_t>(h);
  return true;
#else
  ::chmod(store.c_str(), 0700);
  const int fd = ::open((store / kLockName).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) return fail("cannot open the store lock");
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    const bool would_block = errno == EWOULDBLOCK;
    ::close(fd);
    if (busy) *busy = would_block;
    return fail(would_block ? "another preparation is running" : "cannot lock the store");
  }
  out->Release();
  out->handle_ = fd;
  return true;
#endif
}

}  // namespace thps::native_translation
