// A minimal PNG writer, so a mark capture needs no new dependency.
//
// Step 2 slice 1 captures the frame the native presenter actually presented: `RenderSession::render_pass` already
// resolves the target to RGBA8, so the only missing piece was encoding. The tree has no image writer linked, and
// pulling one in for a diagnostic would be a build change for a feature that must stay off the hot path. A PNG with
// **stored** deflate blocks needs no compressor at all - it is the format's own "no compression" mode - so this file is
// self-contained: chunk CRCs, the IHDR/IDAT/IEND trio, and per-scanline filter bytes.
//
// Deliberately minimal: 8-bit RGBA, no palette, no interlacing, one IDAT.
#ifndef THPS_PNG_WRITER_H_
#define THPS_PNG_WRITER_H_

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace thps::png {

inline std::uint32_t Crc32(const std::uint8_t* data, std::size_t length, std::uint32_t crc = 0xFFFFFFFFu) {
  static std::uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (std::uint32_t n = 0; n < 256; ++n) {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[n] = c;
    }
    ready = true;
  }
  for (std::size_t i = 0; i < length; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
  return crc;
}

inline void Put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  out.push_back(std::uint8_t(value >> 24));
  out.push_back(std::uint8_t(value >> 16));
  out.push_back(std::uint8_t(value >> 8));
  out.push_back(std::uint8_t(value));
}

inline void Chunk(std::vector<std::uint8_t>& out, const char type[4], const std::vector<std::uint8_t>& payload) {
  Put32(out, std::uint32_t(payload.size()));
  const std::size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), payload.begin(), payload.end());
  const std::uint32_t crc = Crc32(out.data() + start, out.size() - start) ^ 0xFFFFFFFFu;
  Put32(out, crc);
}

// Writes RGBA8 (row-major, top row first) to `path`. Returns false if the file cannot be written.
// `opaque` writes alpha 255: a screenshot of what the window shows, which never shows RT0's alpha. The title leaves alpha 0 on whole
// surfaces (the houses ground writes its shadow term there), and kept, a viewer drew them black - a "missing floor" (runs tour9/tour10).
inline bool WritePngRgba(const std::string& path, const std::uint8_t* rgba, std::uint32_t width,
                         std::uint32_t height, bool opaque = false) {
  if (rgba == nullptr || width == 0 || height == 0) return false;
  const std::size_t stride = std::size_t(width) * 4;
  // Raw scanlines, each prefixed with filter type 0 (none).
  std::vector<std::uint8_t> raw;
  raw.reserve((stride + 1) * height);
  for (std::uint32_t y = 0; y < height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgba + y * stride, rgba + y * stride + stride);
    if (opaque)
      for (std::size_t i = raw.size() - stride + 3; i < raw.size(); i += 4) raw[i] = 0xFF;
  }
  // zlib stream: 2-byte header, stored deflate blocks, Adler-32 of the uncompressed data.
  std::vector<std::uint8_t> zlib_data;
  zlib_data.push_back(0x78);
  zlib_data.push_back(0x01);
  std::size_t offset = 0;
  while (offset < raw.size()) {
    const std::size_t block = std::min<std::size_t>(65535, raw.size() - offset);
    const bool final = offset + block >= raw.size();
    zlib_data.push_back(final ? 1 : 0);
    zlib_data.push_back(std::uint8_t(block & 0xFF));
    zlib_data.push_back(std::uint8_t((block >> 8) & 0xFF));
    zlib_data.push_back(std::uint8_t((~block) & 0xFF));
    zlib_data.push_back(std::uint8_t(((~block) >> 8) & 0xFF));
    zlib_data.insert(zlib_data.end(), raw.begin() + offset, raw.begin() + offset + block);
    offset += block;
  }
  std::uint32_t a = 1, b = 0;
  for (std::uint8_t byte : raw) {
    a = (a + byte) % 65521u;
    b = (b + a) % 65521u;
  }
  Put32(zlib_data, (b << 16) | a);

  std::vector<std::uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::vector<std::uint8_t> ihdr;
  Put32(ihdr, width);
  Put32(ihdr, height);
  ihdr.push_back(8);  // bit depth
  ihdr.push_back(6);  // colour type: RGBA
  ihdr.push_back(0);  // compression
  ihdr.push_back(0);  // filter
  ihdr.push_back(0);  // interlace
  Chunk(out, "IHDR", ihdr);
  Chunk(out, "IDAT", zlib_data);
  Chunk(out, "IEND", {});

  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = std::fwrite(out.data(), 1, out.size(), file) == out.size();
  std::fclose(file);
  return ok;
}

}  // namespace thps::png

#endif  // THPS_PNG_WRITER_H_
