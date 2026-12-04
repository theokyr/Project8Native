// guest_native_inflate's decoder (src/native_inflate.h) against reference streams: zlib raw deflate at every level and strategy, libdeflate
// at every level (when the container's libdeflate.a is linked), handcrafted invalid streams that must fall back to the title, and the
// title's gzip 1.2.4 table sizes for the fixed code (worked by hand from huft_build, including its `while (++j < z)` over-allocation).
#include "native_inflate.h"

#include <zlib.h>
#if defined(THPS_TEST_LIBDEFLATE)
#include <libdeflate.h>
#endif

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace ni = thps::native_inflate;
namespace {
int g_failures = 0;
#define CHECK(cond, ...)                                     \
  do {                                                       \
    if (!(cond)) {                                           \
      ++g_failures;                                          \
      std::fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
      std::fprintf(stderr, __VA_ARGS__);                     \
      std::fprintf(stderr, "\n");                            \
    }                                                        \
  } while (0)

std::vector<std::uint8_t> ZDeflate(const std::vector<std::uint8_t>& in, int level, int strategy, int mem_level) {
  z_stream s{};
  if (deflateInit2(&s, level, Z_DEFLATED, -15, mem_level, strategy) != Z_OK) return {};
  std::vector<std::uint8_t> out(deflateBound(&s, uLong(in.size())) + 64);
  s.next_in = const_cast<Bytef*>(in.data());
  s.avail_in = uInt(in.size());
  s.next_out = out.data();
  s.avail_out = uInt(out.size());
  const int ret = deflate(&s, Z_FINISH);
  out.resize(s.total_out);
  deflateEnd(&s);
  return ret == Z_STREAM_END ? out : std::vector<std::uint8_t>{};
}

// Data shaped like the title's files: text, structured binary (vertex-like floats, indices), runs, noise, and mixes of them.
std::vector<std::vector<std::uint8_t>> Corpus() {
  std::vector<std::vector<std::uint8_t>> c;
  std::mt19937 rng(0x7489u);
  const char* words[] = {"skater", "rail", "grind", "manual", "zone", "funpark", "inschool", "trick", "score", "combo", "{", "}", "=", "\n"};
  for (std::size_t size : {0u, 1u, 7u, 258u, 4096u, 32768u, 32769u, 65536u, 300000u, 1500000u}) {
    std::vector<std::uint8_t> text, bin, runs, noise, mix;
    while (text.size() < size) {
      const char* w = words[rng() % 14];
      text.insert(text.end(), w, w + std::strlen(w));
      text.push_back(' ');
    }
    text.resize(size);
    for (std::size_t i = 0; i < size; ++i) {
      const float f = float(i % 977) * 0.125f + float(rng() % 4);
      std::uint8_t b[4];
      std::memcpy(b, &f, 4);
      bin.push_back(b[i % 4]);
      runs.push_back(std::uint8_t((i / (1 + rng() % 300)) & 3));
      noise.push_back(std::uint8_t(rng()));
      mix.push_back((i / 4096) % 3 == 0 ? noise.back() : (i / 4096) % 3 == 1 ? text[i] : bin.back());
    }
    for (auto* v : {&text, &bin, &runs, &noise, &mix}) c.push_back(*v);
  }
  // Skewed symbol frequencies (long literal codes, many subtables) and long-distance matches.
  std::vector<std::uint8_t> skew;
  for (std::size_t i = 0; i < 400000; ++i) {
    unsigned v = 0;
    while (v < 255 && (rng() & 1u)) ++v;
    skew.push_back(std::uint8_t(v));
  }
  c.push_back(skew);
  std::vector<std::uint8_t> far(200000);
  for (std::size_t i = 0; i < far.size(); ++i) far[i] = i < 32768 ? std::uint8_t(rng()) : far[i - 32768 + (rng() % 3 == 0 ? 1 : 0)];
  c.push_back(far);
  return c;
}

struct Totals {
  int in_place_ok = 0, in_place_refused = 0;
  int streams = 0;
  std::uint32_t peak = 0;
  std::uint64_t blocks = 0;
} g_tot;

void CheckRoundTrip(const std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& z, const char* what) {
  ni::Output out;
  std::vector<std::uint32_t> trace;
  // Hints: exact, short (forces growth), zero.
  for (std::size_t hint : {data.size(), data.size() / 3, std::size_t(0)}) {
    trace.clear();
    const ni::Result r = ni::Inflate(z.data(), z.size(), hint, out, &trace);
    if (r.status == ni::Status::kHuftSpace || r.status == ni::Status::kHuftRecords) {
      std::printf("note: %s refused (%s, peak %u)\n", what, ni::StatusName(r.status), r.peak_huft_bytes);
      return;
    }
    CHECK(r.status == ni::Status::kOk, "%s hint %zu: status %s", what, hint, ni::StatusName(r.status));
    if (r.status != ni::Status::kOk) return;
    CHECK(r.out_bytes == data.size(), "%s: %u bytes, want %zu", what, r.out_bytes, data.size());
    CHECK(r.in_bytes == z.size(), "%s: consumed %u of %zu", what, r.in_bytes, z.size());
    CHECK(r.out_bytes == data.size() && std::memcmp(out.data.get(), data.data(), data.size()) == 0, "%s: bytes differ", what);
    if (hint == data.size()) {
      ++g_tot.streams;
      g_tot.blocks += r.blocks;
      g_tot.peak = std::max(g_tot.peak, r.peak_huft_bytes);
    }
  }
  // The title's layout: the compressed data at the tail of dst (src - dst = n - z). Stopping zlib at every 32 KB flush point must not
  // change the bytes; a refusal is the copy guard (a tail longer than the title's 0x12000-byte buffer could be copied).
  if (data.size() >= z.size()) {
    const ni::Result p = ni::Inflate(z.data(), z.size(), data.size(), out, nullptr, std::int64_t(data.size() - z.size()));
    if (p.status == ni::Status::kInPlaceCopy) {
      ++g_tot.in_place_refused;
    } else {
      CHECK(p.status == ni::Status::kOk && p.out_bytes == data.size() && std::memcmp(out.data.get(), data.data(), data.size()) == 0,
            "%s in place: %s", what, ni::StatusName(p.status));
      ++g_tot.in_place_ok;
    }
  }
  // Trailing garbage after the final block is not read.
  std::vector<std::uint8_t> tail = z;
  tail.insert(tail.end(), {0xFF, 0x13, 0x37});
  const ni::Result r = ni::Inflate(tail.data(), tail.size(), data.size(), out);
  CHECK(r.status == ni::Status::kOk && r.out_bytes == data.size() && r.in_bytes == z.size(), "%s + tail: %s", what, ni::StatusName(r.status));
  // Truncated: never ok.
  if (z.size() > 2) {
    const ni::Result t = ni::Inflate(z.data(), z.size() - 1, data.size(), out);
    CHECK(t.status != ni::Status::kOk || t.out_bytes == data.size(), "%s truncated decoded ok with %u bytes", what, t.out_bytes);
  }
}

// A bit writer for handcrafted streams.
struct Bits {
  std::vector<std::uint8_t> b;
  unsigned n = 0;
  void Put(std::uint32_t v, unsigned k) {
    for (unsigned i = 0; i < k; ++i, ++n) {
      if ((n & 7u) == 0u) b.push_back(0);
      b.back() |= std::uint8_t(((v >> i) & 1u) << (n & 7u));
    }
  }
};

void InvalidStreams() {
  ni::Output out;
  {  // BTYPE 3
    Bits w;
    w.Put(1, 1);
    w.Put(3, 2);
    w.Put(0, 16);
    CHECK(ni::Inflate(w.b.data(), w.b.size(), 16, out).status != ni::Status::kOk, "btype 3 accepted");
  }
  {  // stored block with NLEN != ~LEN
    const std::uint8_t s[] = {0x01, 0x05, 0x00, 0x00, 0x00, 'h', 'e', 'l', 'l', 'o'};
    CHECK(ni::Inflate(s, sizeof(s), 16, out).status == ni::Status::kZlib, "bad stored length accepted");
    const std::uint8_t ok[] = {0x01, 0x05, 0x00, 0xFA, 0xFF, 'h', 'e', 'l', 'l', 'o'};
    const ni::Result r = ni::Inflate(ok, sizeof(ok), 5, out);
    CHECK(r.status == ni::Status::kOk && r.out_bytes == 5 && std::memcmp(out.data.get(), "hello", 5) == 0, "stored block");
  }
  {  // dynamic block with HLIT = 287 (the title accepts it, zlib does not): our header scan refuses it first
    Bits w;
    w.Put(1, 1);
    w.Put(2, 2);
    w.Put(30, 5);
    w.Put(0, 5);
    w.Put(15, 4);
    for (int i = 0; i < 19; ++i) w.Put(4, 3);
    for (int i = 0; i < 40; ++i) w.Put(0, 8);
    CHECK(ni::Inflate(w.b.data(), w.b.size(), 64, out).status == ni::Status::kHeader, "HLIT 287 not refused");
  }
  {  // a code-16 repeat as the first length (the title repeats 0; zlib: invalid bit length repeat)
    Bits w;
    w.Put(1, 1);
    w.Put(2, 2);
    w.Put(0, 5);
    w.Put(0, 5);
    w.Put(0, 4);   // 4 precode lengths: symbols 16, 17, 18, 0
    w.Put(2, 3);   // 16: length 2
    w.Put(2, 3);   // 17
    w.Put(2, 3);   // 18
    w.Put(2, 3);   // 0
    // canonical (2-bit codes in symbol order 0, 16, 17, 18): 0 -> 00, 16 -> 01, 17 -> 10, 18 -> 11; send symbol 16 first (bits reversed)
    w.Put(0b10, 2);
    w.Put(0, 2);
    for (int i = 0; i < 40; ++i) w.Put(0, 8);
    CHECK(ni::Inflate(w.b.data(), w.b.size(), 64, out).status == ni::Status::kHeader, "leading repeat not refused");
  }
  {  // a distance past the output (the title would read its pooled window): zlib refuses it
    // fixed block: literal 'a' (0x61: code 0x30 + 0x61 = 0x91, 8 bits), then length 3 (code 257: 7 bits 0000001), distance code 1 (= 2,
    // 5 bits 00001), end of block (7 bits 0)
    Bits w;
    auto huff = [&](std::uint32_t code, unsigned len) {
      for (int i = int(len) - 1; i >= 0; --i) w.Put((code >> i) & 1u, 1);
    };
    w.Put(1, 1);
    w.Put(1, 2);
    huff(0x30 + 0x61, 8);
    huff(1, 7);
    huff(1, 5);
    huff(0, 7);
    CHECK(ni::Inflate(w.b.data(), w.b.size(), 16, out).status == ni::Status::kZlib, "distance too far accepted");
  }
  {  // random bytes: never a wrong "ok" (anything ok must be a full, self-consistent decode zlib's uncompress agrees with)
    std::mt19937 rng(17);
    int oks = 0;
    for (int t = 0; t < 2000; ++t) {
      std::vector<std::uint8_t> junk(64 + rng() % 512);
      for (auto& c : junk) c = std::uint8_t(rng());
      const ni::Result r = ni::Inflate(junk.data(), junk.size(), 1024, out);
      if (r.status != ni::Status::kOk) continue;
      ++oks;
      // Re-decode with plain zlib: identical bytes.
      z_stream s{};
      inflateInit2(&s, -15);
      std::vector<std::uint8_t> ref(r.out_bytes + 16);
      s.next_in = junk.data();
      s.avail_in = uInt(junk.size());
      s.next_out = ref.data();
      s.avail_out = uInt(ref.size());
      const int ret = inflate(&s, Z_FINISH);
      CHECK(ret == Z_STREAM_END && s.total_out == r.out_bytes && std::memcmp(ref.data(), out.data.get(), r.out_bytes) == 0,
            "junk %d decoded differently", t);
      inflateEnd(&s);
    }
    std::printf("junk: %d of 2000 random streams decode (all match zlib)\n", oks);
  }
}

void FixedSizes() {
  std::uint8_t l[288];
  std::memset(l, 8, 144);
  std::memset(l + 144, 9, 112);
  std::memset(l + 256, 7, 24);
  std::memset(l + 280, 8, 8);
  std::uint32_t e = 0, t = 0;
  // Root: k = 7 = z, f = 128 > 24 -> `while (++j < z)` leaves j = 8: a 256 + 1 table; 76 two-entry subtables (8-bit codes) and 28
  // four-entry ones (9-bit codes) at +1 each: 257 + 76 * 3 + 28 * 5 = 625 hufts in 105 tables.
  CHECK(ni::HuftSize(l, 288, 7, e, t) && e == 625u && t == 105u, "fixed literal: %u hufts / %u tables, want 625 / 105", e, t);
  std::uint8_t d[30];
  std::memset(d, 5, 30);
  CHECK(ni::HuftSize(d, 30, 5, e, t) && e == 33u && t == 1u, "fixed distance: %u / %u, want 33 / 1", e, t);
  std::uint8_t zero[30] = {};
  CHECK(ni::HuftSize(zero, 30, 6, e, t) && e == 0u && t == 0u, "all-zero code allocates");
  std::uint8_t over[4] = {1, 1, 1, 0};
  CHECK(!ni::HuftSize(over, 4, 6, e, t), "over-subscribed code sized");
  std::uint8_t one[30] = {1};
  CHECK(ni::HuftSize(one, 30, 6, e, t) && e == 3u && t == 1u, "single distance code: %u / %u", e, t);
}
}  // namespace

