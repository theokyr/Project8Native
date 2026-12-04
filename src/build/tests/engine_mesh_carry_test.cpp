// native_engine_mesh_carry's deferred-drop ring (bit 2) and the gate-0 fault classifier (src/engine_mesh_carry.h).
#include "engine_mesh_carry.h"

#include <cstring>
#include <iostream>
#include <random>
#include <string_view>
#include <vector>

using namespace thps::engine_mesh_carry;
namespace {
struct Slot {
  std::atomic<std::uint8_t> busy{0};
  std::atomic<std::uint64_t> releases{0};
  std::shared_ptr<int> held;   // the references a claim wrote
  int drops = 0;
};
// A claim then a release, as TemplateBodyLease::Release's hold path does it: count the release under busy, free the slot, push.
void ClaimRelease(DeferredDropRing<Slot>& ring, Slot& s, const std::shared_ptr<const void>& owner, std::uint64_t frame) {
  std::uint8_t free = 0;
  s.busy.compare_exchange_strong(free, 1u);
  const std::uint64_t n = s.releases.fetch_add(1) + 1;
  s.busy.store(0u);
  ring.Push(owner, &s, n, frame);
}
// A big-endian guest memory image for the native D3D bodies; Stamp records the stamp beside storing it.
struct Mem {
  std::vector<std::uint8_t> b = std::vector<std::uint8_t>(0x10000, 0);
  std::vector<std::pair<std::uint32_t, std::uint32_t>> stamps;
  std::uint32_t Load32(std::uint32_t a) const { return std::uint32_t(b[a]) << 24 | std::uint32_t(b[a + 1]) << 16 | std::uint32_t(b[a + 2]) << 8 | b[a + 3]; }
  std::uint64_t Load64(std::uint32_t a) const { return std::uint64_t(Load32(a)) << 32 | Load32(a + 4); }
  std::uint8_t Load8(std::uint32_t a) const { return b[a]; }
  void Store32(std::uint32_t a, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[a + i] = std::uint8_t(v >> (24 - 8 * i));
  }
  void Store64(std::uint32_t a, std::uint64_t v) {
    Store32(a, std::uint32_t(v >> 32));
    Store32(a + 4, std::uint32_t(v));
  }
  void Store8(std::uint32_t a, std::uint8_t v) { b[a] = v; }
  void Stamp(std::uint32_t a, std::uint32_t v) {
    stamps.emplace_back(a, v);
    Store32(a, v);
  }
};
// The generated bodies (recomp/build/generated thps_p8_recomp.100.cpp, sub_823B9000 / sub_823B8E50), transcribed statement for statement for
// the stamp path (the fence-write mark path is the caller's: the native body declines it).
void RetailSetIndices(Mem& m, std::uint32_t r3, std::uint32_t r4) {
  const std::uint32_t r30 = m.Load32(r3 + 12164);
  if (r30 != 0 && m.Load32(r3 + 10780) != 0) m.Store32(r30 + 8, m.Load32(r3 + 10780));
  m.Store32(r3 + 12164, r4);
}
void RetailSetStreamSource(Mem& m, std::uint64_t r3, std::uint64_t r4, std::uint64_t r5, std::uint64_t r6, std::uint64_t r7, std::uint64_t r8) {
  std::uint64_t r31 = r3, r29 = r4, r30 = r5, r26 = r7, r9, r10, r11, r27, r28, r12;
  if (std::uint32_t(r30) != 0) {
    r10 = m.Load32(std::uint32_t(r30) + 24);
    r11 = 17ull - r29;
    r9 = m.Load32(std::uint32_t(r30) + 28);
    r10 = r10 + r6;
    r9 = r9 - r6;
    std::uint64_t q6 = (std::uint32_t(r10) >> 20) & 0xFFF;
    std::uint64_t r7b = std::uint32_t(r10) & 0x1FFFFFFF;
    r10 = q6 + 512;
    std::uint64_t r5b = r11 + 206;
    r11 = (std::uint32_t(r11) << 3) & 0xFFFFFFF8u;
    r10 = std::uint32_t(r10) & 0x1000;
    r11 = r11 + r31;
    std::uint64_t r6b = (std::uint32_t(r5b) << 3) & 0xFFFFFFF8u;
    r10 = r10 + r7b;
    m.Store32(std::uint32_t(r11) + 1652, std::uint32_t(r9));
    m.Store32(std::uint32_t(r6b) + std::uint32_t(r31), std::uint32_t(r10));
    r11 = m.Load64(std::uint32_t(r31) + 16) | r8;
    m.Store64(std::uint32_t(r31) + 16, r11);
  }
  r11 = r29 + 3047;
  r27 = (std::uint32_t(r11) << 2) & 0xFFFFFFFCu;
  r28 = m.Load32(std::uint32_t(r27) + std::uint32_t(r31));
  if (std::uint32_t(r28) != 0) {
    r11 = m.Load32(std::uint32_t(r31) + 10780);
    if (std::uint32_t(r11) != 0) m.Store32(std::uint32_t(r28) + 8, std::uint32_t(r11));
  }
  r11 = (std::uint32_t(r26) >> 2) & 0x3FFFFFFFu;
  m.Store32(std::uint32_t(r27) + std::uint32_t(r31), std::uint32_t(r30));
  r10 = r31 + r29;
  m.Store8(std::uint32_t(r10) + 12256, std::uint8_t(r11));
  if (std::int32_t(r11) != 0 && std::uint32_t(r11) != m.Load8(std::uint32_t(r10) + 11552)) {
    r12 = 1ull << 51;
    m.Store64(std::uint32_t(r31) + 16, m.Load64(std::uint32_t(r31) + 16) | r12);
  }
}
}  // namespace

