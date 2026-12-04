// See native_inflate.h. Pure host code: no guest memory, no runtime; linked by the player build and by native_inflate_test.
#include "native_inflate.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>

namespace thps::native_inflate {
namespace {

// One z_stream per thread (the title's job workers), reset per call.
struct ZStream {
  z_stream s{};
  bool ready = false;
  ~ZStream() {
    if (ready) inflateEnd(&s);
  }
};
thread_local ZStream t_z;

// LSB-first bit reader from a bit position; Need() fails at the end of the source.
struct BitReader {
  const std::uint8_t* p;
  std::size_t len;
  std::size_t next;
  std::uint64_t buf = 0;
  unsigned cnt = 0;
  BitReader(const std::uint8_t* src, std::size_t src_len, std::uint64_t bit) : p(src), len(src_len), next(std::size_t(bit >> 3)) {
    if ((bit & 7u) != 0u && Need(8)) Take(unsigned(bit & 7u));
  }
  bool Need(unsigned n) {
    while (cnt < n) {
      if (next >= len) return false;
      buf |= std::uint64_t(p[next++]) << cnt;
      cnt += 8;
    }
    return true;
  }
  std::uint32_t Take(unsigned n) {
    const std::uint32_t v = std::uint32_t(buf & ((std::uint64_t(1) << n) - 1u));
    buf >>= n;
    cnt -= n;
    return v;
  }
};

// The precode (code-length code, <= 7 bits): a 128-entry table of (symbol, length); length 0 = no code.
struct Precode {
  std::uint8_t sym[128];
  std::uint8_t len[128];
  bool Build(const std::uint8_t lengths[19]) {
    unsigned count[8] = {}, next[8] = {};
    for (unsigned s = 0; s < 19; ++s) count[lengths[s]]++;
    count[0] = 0;
    int left = 1;
    for (unsigned l = 1; l <= 7; ++l) {
      left <<= 1;
      left -= int(count[l]);
      if (left < 0) return false;   // over-subscribed
    }
    for (unsigned l = 1, code = 0; l <= 7; ++l) {
      code = (code + count[l - 1]) << 1;
      next[l] = code;
    }
    std::memset(len, 0, sizeof(len));
    for (unsigned s = 0; s < 19; ++s) {
      const unsigned l = lengths[s];
      if (l == 0u) continue;
      const unsigned code = next[l]++;
      unsigned rev = 0;
      for (unsigned b = 0; b < l; ++b) rev |= ((code >> b) & 1u) << (l - 1u - b);
      for (unsigned j = rev; j < 128u; j += 1u << l) {
        sym[j] = std::uint8_t(s);
        len[j] = std::uint8_t(l);
      }
    }
    return true;
  }
  // -1: no code here, or the source ended inside it.
  int Decode(BitReader& r) const {
    r.Need(7);   // may fall short at the source's end: the bits above cnt read as 0, and a code longer than cnt is refused
    const unsigned j = unsigned(r.buf & 0x7Fu), l = len[j];
    if (l == 0u || l > r.cnt) return -1;
    r.Take(l);
    return sym[j];
  }
};

constexpr std::uint8_t kBorder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct BlockTables {
  unsigned type = 0;     // BTYPE
  std::uint32_t bitlen_entries = 0, lit_entries = 0, lit_tables = 0, dist_entries = 0, dist_tables = 0;
};

struct FixedSizes {
  std::uint32_t lit_entries = 0, lit_tables = 0, dist_entries = 0, dist_tables = 0;
  FixedSizes() {
    std::uint8_t l[288];
    std::memset(l, 8, 144);
    std::memset(l + 144, 9, 112);
    std::memset(l + 256, 7, 24);
    std::memset(l + 280, 8, 8);
    HuftSize(l, 288, 7, lit_entries, lit_tables);       // sub_821E4F10: bl = 7
    std::uint8_t d[30];
    std::memset(d, 5, sizeof(d));
    HuftSize(d, 30, 5, dist_entries, dist_tables);      // bd = 5
  }
};

// The block header at `bit`: its type and, for a dynamic block, the title's table sizes. false: a header zlib would reject or that
// runs past the source.
bool ScanHeader(const std::uint8_t* src, std::size_t src_len, std::uint64_t bit, BlockTables& t) {
  static const FixedSizes fixed;
  BitReader r(src, src_len, bit);
  if (!r.Need(3)) return false;
  r.Take(1);   // BFINAL
  t.type = r.Take(2);
  if (t.type == 0u) return true;
  if (t.type == 1u) {
    t.lit_entries = fixed.lit_entries;
    t.lit_tables = fixed.lit_tables;
    t.dist_entries = fixed.dist_entries;
    t.dist_tables = fixed.dist_tables;
    return true;
  }
  if (t.type != 2u) return false;
  if (!r.Need(14)) return false;
  const unsigned nlen = 257u + r.Take(5), ndist = 1u + r.Take(5), ncode = 4u + r.Take(4);
  if (nlen > 286u || ndist > 30u) return false;   // zlib: "too many length or distance symbols"
  std::uint8_t pre[19] = {};
  for (unsigned i = 0; i < ncode; ++i) {
    if (!r.Need(3)) return false;
    pre[kBorder[i]] = std::uint8_t(r.Take(3));
  }
  std::uint32_t tables = 0;
  if (!HuftSize(pre, 19, 7, t.bitlen_entries, tables)) return false;
  Precode code;
  if (!code.Build(pre)) return false;
  std::uint8_t lens[286 + 30] = {};
  const unsigned n = nlen + ndist;
  for (unsigned i = 0; i < n;) {
    const int sym = code.Decode(r);
    if (sym < 0) return false;
    if (sym < 16) {
      lens[i++] = std::uint8_t(sym);
      continue;
    }
    unsigned rep = 0;
    std::uint8_t value = 0;
    if (sym == 16) {
      if (i == 0u || !r.Need(2)) return false;   // zlib: "invalid bit length repeat" (the title repeats 0)
      rep = 3u + r.Take(2);
      value = lens[i - 1];
    } else if (sym == 17) {
      if (!r.Need(3)) return false;
      rep = 3u + r.Take(3);
    } else {
      if (!r.Need(7)) return false;
      rep = 11u + r.Take(7);
    }
    if (i + rep > n) return false;
    std::memset(lens + i, value, rep);
    i += rep;
  }
  if (lens[256] == 0u) return false;   // zlib: "invalid code -- missing end-of-block"
  if (!HuftSize(lens, nlen, 9, t.lit_entries, t.lit_tables)) return false;
  if (!HuftSize(lens + nlen, ndist, 6, t.dist_entries, t.dist_tables)) return false;
  return true;
}

bool Grow(Output& out, std::size_t used, std::size_t want) {
  if (want > kMaxOutput) return false;
  std::size_t cap = std::max<std::size_t>(out.capacity, 4096);
  while (cap < want) cap *= 2;
  cap = std::min(cap, kMaxOutput);
  if (cap < want) return false;
  std::unique_ptr<std::uint8_t[]> data(new std::uint8_t[cap]);
  if (used != 0u) std::memcpy(data.get(), out.data.get(), used);
  out.data = std::move(data);
  out.capacity = cap;
  return true;
}

}  // namespace

const char* StatusName(Status s) {
  switch (s) {
    case Status::kOk: return "ok";
    case Status::kZlib: return "zlib";
    case Status::kHeader: return "header";
    case Status::kHuftSpace: return "huft_space";
    case Status::kHuftRecords: return "huft_records";
    case Status::kTooLarge: return "too_large";
    case Status::kInPlaceCopy: return "in_place_copy";
    default: return "?";
  }
}

// gzip 1.2.4 huft_build (the title's sub_821E44F8), table sizing only. Kept statement for statement so the allocation matches,
// including `while (++j < z)` without later versions' `if (j < z)` guard (a table one bit wider than needed when k - w already equals z).
bool HuftSize(const std::uint8_t* b, unsigned n, unsigned bits, std::uint32_t& entries, std::uint32_t& tables) {
  entries = 0;
  tables = 0;
  unsigned c[17] = {};
  for (unsigned q = 0; q < n; ++q) {
    if (b[q] > 16u) return false;
    c[b[q]]++;
  }
  if (c[0] == n) return true;   // null input: no table
  int l = int(bits);
  unsigned j;
  for (j = 1; j <= 16u; ++j)
    if (c[j]) break;
  int k = int(j);   // minimum code length
  if (unsigned(l) < j) l = int(j);
  unsigned i;
  for (i = 16; i; --i)
    if (c[i]) break;
  const int g = int(i);   // maximum code length
  if (unsigned(l) > i) l = int(i);
  int y;
  for (y = 1 << j; j < i; ++j, y <<= 1)
    if ((y -= int(c[j])) < 0) return false;
  if ((y -= int(c[i])) < 0) return false;
  c[i] += unsigned(y);   // dummy codes fill an incomplete code

  unsigned x[17] = {};
  unsigned code = 0;
  int h = -1, w = -l;
  unsigned z = 0;
  for (; k <= g; ++k) {
    unsigned a = c[k];
    while (a--) {
      while (k > w + l) {
        ++h;
        w += l;
        z = unsigned(g - w) > unsigned(l) ? unsigned(l) : unsigned(g - w);
        unsigned f = 1u << (j = unsigned(k - w));
        if (f > a + 1u) {
          f -= a + 1u;
          const unsigned* xp = c + k;
          while (++j < z) {
            if ((f <<= 1) <= *++xp) break;
            f -= *xp;
          }
        }
        z = 1u << j;
        entries += z + 1u;
        ++tables;
        if (h) x[h] = code;
      }
      for (j = 1u << (k - 1); code & j; j >>= 1) code ^= j;
      code ^= j;
      while ((code & ((1u << w) - 1u)) != x[h]) {
        --h;
        w -= l;
      }
    }
  }
  return true;
}

Result Inflate(const std::uint8_t* src, std::size_t src_len, std::size_t size_hint, Output& out, std::vector<std::uint32_t>* trace,
               std::int64_t in_place_gap) {
  Result r;
  z_stream& s = t_z.s;
  if (!t_z.ready) {
    std::memset(&s, 0, sizeof(s));
    if (inflateInit2(&s, -15) != Z_OK) {
      r.status = Status::kZlib;
      return r;
    }
    t_z.ready = true;
  } else {
    inflateReset(&s);
  }
  if (out.capacity < std::max<std::size_t>(size_hint, 1) && !Grow(out, 0, std::max<std::size_t>(size_hint, 1))) {
    r.status = Status::kTooLarge;
    return r;
  }
  src_len = std::min<std::size_t>(src_len, 0xFFFFFFFFu);
  s.next_in = const_cast<Bytef*>(src);
  s.avail_in = uInt(src_len);
  s.next_out = out.data.get();
  std::uint64_t header_bit = 0;
  // The title's in-place copy at a flush with `end` bytes out and zlib at input bit `bit`: its inptr is in [bit / 8 rounded up, + 3].
  bool copied = in_place_gap < 0;
  const auto in_place_ok = [&](std::uint64_t end, std::uint64_t bit, bool exact) {
    if (copied) return true;
    const std::uint64_t lo = (bit + 7u) / 8u, hi = lo + (exact ? 0u : 3u), gap = std::uint64_t(in_place_gap);
    if (end <= gap + lo) return true;                     // no copy here whatever the lookahead
    if (hi > src_len || src_len - lo > kInPlaceCopyBytes) return false;   // a copy that could overrun the buffer or the source
    if (end > gap + hi) copied = true;                    // the copy surely happened here; later flushes test nothing
    return true;
  };
  const auto boundary_out = [&](std::size_t used) {       // the next 32 KB flush (in place only), else the buffer's end
    std::size_t cap = out.capacity - used;
    if (!copied) cap = std::min<std::size_t>(cap, (used / 32768u + 1u) * 32768u - used);
    return uInt(std::min<std::size_t>(cap, 0xFFFFFFFFu));
  };
  s.avail_out = boundary_out(0);
  for (;;) {
    // The next block's header: the title's tables for it, before zlib decodes it.
    BlockTables t;
    if (!ScanHeader(src, src_len, header_bit, t)) {
      r.status = Status::kHeader;
      return r;
    }
    ++r.blocks;
    if (t.type != 0u) {
      const std::uint32_t peak = (t.lit_entries + t.dist_entries) * 8u;
      r.peak_huft_bytes = std::max({r.peak_huft_bytes, peak, t.bitlen_entries * 8u});
      if (trace) {
        if (t.type == 2u) trace->push_back(t.bitlen_entries * 8u);
        trace->push_back(t.lit_entries * 8u);
        trace->push_back(peak);
      }
      if (peak > kHuftAreaBytes || t.bitlen_entries * 8u > kHuftAreaBytes) {
        r.status = Status::kHuftSpace;
        return r;
      }
      if (t.lit_tables + t.dist_tables > kHuftRecords) {
        r.status = Status::kHuftRecords;
        return r;
      }
    }
    int ret;
    for (;;) {
      ret = inflate(&s, Z_BLOCK);
      // After the final block's end zlib still stops at TYPE (data_type 64 + 128); the next call ends the stream.
      if (ret == Z_OK && (s.data_type & 192) == 192) ret = inflate(&s, Z_BLOCK);
      if (ret == Z_STREAM_END) break;
      if (ret != Z_OK && ret != Z_BUF_ERROR) {
        r.status = Status::kZlib;
        return r;
      }
      if (s.avail_out == 0u) {
        const std::size_t used = s.total_out;
        if (!copied && used % 32768u == 0u) {   // a title flush point: zlib holds < 8 bits, all of the last symbol consumed
          const unsigned held = unsigned(s.data_type) & 63u;
          if (held >= 8u || !in_place_ok(used, std::uint64_t(s.total_in) * 8u - held, false)) {
            r.status = Status::kInPlaceCopy;
            return r;
          }
        }
        if (used >= out.capacity && !Grow(out, used, used + std::max<std::size_t>(used, 65536))) {
          r.status = Status::kTooLarge;
          return r;
        }
        s.next_out = out.data.get() + used;
        s.avail_out = boundary_out(used);
        if (s.data_type & 128) break;   // stopped at the block boundary with the output full
        continue;
      }
      if (s.data_type & 128) break;     // the end of this block: the next header follows
      if (ret == Z_BUF_ERROR || s.avail_in == 0u) {
        r.status = Status::kZlib;       // ran out of source inside the stream
        return r;
      }
    }
    if (ret == Z_STREAM_END) break;
    const unsigned held = unsigned(s.data_type) & 63u;   // bits zlib holds from the last bytes it took
    if (held >= 8u) {
      r.status = Status::kHeader;
      return r;
    }
    header_bit = std::uint64_t(s.total_in) * 8u - held;
  }
  r.out_bytes = std::uint32_t(s.total_out);
  r.in_bytes = std::uint32_t(s.total_in);
  // The final flush (after the title undoes its lookahead: inptr = the bytes holding the stream's bits).
  if (r.out_bytes % 32768u != 0u && !in_place_ok(r.out_bytes, std::uint64_t(s.total_in) * 8u, true)) r.status = Status::kInPlaceCopy;
  return r;
}

}  // namespace thps::native_inflate