int main() {
  FixedSizes();
  InvalidStreams();
  const auto corpus = Corpus();
  const int strategies[] = {Z_DEFAULT_STRATEGY, Z_FILTERED, Z_HUFFMAN_ONLY, Z_RLE, Z_FIXED};
  char what[128];
  for (std::size_t i = 0; i < corpus.size(); ++i) {
    for (int level = 0; level <= 9; ++level)
      for (int strategy : strategies)
        for (int mem : {1, 8, 9}) {
          if (mem != 8 && level != 6 && level != 9) continue;
          const auto z = ZDeflate(corpus[i], level, strategy, mem);
          std::snprintf(what, sizeof(what), "zlib data %zu (%zu B) level %d strategy %d mem %d", i, corpus[i].size(), level, strategy, mem);
          CHECK(!z.empty() || corpus[i].empty(), "%s: deflate failed", what);
          if (!z.empty()) CheckRoundTrip(corpus[i], z, what);
        }
#if defined(THPS_TEST_LIBDEFLATE)
    for (int level = 0; level <= 12; ++level) {
      libdeflate_compressor* c = libdeflate_alloc_compressor(level);
      std::vector<std::uint8_t> z(libdeflate_deflate_compress_bound(c, corpus[i].size()));
      z.resize(libdeflate_deflate_compress(c, corpus[i].data(), corpus[i].size(), z.data(), z.size()));
      libdeflate_free_compressor(c);
      std::snprintf(what, sizeof(what), "libdeflate data %zu (%zu B) level %d", i, corpus[i].size(), level);
      CHECK(!z.empty(), "%s: compress failed", what);
      if (!z.empty()) CheckRoundTrip(corpus[i], z, what);
    }
#endif
  }
  std::printf("native_inflate: %d reference streams, %llu blocks, title huft peak %u of %u bytes; in place (tail layout) %d ok, %d "
              "refused by the copy guard; %d failures\n", g_tot.streams, static_cast<unsigned long long>(g_tot.blocks), g_tot.peak,
              ni::kHuftAreaBytes, g_tot.in_place_ok, g_tot.in_place_refused, g_failures);
  return g_failures == 0 ? 0 : 1;
}
