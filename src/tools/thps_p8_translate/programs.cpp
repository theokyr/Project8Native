#include "programs.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <tuple>

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace thp8::programs {
namespace {

constexpr uint32_t kFloat1 = 0x2C83A4, kFloat2 = 0x2C23A5, kFloat3 = 0x2A23B9, kFloat4 = 0x1A23A6, kD3dColor = 0x182886,
                   kUByte4 = 0x1A2286, kHend3n = 0x2A2190, kUdhen3n = 0x2A2091, kFloat16x2 = 0x2C235F, kFloat16x4 = 0x1A2360;

uint32_t TypeSize(uint32_t t) {
  switch (t) {
    case kFloat1: return 4;
    case kFloat2: return 8;
    case kFloat3: return 12;
    case kFloat4: return 16;
    case kHend3n: case kUdhen3n: case kUByte4: case kD3dColor: case kFloat16x2: return 4;
    case kFloat16x4: return 8;
  }
  return 0;
}

// (stream, offset bytes, D3DDECLTYPE, usage, usage index)
struct Element { uint32_t stream, offset, type, usage, index; };
using Declaration = std::vector<Element>;
using Strides = std::array<uint32_t, 16>;  // bytes per stream; 0 = unset (Python: dict / defaultdict(int))

struct CatalogueEntry {
  Declaration decl;
  bool has_seen = false;
  Strides seen{};
};

// sub_82374520's pre-built flags words, in the title's order (title_vertex_declarations.PREBUILT) and the 9 beyond it that the disc's
// mesh records carry (MESH_FLAGS).
constexpr uint32_t kPrebuilt[] = {
    0x204FE, 0xA04FE, 0x2A04FE, 0xAA04FE, 0x2AA04FE, 0xAAA04FE, 0x2AAA04FE, 0xAAAA04FE, 0x205FE, 0xA05FE, 0x2A05FE, 0xAA05FE,
    0x2AA05FE, 0xAAA05FE, 0x2AAA05FE, 0xAAAA05FE, 0x208FE, 0xA08FE, 0x2A08FE, 0xAA08FE, 0x2AA08FE, 0xAAA08FE, 0x2AAA08FE,
    0xAAAA08FE, 0x20478, 0xA0478, 0x2A0478, 0xAA0478, 0x2AA0478, 0xAAA0478, 0x2AAA0478, 0xAAAA0478, 0x20458, 0xA0458, 0x2A0458,
    0xAA0458, 0x2AA0458, 0xAAA0458, 0x2AAA0458, 0xAAAA0458, 0x20050, 0xA0050, 0x2A0050, 0xAA0050, 0x20448, 0x0, 0x10, 0x8, 0x18,
    0x20018, 0x20048, 0x20448, 0x20010, 0x20000, 0x20418, 0x20518, 0xA0518, 0x2A0518, 0x20558, 0xA0558, 0x2A0558, 0x28, 0x38,
    0x30478, 0x2A0578, 0x2AAA05FE, 0x838, 0xAAA0878, 0x20078, 0xA0078, 0x2A0078, 0xAA0078, 0x2AA0078, 0xAAA0078, 0x2AAA0078, 0x1,
    0x11, 0x20001, 0xA0001, 0x2A0001, 0xAA0001, 0x20011, 0xA0011, 0x2A0011, 0xAA0011, 0x30001, 0xA020478, 0xA0A0478, 0xA2A0478,
    0xA820478, 0xA820878, 0xA8A0478, 0xA220478, 0xA2A0478, 0xA820878, 0xA8A0478, 0xA220478, 0x80478, 0x280478, 0x280478,
    0xAA20478, 0xA280878, 0xAA80878, 0xA020878, 0xA2A0878, 0xA820078, 0xA280078, 0xA020078, 0xAA80078, 0xA2A0078, 0xA0208FE,
    0x20011, 0x20019, 0x20011, 0x20019};
constexpr uint32_t kMeshFlags[] = {0x0A800878, 0x02A80478, 0x02AA1478, 0x00220478, 0x02AA0CFE, 0x008A0478, 0x0A2A08FE, 0x022A05FE, 0x00000438};

// sub_823739E8: the declaration a flags word builds.
Declaration Elements(uint32_t flags) {
  Declaration out;
  uint32_t stream = 0, offset = 0;
  for (uint32_t k = 0; k < ((flags >> 12) & 3) + 1; ++k) {
    const uint32_t t = (flags & 1) ? kFloat4 : kFloat3;
    out.push_back({0, offset, t, 0, k});
    offset += TypeSize(t);
  }
  if (flags & 8) {
    const uint32_t t = (flags & 0x28) == 0x28 ? kHend3n : kFloat3;
    out.push_back({0, offset, t, 3, 0});
    offset += TypeSize(t);
  }
  for (uint32_t k = 0; k < ((flags >> 10) & 3); ++k) { out.push_back({0, offset, kHend3n, 7, k}); offset += 4; }
  for (uint32_t k = 0; k < ((flags >> 8) & 3); ++k) { out.push_back({0, offset, kHend3n, 6, k}); offset += 4; }
  if (flags & 0x80) {
    stream = 1;
    offset = 0;
  } else {
    if (flags & 2) { out.push_back({0, offset, kUdhen3n, 1, 0}); offset += 4; }
    if (flags & 4) { out.push_back({0, offset, kUByte4, 2, 0}); offset += 4; }
  }
  if (flags & 0x10) { out.push_back({stream, offset, kD3dColor, 10, 0}); offset += 4; }
  uint32_t sets = (flags >> 16) & 0xFFFF, k = 0;
  while (sets) {
    const uint32_t c = sets & 3;
    if (c) {
      uint32_t t;
      if (flags & 0x40) t = c <= 2 ? kFloat16x2 : kFloat16x4;
      else t = c == 1 ? kFloat1 : c == 2 ? kFloat2 : kFloat3;
      out.push_back({stream, offset, t, 5, k});
      offset += TypeSize(t);
    }
    sets >>= 2;
    ++k;
  }
  return out;
}

Strides DeclStrides(const Declaration& decl) {
  Strides size{};
  for (const auto& e : decl) size[e.stream] = std::max(size[e.stream], e.offset + TypeSize(e.type));
  return size;
}

std::vector<CatalogueEntry> Catalogue() {
  std::vector<CatalogueEntry> out;
  std::set<uint32_t> flags(std::begin(kPrebuilt), std::end(kPrebuilt));
  flags.insert(std::begin(kMeshFlags), std::end(kMeshFlags));
  for (uint32_t f : flags) out.push_back({Elements(f), false, {}});
  const Declaration sprite = {{0, 0, kFloat4, 0, 0}, {0, 16, kD3dColor, 10, 0}, {0, 20, kFloat2, 5, 0}};
  Declaration sprite3 = sprite;
  sprite3.push_back({1, 0, kFloat4, 5, 1});
  sprite3.push_back({1, 16, kFloat4, 5, 2});
  sprite3.push_back({1, 32, kFloat4, 5, 3});
  Declaration three, half = {{0, 0, kFloat16x4, 0, 0}}, stat = {{0, 0, kFloat2, 0, 0}, {1, 0, kFloat2, 0, 1}};
  for (uint32_t s = 0; s < 3; ++s) three.push_back({s, 0, kFloat2, 0, s});
  Strides s0{}; s0[0] = 32;
  Strides s1{}; s1[0] = 32; s1[1] = 48;
  out.push_back({sprite, false, {}});
  out.push_back({sprite, true, s0});
  out.push_back({sprite3, false, {}});
  out.push_back({sprite3, true, s1});
  out.push_back({three, false, {}});
  out.push_back({half, false, {}});
  out.push_back({stat, false, {}});
  return out;
}

// ---- vertex_declaration_patch.py ------------------------------------------------------------------------------------------------

constexpr uint32_t kComponentMasks[8] = {0xE000, 0x1C00, 0x0380, 0x0070, 0x0008, 0x000A, 0x0008, 0x000E};

inline uint32_t Rotl(uint32_t x, unsigned n) { return n ? (x << n) | (x >> (32 - n)) : x; }

uint32_t FormatDwords(uint32_t fmt) {
  switch (fmt) {
    case 26: case 32: case 34: case 37: return 2;
    case 35: case 38: return 4;
    case 57: return 3;
    default: return 1;  // 6, 7, 10, 16, 17, 25, 31, 33, 36 and the dict's default
  }
}

constexpr uint32_t kNone = 0xFFFFFFFFu;

// The 16-bit component-select word from a D3DDECLTYPE (kNone: an element the declaration lacks).
uint32_t TypeSelects(uint32_t decl_type, uint32_t garbage) {
  uint32_t r9 = garbage & 0xF;
  if (decl_type == kNone) return (r9 | 37456u) & 0xFFFF;
  const uint32_t r10 = decl_type;
  uint32_t r31 = Rotl(r10, 16) & 0x7;
  uint32_t r8 = Rotl(r10, 22) & 0x38;
  const uint32_t r21 = Rotl(r10, 13) & 0x7;
  r8 |= r31;
  r31 = r10 & 0xFC00;
  r8 = Rotl(r8, 3) & 0xFFFFFFF8u;
  const uint32_t r20 = r10 & 0xC0;
  r8 |= r21;
  r8 = Rotl(r8, 1) & 0xFFFFFFFEu;
  r8 |= r31;
  r8 = Rotl(r8, 3) & 0xFFFFFFF8u;
  r9 = (r8 | r9) & 0xFFFF;
  if (r20 == 64) {
    const uint32_t table[4][3] = {{0xE000, 24576, 8192}, {0x1C00, 3072, 1024}, {0x380, 384, 128}, {0x70, 48, 16}};
    for (const auto& t : table)
      if ((r9 & t[0]) <= t[1]) r9 = ((r9 & t[0]) ^ t[2]) | (r9 & (0xFFFFu & ~t[0]));
  }
  return r9;
}

uint32_t Fold(uint32_t v, int shifts) {
  uint32_t r = v;
  for (int i = 0; i < shifts; ++i) r = (Rotl(r, 29) & 0x1FFFFFFFu) | v;
  return r;
}

uint32_t RewriteSwizzle(uint32_t d1, uint32_t selects) {
  const uint32_t m = (selects | 14) & 0xFFFF;
  uint32_t r10 = d1;
  uint32_t r11 = kComponentMasks[(Rotl(r10, 1) & 0xE) >> 1] & m;
  r11 = Fold(r11, 4);
  r10 = (Rotl(r11, 31) & 0x7) | (r10 & ~0x7u);
  uint32_t r9 = r10;
  r11 = kComponentMasks[(Rotl(r9, 30) & 0xE) >> 1] & m;
  uint32_t r31 = Rotl(r11, 2) & 0xFFFFFFFCu;
  r11 = Fold(r11, 3);
  r11 = Rotl(r11, 31) & 0x7FFFFFFFu;
  r10 = (r9 & 0xFFFFFFC7u) | ((r11 | r31) & 0x38);
  r11 = kComponentMasks[(Rotl(r10, 27) & 0xE) >> 1] & m;
  uint32_t r9b = Rotl(r11, 29) & 0x1FFFFFFFu;
  r31 = Rotl(r11, 3) & 0xFFFFFFF8u;
  r9b |= r11;
  r31 |= r11;
  r9b = Rotl(r9b, 29) & 0x1FFFFFFFu;
  r31 = Rotl(r31, 2) & 0xFFFFFFFCu;
  r11 = r9b | r11;
  r11 = Rotl(r11, 31) & 0x7FFFFFFFu;
  r9 = (r10 & 0xFFFFFE3Fu) | ((r11 | r31) & 0x1C0);
  r11 = kComponentMasks[(Rotl(r9, 24) & 0xE) >> 1] & m;
  uint32_t r10b = Rotl(r11, 3) & 0xFFFFFFF8u;
  r31 = Rotl(r11, 29) & 0x1FFFFFFFu;
  r10b |= r11;
  r31 |= r11;
  r10b = Rotl(r10b, 3) & 0xFFFFFFF8u;
  r31 = Rotl(r31, 31) & 0x7FFFFFFFu;
  r11 = r10b | r11;
  r11 = Rotl(r11, 2) & 0xFFFFFFFCu;
  r11 |= r31;
  return (r9 & 0xFFFFF1FFu) | (r11 & 0xE00);
}

struct Fetch { uint32_t w[3]; };

uint32_t SlotOf(uint32_t d0) { return ((d0 >> 20) & 0x1F) * 3 + ((d0 >> 25) & 3); }
uint32_t OffsetOf(uint32_t d2) { return (d2 >> 8) & 0x7FFFFF; }
uint32_t WithSlot(uint32_t d0, uint32_t slot) { return (d0 & ~0x07F00000u) | ((slot / 3) << 20) | ((slot % 3) << 25); }

struct PatchElement { bool present = false; uint32_t stream = 0, offset = 0, fmt = 0, flags = 0; };

// groups: lists of positions into `fetches` that sort and merge together.
Words Patch(const Words& libw, const std::vector<uint32_t>& fetches, const std::vector<PatchElement>& elements,
            const Strides& strides, const std::vector<std::vector<uint32_t>>& groups, const std::vector<uint32_t>& decl_types) {
  Words words = libw;
  std::vector<Fetch> patched;
  patched.reserve(fetches.size());
  for (size_t i = 0; i < fetches.size(); ++i) {
    const uint32_t f = fetches[i];
    const uint32_t d0 = libw[f], d1 = libw[f + 1], d2 = libw[f + 2];
    const PatchElement& e = elements[i];
    uint32_t stream = 0, offset = 0, fmt = 6, flags = 0;
    if (e.present) { stream = e.stream; offset = e.offset; fmt = e.fmt; flags = e.flags; }
    const uint32_t n0 = WithSlot(d0, 95 - stream) & ~0x38000000u;
    uint32_t n1 = (d1 & 0xBFC0CFFFu) | (fmt << 16) | flags;
    const uint32_t n2 = (d2 & 0x80000000u) | (offset << 8) | strides[stream];
    n1 = (n1 & ~0xFFFu) | (RewriteSwizzle(d1, TypeSelects(e.present ? decl_types[i] : kNone, 0)) & 0xFFF);
    patched.push_back({{n0, n1, n2}});
  }
  for (size_t i = 0; i < fetches.size(); ++i)
    for (int k = 0; k < 3; ++k) words[fetches[i] + k] = patched[i].w[k];
  for (const auto& group : groups) {
    std::vector<Fetch*> members;
    for (uint32_t i : group) members.push_back(&patched[i]);
    std::stable_sort(members.begin(), members.end(), [](const Fetch* a, const Fetch* b) {
      const auto key = [](const Fetch* x) {
        return std::make_tuple(-static_cast<int64_t>(SlotOf(x->w[0])), OffsetOf(x->w[2]), FormatDwords((x->w[1] >> 16) & 0x3F));
      };
      return key(a) < key(b);
    });
    Fetch* head = nullptr;
    for (Fetch* ins : members) {
      if (head && SlotOf(ins->w[0]) == SlotOf(head->w[0]) && OffsetOf(head->w[2]) <= OffsetOf(ins->w[2])) {
        const int64_t span = int64_t(FormatDwords((ins->w[1] >> 16) & 0x3F)) - OffsetOf(head->w[2]) + OffsetOf(ins->w[2]);
        if (span <= 8) {
          const uint32_t prefetch = std::max<uint32_t>((head->w[0] >> 27) & 7, uint32_t(span - 1));
          head->w[0] = (head->w[0] & ~0x38000000u) | (prefetch << 27);
          ins->w[1] |= 0x40000000u;
          continue;
        }
      }
      head = ins;
    }
    std::vector<uint32_t> positions = group;
    std::sort(positions.begin(), positions.end());
    for (size_t k = 0; k < positions.size(); ++k)
      for (int j = 0; j < 3; ++j) words[fetches[positions[k]] + j] = members[k]->w[j];
  }
  return words;
}

std::vector<std::vector<uint32_t>> UsageGroups(const std::vector<uint32_t>& fetches, const std::vector<uint32_t>& usage) {
  std::map<uint32_t, uint32_t> position;  // fetches are sorted; the last equal slot wins, as the Python dict does
  for (uint32_t i = 0; i < fetches.size(); ++i) position[fetches[i] / 3] = i;
  std::vector<std::vector<uint32_t>> groups;
  bool open = false;
  size_t start = 0;
  for (size_t k = 0; k < usage.size(); ++k) {
    if (usage[k] & 0x300000) {
      if (!open) {
        open = true;
        start = k;
      } else {
        std::vector<uint32_t> g;
        for (size_t j = start; j <= k; ++j) g.push_back(position.at(usage[j] & 0xFFF));
        groups.push_back(std::move(g));
        open = false;
      }
    }
  }
  return groups;
}

// title_vertex_declarations.bind
Words Bind(const Words& libw, const std::vector<uint32_t>& fetches, const std::vector<uint32_t>& usage, const CatalogueEntry& entry,
           const std::vector<std::vector<uint32_t>>& groups) {
  std::map<std::pair<uint32_t, uint32_t>, Element> by_usage;
  for (const auto& e : entry.decl) by_usage[{e.usage, e.index}] = e;  // the last element of a usage wins
  const Strides byte_strides = entry.has_seen ? entry.seen : DeclStrides(entry.decl);
  Strides dword_strides{};
  for (size_t s = 0; s < dword_strides.size(); ++s) dword_strides[s] = byte_strides[s] / 4;
  std::vector<PatchElement> elements;
  std::vector<uint32_t> types;
  for (uint32_t f : fetches) {
    uint32_t u = 0;
    for (uint32_t w : usage)
      if (3 * (w & 0xFFF) == f) { u = w; break; }
    const auto hit = by_usage.find({(u >> 12) & 0xF, (u >> 16) & 0xF});
    if (hit == by_usage.end()) {
      elements.push_back({});
      types.push_back(kNone);
    } else {
      const Element& e = hit->second;
      elements.push_back({true, e.stream, e.offset / 4, e.type & 0x3F, ((e.type >> 8) & 3) << 12});
      types.push_back(e.type);
    }
  }
  return Patch(libw, fetches, elements, dword_strides, groups, types);
}

bool ReadBe32(const uint8_t* p, size_t size, size_t at, uint32_t& out) {
  if (at > size || size - at < 4) return false;
  out = uint32_t(p[at]) << 24 | uint32_t(p[at + 1]) << 16 | uint32_t(p[at + 2]) << 8 | p[at + 3];
  return true;
}

bool ReadWordsBe(const uint8_t* p, size_t size, uint64_t at, uint64_t count, Words& out) {
  if (at > size || count > (size - at) / 4) return false;
  out.resize(count);
  for (uint64_t i = 0; i < count; ++i) ReadBe32(p, size, at + i * 4, out[i]);
  return true;
}

const uint8_t* Find(const uint8_t* lib, size_t size, const uint8_t (&magic)[4], size_t from) {
  if (from >= size) return nullptr;
  return static_cast<const uint8_t*>(memmem(lib + from, size - from, magic, 4));
}

}  // namespace

uint64_t GuestHash(const Words& words) {
  std::vector<uint8_t> bytes(words.size() * 4);
  for (size_t i = 0; i < words.size(); ++i) {
    bytes[i * 4 + 0] = uint8_t(words[i] >> 24);
    bytes[i * 4 + 1] = uint8_t(words[i] >> 16);
    bytes[i * 4 + 2] = uint8_t(words[i] >> 8);
    bytes[i * 4 + 3] = uint8_t(words[i]);
  }
  return XXH3_64bits(bytes.data(), bytes.size());
}

std::vector<VertexContainer> VertexContainers(const uint8_t* lib, size_t size) {
  static const uint8_t kMagic[4] = {0x10, 0x2a, 0x10, 0x01};
  std::vector<VertexContainer> out;
  for (const uint8_t* hit = Find(lib, size, kMagic, 0); hit; hit = Find(lib, size, kMagic, size_t(hit - lib) + 4)) {
    const size_t at = size_t(hit - lib);
    uint32_t header[8];
    bool ok = true;
    for (int i = 0; i < 8 && ok; ++i) ok = ReadBe32(lib, size, at + 4 * i, header[i]);
    uint32_t program_at = 0, length = 0, skip = 0, count = 0;
    ok = ok && ReadBe32(lib, size, at + header[6], program_at) && ReadBe32(lib, size, at + header[6] + 4, length) &&
         ReadBe32(lib, size, at + header[6] + 24, skip) && ReadBe32(lib, size, at + header[6] + 28, count);
    VertexContainer c;
    ok = ok && ReadWordsBe(lib, size, uint64_t(at) + header[1] + program_at, length / 4, c.words) &&
         ReadWordsBe(lib, size, uint64_t(at) + header[6] + 4 * (uint64_t(skip) + 9), count, c.usage);
    if (!ok || c.words.empty() || !count) continue;
    for (uint32_t u : c.usage) c.fetches.push_back(3 * (u & 0xFFF));
    std::sort(c.fetches.begin(), c.fetches.end());
    if (c.fetches.back() + 3 > c.words.size()) continue;
    c.at = at;
    out.push_back(std::move(c));
  }
  return out;
}

Corpus Generate(const uint8_t* lib, size_t size) {
  Corpus corpus;
  const auto catalogue = Catalogue();
  corpus.catalogue_size = catalogue.size();
  std::vector<std::set<std::pair<uint32_t, uint32_t>>> provides;
  for (const auto& entry : catalogue) {
    std::set<std::pair<uint32_t, uint32_t>> s;
    for (const auto& e : entry.decl) s.insert({e.usage, e.index});
    provides.push_back(std::move(s));
  }
  const auto containers = VertexContainers(lib, size);
  corpus.containers = containers.size();
  std::map<uint64_t, Words> partial;
  for (const auto& c : containers) {
    std::set<std::pair<uint32_t, uint32_t>> need;
    for (uint32_t u : c.usage) need.insert({(u >> 12) & 0xF, (u >> 16) & 0xF});
    const auto groups = UsageGroups(c.fetches, c.usage);
    for (size_t k = 0; k < catalogue.size(); ++k) {
      const bool full = std::includes(provides[k].begin(), provides[k].end(), need.begin(), need.end());
      Words bound = Bind(c.words, c.fetches, c.usage, catalogue[k], groups);
      const uint64_t h = GuestHash(bound);
      (full ? corpus.bound : partial).emplace(h, std::move(bound));
    }
  }
  for (auto& [h, w] : partial)
    if (!corpus.bound.count(h)) corpus.partial.emplace(h, std::move(w));
  for (const auto& c : containers) {
    const uint64_t h = GuestHash(c.words);
    if (!corpus.bound.count(h)) corpus.unpatched.emplace(h, c.words);
  }
  static const uint8_t kPixel[4] = {0x10, 0x2a, 0x10, 0x00};
  for (const uint8_t* hit = Find(lib, size, kPixel, 0); hit; hit = Find(lib, size, kPixel, size_t(hit - lib) + 4)) {
    const size_t at = size_t(hit - lib);
    uint32_t header[8];
    bool ok = true;
    for (int i = 0; i < 8 && ok; ++i) ok = ReadBe32(lib, size, at + 4 * i, header[i]);
    uint32_t program_at = 0, length = 0;
    ok = ok && ReadBe32(lib, size, at + header[6], program_at) && ReadBe32(lib, size, at + header[6] + 4, length);
    Words words;
    ok = ok && ReadWordsBe(lib, size, uint64_t(at) + header[1] + program_at, length / 4, words);
    if (ok && !words.empty()) corpus.pixel.emplace(GuestHash(words), std::move(words));
  }
  return corpus;
}

}  // namespace thp8::programs