int main() {
  unsigned cases = 0, failures = 0;
  const auto check = [&](bool ok, std::string_view name) {
    ++cases;
    if (!ok) {
      ++failures;
      std::cerr << "engine mesh carry: " << name << '\n';
    }
  };
  const auto drop = [](Slot& s) {
    s.held.reset();
    ++s.drops;
  };
  {
    DeferredDropRing<Slot> ring;
    Slot s;
    s.held = std::make_shared<int>(7);
    std::weak_ptr<int> payload = s.held;
    auto owner = std::make_shared<int>(1);
    std::weak_ptr<int> owner_alive = owner;
    ClaimRelease(ring, s, owner, 10);
    owner.reset();
    check(!owner_alive.expired(), "the ring keeps the slot's owner alive");
    auto c = ring.Drain(11, 64, drop);
    check(c.dropped == 0 && ring.Size() == 1 && !payload.expired(), "references held for kHoldFrames");
    c = ring.Drain(12, 64, drop);
    check(c.dropped == 1 && s.drops == 1 && payload.expired(), "an unclaimed slot's references dropped after kHoldFrames");
    check(owner_alive.expired() && ring.Size() == 0, "the owner let go with the entry");
  }
  {
    DeferredDropRing<Slot> ring;
    Slot s;
    s.held = std::make_shared<int>(7);
    auto owner = std::make_shared<int>(1);
    ClaimRelease(ring, s, owner, 10);
    ClaimRelease(ring, s, owner, 11);   // re-claimed by the next frame's hit: its references kept (equal) or overwritten
    auto c = ring.Drain(12, 64, drop);
    check(c.reclaimed == 1 && c.dropped == 0 && s.held, "a re-claimed slot keeps its references");
    c = ring.Drain(13, 64, drop);
    check(c.dropped == 1 && !s.held, "the last release's entry drops them");
  }
  {
    DeferredDropRing<Slot> ring;
    Slot s;
    s.held = std::make_shared<int>(7);
    ClaimRelease(ring, s, std::make_shared<int>(1), 10);
    s.busy.store(1u);   // claimed now, not yet released
    auto c = ring.Drain(20, 64, drop);
    check(c.busy == 1 && c.dropped == 0 && s.held && s.busy.load() == 1u, "a claimed slot is never dropped under its holder");
  }
  {
    DeferredDropRing<Slot> ring;
    Slot slots[8];
    for (auto& s : slots) ClaimRelease(ring, s, nullptr, 1);
    auto c = ring.Drain(5, 3, drop);
    check(c.dropped == 3 && ring.Size() == 5, "a drain takes at most its limit");
  }
  check(GpuPhysical(0xA1234560u) == 0x01234560u && GpuPhysical(0xE1234560u) == 0x01235560u, "the E view is one page above the A view");
  {
    ArmInfo a;
    a.vb_header = 0x0B400000u;
    a.ib_header = 0x0B400100u;
    a.stream_address[0] = 0x0B400040u;
    a.stream_bytes[0] = 0xC0u;
    a.index_address = 0x0B400140u;
    a.index_bytes = 0x100u;
    std::int32_t off = -1;
    check(ClassifyFault(0x0B400008u, a, off) == FaultClass::kVbHeader && off == 8, "VB header +8 (the fence stamp)");
    check(ClassifyFault(0x0B400108u, a, off) == FaultClass::kIbHeader && off == 8, "IB header +8");
    check(ClassifyFault(0x0B400080u, a, off) == FaultClass::kVertexData && off == 0x40, "vertex data");
    check(ClassifyFault(0x0B400200u, a, off) == FaultClass::kIndexData && off == 0xC0, "index data");
    check(ClassifyFault(0x0B400F00u, a, off) == FaultClass::kOtherOnPage && off == 0xF00, "another word of the page");
    check(LayoutBucket(0x1000u, 0x1020u) == 2 && LayoutBucket(0x1000u, 0x800u) == 1 && LayoutBucket(0, 5) == 0, "layout buckets");
  }
  {
    static SiteTable<8> table;
    for (int i = 0; i < 5; ++i) table.Add(0x1234, FaultClass::kIbHeader, 8);
    table.Add(0x1234, FaultClass::kVbHeader, 8);
    table.Add(0x99, FaultClass::kVertexData, 100);
    std::uint64_t ib = 0, total = 0;
    for (auto& p : table.places) {
      total += p.count.load();
      if (p.key.load() == ((0x1234ull << 8) | (std::uint64_t(FaultClass::kIbHeader) + 1))) ib = p.count.load();
    }
    check(ib == 5 && total == 7 && table.overflow.load() == 0, "site table counts by site and class");
    for (int i = 0; i < 20; ++i) table.Add(0x5000 + i, FaultClass::kOtherOnPage, 0);
    check(table.overflow.load() == 20 - 5, "a full table counts the overflow");
  }
  {
    ProvedWords p(16);
    check(p.ok() && !p.Inside(0x1008u), "an empty table marks nothing");
    p.Mark(0x1040u, 0x20u);   // words 0x1040..0x105F
    check(p.Inside(0x1040u) && p.Inside(0x105Cu) && !p.Inside(0x103Cu) && !p.Inside(0x1060u), "a partial range marks its words only");
    p.Mark(0x1102u, 3u);      // unaligned: the word 0x1100 and 0x1104
    check(p.Inside(0x1100u) && p.Inside(0x1104u) && !p.Inside(0x1108u) && !p.Inside(0x10FCu), "an unaligned range rounds outward");
    check(p.Inside(0x10FEu), "a stamp straddling a marked word is inside");
    p.Mark(0x2F00u, 0x2200u);   // 0x2F00..0x50FF: page 3 and 4 whole, 2 and 5 partly
    check(p.Inside(0x3000u) && p.Inside(0x4FFCu) && p.Inside(0x2F00u) && p.Inside(0x50FCu) && !p.Inside(0x2EFCu) && !p.Inside(0x5100u),
          "a range over pages: whole pages and partial ends");
    p.Mark(0x6000u, 0x1000u);
    check(p.Inside(0x6000u) && p.Inside(0x6FFCu) && !p.Inside(0x7000u) && !p.Inside(0x5FFCu), "an exact page");
    p.Mark(0x8000u + 63u * 4u, 8u);   // across a 64-word line
    check(p.Inside(0x8000u + 63u * 4u) && p.Inside(0x8000u + 64u * 4u) && !p.Inside(0x8000u + 65u * 4u), "a range across a bitmap line");
    check(p.Inside(0x10000u) && p.Inside(0xFFFFFFFCu), "beyond the table is inside");
    p.ClearPage(3u);
    p.ClearPage(2u);
    check(!p.Inside(0x3000u) && !p.Inside(0x2F00u) && p.Inside(0x4000u), "a cleared page forgets its marks, whole or partial");
    p.Mark(0x3010u, 4u);
    check(p.Inside(0x3010u) && !p.Inside(0x3014u), "a cleared page is marked again");
    p.Mark(0xF800u, 0x10000u);   // clamped at the table's end
    check(p.Inside(0xFFFCu) && !p.Inside(0xF7FCu), "a range past the end is clamped");
  }
  {
    // Native bodies against the transcribed generated code, on random device states (the stamp path).
    std::mt19937 rng(582);
    unsigned same = 0, declined = 0, stamped = 0;
    for (int i = 0; i < 4000; ++i) {
      Mem a;
      for (auto& v : a.b) v = std::uint8_t(rng());
      const std::uint32_t device = 0x1000u, buffer = (rng() & 1u) ? 0x8000u + (rng() & 0x7F0u) : 0u;
      const std::uint32_t stream = rng() % 17u, offset = rng() & 0xFFFu, stride = rng() & 0x3FFu;
      const std::uint64_t dirty = (std::uint64_t(rng()) << 32) | rng();
      const bool indices = (rng() & 3u) == 0u;
      const std::uint32_t old = (rng() & 3u) == 0u ? 0u : 0x9000u + (rng() & 0xFF0u);
      if (indices) a.Store32(device + 12164u, old);
      else if (stream < 16u) a.Store32(device + 12188u + stream * 4u, old);
      if ((rng() & 7u) == 0u) a.Store32(device + 10780u, 0u);
      if ((rng() & 3u) == 0u && stream < 16u) a.Store8(device + 11552u + stream, std::uint8_t(stride >> 2));
      Mem r = a, n = a;
      bool took;
      if (indices) {
        took = SetIndicesNative(n, device, buffer);
        if (took) RetailSetIndices(r, device, buffer);
      } else {
        took = SetStreamSourceNative(n, device, stream, buffer, offset, stride, dirty);
        if (took) RetailSetStreamSource(r, device, stream, buffer, offset, stride, dirty);
      }
      if (!took) {
        ++declined;
        const std::uint32_t o = indices ? a.Load32(device + 12164u) : (stream < 16u ? a.Load32(device + 12188u + stream * 4u) : 0u);
        check(n.b == a.b && ((stream >= 16u && !indices) || (o != 0u && a.Load32(device + 10780u) == 0u)),
              "a declined call writes nothing, and only on the fence-mark path or a stream past 15");
        continue;
      }
      if (n.b == r.b) ++same;
      stamped += unsigned(n.stamps.size());
      const std::uint32_t o = indices ? a.Load32(device + 12164u) : a.Load32(device + 12188u + stream * 4u);
      check(n.stamps.size() == (o != 0u ? 1u : 0u) && (o == 0u || (n.stamps[0].first == o + 8u && n.stamps[0].second == a.Load32(device + 10780u))),
            "the one stamp is the fence to the unbound buffer's +8");
    }
    check(same + declined == 4000u && same > 2500u && stamped > 1500u, "native bodies equal the generated code on every taken call");
  }
  std::cout << "engine mesh carry: " << cases - failures << "/" << cases << " passed\n";
  return failures == 0 ? 0 : 1;
}
