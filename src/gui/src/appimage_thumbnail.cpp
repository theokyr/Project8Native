#include "appimage_thumbnail.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

#if defined(__linux__)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps {
namespace {

namespace fs = std::filesystem;

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc = 0) {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t n = 0; n < 256; ++n) {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[n] = c;
    }
    return t;
  }();
  crc = ~crc;
  for (std::size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

void PutBe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 24));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

std::uint32_t GetBe32(const std::uint8_t* p) {
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}

bool ReadFile(const fs::path& path, std::vector<std::uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}

// Same bytes already there: leave the file (and its mtime) alone. Otherwise a private temporary
// beside it, renamed over: a reader never sees half a PNG.
bool WriteIfChanged(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
  std::vector<std::uint8_t> existing;
  if (ReadFile(path, existing) && existing == bytes) return false;
  const fs::path part = path.string() + ".p8n-part";
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if (!out) return false;
  }
  std::error_code ec;
  fs::permissions(part, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
  fs::rename(part, path, ec);
  if (ec) {
    fs::remove(part, ec);
    return false;
  }
  return true;
}

}  // namespace

std::string FileUriForThumbnail(const fs::path& absolute_path) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string uri = "file://";
  for (const unsigned char c : absolute_path.string()) {
    const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                      std::strchr("-._~!$&'()*+,;=:@/", c) != nullptr;
    if (keep && c != '\0') {
      uri.push_back(static_cast<char>(c));
    } else {
      uri.push_back('%');
      uri.push_back(kHex[c >> 4]);
      uri.push_back(kHex[c & 15]);
    }
  }
  return uri;
}

std::string Md5Hex(std::string_view bytes) {
  static constexpr std::uint32_t kS[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                           5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                           4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                           6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  static constexpr std::uint32_t kK[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  std::vector<std::uint8_t> msg(bytes.begin(), bytes.end());
  const std::uint64_t bit_length = std::uint64_t(bytes.size()) * 8;
  msg.push_back(0x80);
  while (msg.size() % 64 != 56) msg.push_back(0);
  for (int i = 0; i < 8; ++i) msg.push_back(static_cast<std::uint8_t>(bit_length >> (8 * i)));
  std::uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  for (std::size_t block = 0; block < msg.size(); block += 64) {
    std::uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
      const std::uint8_t* p = &msg[block + 4 * i];
      m[i] = std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
             (std::uint32_t(p[3]) << 24);
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; ++i) {
      std::uint32_t f;
      int g;
      if (i < 16) {
        f = (b & c) | (~b & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        g = (7 * i) % 16;
      }
      const std::uint32_t rotated = a + f + kK[i] + m[g];
      a = d;
      d = c;
      c = b;
      b = b + ((rotated << kS[i]) | (rotated >> (32 - kS[i])));
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  for (const std::uint32_t word : h) {
    for (int i = 0; i < 4; ++i) {
      const std::uint8_t byte = static_cast<std::uint8_t>(word >> (8 * i));
      out.push_back(kHex[byte >> 4]);
      out.push_back(kHex[byte & 15]);
    }
  }
  return out;
}

std::vector<std::uint8_t> PngWithText(const std::vector<std::uint8_t>& png,
                                      const std::vector<std::pair<std::string, std::string>>& text) {
  static constexpr std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  // Signature, then IHDR: length 13, type, 13 bytes, CRC.
  constexpr std::size_t kIhdrEnd = 8 + 4 + 4 + 13 + 4;
  if (png.size() < kIhdrEnd || std::memcmp(png.data(), kSignature, 8) != 0 ||
      GetBe32(&png[8]) != 13 || std::memcmp(&png[12], "IHDR", 4) != 0) {
    return {};
  }
  std::vector<std::uint8_t> out(png.begin(), png.begin() + kIhdrEnd);
  for (const auto& [key, value] : text) {
    std::vector<std::uint8_t> chunk = {'t', 'E', 'X', 't'};
    chunk.insert(chunk.end(), key.begin(), key.end());
    chunk.push_back(0);
    chunk.insert(chunk.end(), value.begin(), value.end());
    PutBe32(out, static_cast<std::uint32_t>(chunk.size() - 4));
    out.insert(out.end(), chunk.begin(), chunk.end());
    PutBe32(out, Crc32(chunk.data(), chunk.size()));
  }
  out.insert(out.end(), png.begin() + kIhdrEnd, png.end());
  return out;
}

int WriteAppImageThumbnails(const fs::path& appimage, const fs::path& thumbnail_root,
                            const AppImageThumbnailSources& sources) {
#if defined(__linux__)
  std::error_code ec;
  const fs::path file = fs::canonical(appimage, ec);
  if (ec) return 0;
  struct stat st {};
  if (::stat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return 0;
  const std::string uri = FileUriForThumbnail(file);
  const std::string name = Md5Hex(uri) + ".png";
  const std::vector<std::pair<std::string, std::string>> text = {
      {"Thumb::URI", uri},
      {"Thumb::MTime", std::to_string(static_cast<long long>(st.st_mtime))},
      {"Thumb::Size", std::to_string(static_cast<unsigned long long>(st.st_size))},
      {"Software", "Project 8 Native"},
  };
  struct Pool {
    const char* dir;
    const fs::path* source;
  };
  const Pool pools[] = {{"normal", &sources.normal},
                        {"large", &sources.large},
                        {"x-large", &sources.large},
                        {"xx-large", &sources.large}};
  int written = 0;
  for (const Pool& pool : pools) {
    std::vector<std::uint8_t> png;
    if (!ReadFile(*pool.source, png)) continue;
    const std::vector<std::uint8_t> tagged = PngWithText(png, text);
    if (tagged.empty()) continue;
    const fs::path dir = thumbnail_root / pool.dir;
    fs::create_directories(dir, ec);
    if (ec) continue;
    // The cache is private (the standard: 0700 directories, 0600 files).
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (WriteIfChanged(dir / name, tagged)) ++written;
  }
  return written;
#else
  (void)appimage;
  (void)thumbnail_root;
  (void)sources;
  return 0;
#endif
}

void WriteOwnAppImageThumbnails(const fs::path& program_dir) {
#if defined(__linux__)
  const char* appimage = std::getenv("APPIMAGE");
  if (!appimage || !*appimage) return;
  fs::path root;
  if (const char* cache = std::getenv("XDG_CACHE_HOME"); cache && *cache == '/') {
    root = fs::path(cache) / "thumbnails";
  } else if (const char* home = std::getenv("HOME"); home && *home == '/') {
    root = fs::path(home) / ".cache" / "thumbnails";
  } else {
    return;
  }
  AppImageThumbnailSources sources;
  sources.normal = program_dir / "assets" / "ui" / "icons" / "project-mark-128.png";
  sources.large = program_dir / "install" / "icon.png";
  WriteAppImageThumbnails(appimage, root, sources);
#else
  (void)program_dir;
#endif
}

}  // namespace thps
