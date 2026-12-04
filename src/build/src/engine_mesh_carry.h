// native_engine_mesh_carry (scoping note section 30.3 / 31) and the gate-0 fault-site census: the pieces of native_scene_draw.cpp's
// engine_mesh path that are plain data structures, kept here so a unit test (tests/engine_mesh_carry_test.cpp) can drive them.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace thps::engine_mesh_carry {

// Bit 2's deferred drop. A released body slot whose claimant was a persistent hit keeps the references the claim wrote (texture payloads,
// vertex sources, the index decode) instead of dropping them at once; the ring keeps the slot's owner (its template) alive with it for
// kHoldFrames frames, then drops the references only when no claim of the slot ended since (its release count is the one pushed) and the
// slot is free (busy taken 0 -> 1 for the drop). A slot claimed again meanwhile has had them overwritten by Instantiate (or kept, equal),
// so its entry only lets go of the owner. `Slot` needs `std::atomic<std::uint8_t> busy` and `std::atomic<std::uint64_t> releases`.
constexpr std::uint64_t kHoldFrames = 2;
template <typename Slot>
class DeferredDropRing {
 public:
  struct Entry {
    std::shared_ptr<const void> owner;
    Slot* slot = nullptr;
    std::uint64_t releases = 0;   // the slot's release count after the release that pushed it
    std::uint64_t frame = 0;      // the frame epoch it was pushed in
  };
  struct Counts {
    std::uint64_t dropped = 0;     // references dropped after kHoldFrames (no claim since)
    std::uint64_t reclaimed = 0;   // the slot was claimed again before its entry expired (the references were reused or overwritten)
    std::uint64_t busy = 0;        // claimed at the drain (its holder's release pushes it again)
  };
  void Push(std::shared_ptr<const void> owner, Slot* slot, std::uint64_t releases, std::uint64_t frame) {
    Lock lock(flag_);
    ring_.push_back(Entry{std::move(owner), slot, releases, frame});
  }
  // Entries pushed at or before now - kHoldFrames, at most `limit` of them; `drop(slot)` drops a free, unclaimed slot's references (the
  // caller holds the slot's busy flag). The owners are released after the ring's lock (a template's destructor may run).
  template <typename Drop>
  Counts Drain(std::uint64_t now, std::size_t limit, Drop&& drop) {
    std::vector<Entry>& expired = scratch_();
    expired.clear();
    {
      Lock lock(flag_);
      while (!ring_.empty() && expired.size() < limit && ring_.front().frame + kHoldFrames <= now) {
        expired.push_back(std::move(ring_.front()));
        ring_.pop_front();
      }
    }
    Counts counts;
    for (Entry& e : expired) {
      Slot* s = e.slot;
      if (s->releases.load(std::memory_order_acquire) != e.releases) {
        ++counts.reclaimed;
      } else {
        std::uint8_t free = 0;
        if (s->busy.compare_exchange_strong(free, 1u, std::memory_order_acquire, std::memory_order_relaxed)) {
          // Held: a claim between the count's load and the exchange would have released (and counted) before it freed the slot.
          if (s->releases.load(std::memory_order_relaxed) == e.releases) {
            drop(*s);
            ++counts.dropped;
          } else {
            ++counts.reclaimed;
          }
          s->busy.store(0u, std::memory_order_release);
        } else {
          ++counts.busy;
        }
      }
      e.owner.reset();
    }
    expired.clear();
    return counts;
  }
  std::size_t Size() {
    Lock lock(flag_);
    return ring_.size();
  }

 private:
  struct Lock {
    std::atomic_flag& f;
    explicit Lock(std::atomic_flag& flag) : f(flag) {
      while (f.test_and_set(std::memory_order_acquire)) {
#if defined(__x86_64__)
        __builtin_ia32_pause();
#endif
      }
    }
    ~Lock() { f.clear(std::memory_order_release); }
  };
  static std::vector<Entry>& scratch_() {
    thread_local std::vector<Entry> v;
    return v;
  }
  std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
  std::deque<Entry> ring_;
};

// The GPU (physical) address of a guest address the title's D3D hands the GPU, as SetStreamSource computes it: the E0000000 view is one
// 4 KB page above the A0000000 one.
inline std::uint32_t GpuPhysical(std::uint32_t a) { return (a & 0x1FFFFFFFu) + ((((a >> 20) + 512u) & 0x1000u)); }

// native_engine_mesh_carry & 16 (the stamp-aware page clock, scoping note section 34; section 30.3's "bit 1"): the guest words some armed
// proof covers. Per 4 KB physical page a byte says a proof range covers the whole page; otherwise one bit per 4-byte word a range touches. A range is marked before its pages are watched
// (ArmTextureWatch marks, then takes its stamp, then protects); a mark is never cleared, so a word once proved stays "inside" (only the
// conservative direction: such a word's stamp is reported as a write). A fence stamp whose word is outside every mark changes no proved
// byte, so it may land through the unwatched physical mapping without a fault. Storage is zeroed lazily (calloc of fresh pages).
class ProvedWords {
 public:
  static constexpr std::uint32_t kWordsPerPage = 4096u / 4u;
  static constexpr std::uint32_t kLinesPerPage = kWordsPerPage / 64u;   // 16 uint64 a page
  explicit ProvedWords(std::uint32_t pages)
      : pages_(pages),
        full_(static_cast<std::uint8_t*>(std::calloc(pages, 1))),
        bits_(static_cast<std::uint64_t*>(std::calloc(std::size_t(pages) * kLinesPerPage, sizeof(std::uint64_t)))) {}
  ~ProvedWords() {
    std::free(full_);
    std::free(bits_);
  }
  ProvedWords(const ProvedWords&) = delete;
  ProvedWords& operator=(const ProvedWords&) = delete;
  bool ok() const { return full_ != nullptr && bits_ != nullptr; }
  std::uint32_t pages() const { return pages_; }
  // Marks [address, address + bytes) (physical). The caller issues a seq_cst fence after it and before it watches the pages.
  void Mark(std::uint32_t address, std::uint32_t bytes) {
    if (bytes == 0u || !ok()) return;
    const std::uint64_t limit = std::uint64_t(pages_) << 12;
    const std::uint64_t end = std::min<std::uint64_t>(std::uint64_t(address) + bytes, limit);
    for (std::uint64_t lo = address; lo < end;) {
      const std::uint32_t page = std::uint32_t(lo >> 12);
      const std::uint64_t page_start = std::uint64_t(page) << 12, page_end = page_start + 4096u;
      const std::uint64_t hi = std::min(end, page_end);
      if (lo == page_start && hi == page_end) {
        std::atomic_ref<std::uint8_t> f(full_[page]);
        if (f.load(std::memory_order_relaxed) == 0u) f.store(1u, std::memory_order_relaxed);
      } else {
        const std::uint32_t w0 = std::uint32_t(lo - page_start) >> 2, w1 = std::uint32_t(hi - page_start + 3u) >> 2;   // [w0, w1)
        for (std::uint32_t w = w0; w < w1;) {
          const std::uint32_t line = w >> 6, first = w & 63u, last = std::min<std::uint32_t>(w1 - (line << 6), 64u);   // bits [first, last)
          const std::uint64_t mask = (last == 64u ? ~0ull : ((1ull << last) - 1ull)) & ~((1ull << first) - 1ull);
          std::atomic_ref<std::uint64_t> b(bits_[std::size_t(page) * kLinesPerPage + line]);
          if ((b.load(std::memory_order_relaxed) & mask) != mask) b.fetch_or(mask, std::memory_order_relaxed);
          w = (line + 1u) << 6;
        }
      }
      lo = hi;
    }
  }
  // Forgets a page's marks (its memory was freed or reloaded: an exact notification). The caller then advances the page clock over the page,
  // so every proof armed before is stale; an arm racing the clear marks again after it watches (ArmTextureWatch's second Mark).
  void ClearPage(std::uint32_t page) {
    if (!ok() || page >= pages_) return;
    std::atomic_ref<std::uint8_t> f(full_[page]);
    if (f.load(std::memory_order_relaxed) != 0u) f.store(0u, std::memory_order_relaxed);
    for (std::uint32_t line = 0; line < kLinesPerPage; ++line) {
      std::atomic_ref<std::uint64_t> b(bits_[std::size_t(page) * kLinesPerPage + line]);
      if (b.load(std::memory_order_relaxed) != 0u) b.store(0u, std::memory_order_relaxed);
    }
  }
  // Whether any marked word overlaps the 4 bytes at `address` (physical). Outside the table: inside (conservative).
  bool Inside(std::uint32_t address) const {
    if (!ok()) return true;
    for (const std::uint32_t a : {address & ~3u, (address + 3u) & ~3u}) {
      const std::uint32_t page = a >> 12;
      if (page >= pages_) return true;
      if (std::atomic_ref<std::uint8_t>(full_[page]).load(std::memory_order_relaxed) != 0u) return true;
      const std::uint32_t w = (a & 0xFFFu) >> 2;
      if ((std::atomic_ref<std::uint64_t>(bits_[std::size_t(page) * kLinesPerPage + (w >> 6)]).load(std::memory_order_relaxed) >> (w & 63u)) &
          1u)
        return true;
    }
    return false;
  }

 private:
  std::uint32_t pages_;
  std::uint8_t* full_;
  std::uint64_t* bits_;
};

// The page clock (16): the title's SetIndices (sub_823B9000, strict decomp) and SetStreamSource (sub_823B8E50, nonmatching-verified: a register tie, the
// same stores) as native bodies, equal to the generated code store for store and in its order, except that the fence stamp goes through
// `m.Stamp(word, value)` (the stamp-aware store). `M` gives Load8/32/64 and Store8/32/64 of guest memory (big-endian) and Stamp. Each returns
// false, having written nothing, when the buffer it unbinds would take the fence-write mark path instead of the stamp (the device fence is 0)
// or the stream is out of the device's 16; the caller then runs the generated body.
constexpr std::uint32_t kDeviceIndices = 12164u, kDeviceFence = 10780u, kDeviceStreams = 12188u, kDeviceStride = 12256u,
                        kDeviceStrideShadow = 11552u, kDeviceDirty = 16u, kResourceFence = 8u;
template <typename M>
bool SetIndicesNative(M& m, std::uint32_t device, std::uint32_t indices) {
  const std::uint32_t old = m.Load32(device + kDeviceIndices);
  if (old != 0u) {
    const std::uint32_t fence = m.Load32(device + kDeviceFence);
    if (fence == 0u) return false;
    m.Stamp(old + kResourceFence, fence);
  }
  m.Store32(device + kDeviceIndices, indices);
  return true;
}
template <typename M>
bool SetStreamSourceNative(M& m, std::uint32_t device, std::uint32_t stream, std::uint32_t buffer, std::uint32_t offset, std::uint32_t stride,
                           std::uint64_t dirty) {
  if (stream >= 16u) return false;
  const std::uint32_t slot = device + kDeviceStreams + stream * 4u;
  // Read ahead of the fetch stores (retail reads them after): those stores land at device + 1664..1791 for streams 0..15, not on these.
  const std::uint32_t old = m.Load32(slot);
  const std::uint32_t fence = old != 0u ? m.Load32(device + kDeviceFence) : 0u;
  if (old != 0u && fence == 0u) return false;
  if (buffer != 0u) {
    const std::uint32_t address = m.Load32(buffer + 24u) + offset;
    const std::uint32_t size = m.Load32(buffer + 28u) - offset;
    const std::uint32_t index = 17u - stream;
    m.Store32(device + index * 8u + 1652u, size);              // the vertex fetch pair's size word
    m.Store32(device + index * 8u + 1648u, GpuPhysical(address));   // then its address word
    m.Store64(device + kDeviceDirty, m.Load64(device + kDeviceDirty) | dirty);
  }
  if (old != 0u) m.Stamp(old + kResourceFence, fence);
  const std::uint32_t words = stride >> 2;
  m.Store32(slot, buffer);
  m.Store8(device + stream + kDeviceStride, std::uint8_t(words));
  if (words != 0u && words != m.Load8(device + stream + kDeviceStrideShadow))
    m.Store64(device + kDeviceDirty, m.Load64(device + kDeviceDirty) | (1ull << 51));
  return true;
}

// Gate 0: what an engine arm watched, and where a write fault on one of its pages landed.
struct ArmInfo {
  std::uint32_t mesh = 0;
  std::uint32_t vb_header = 0, ib_header = 0;   // GPU physical (mesh+64 / mesh+92, through GpuPhysical); 0 unknown
  std::uint32_t ib_base = 0;                    // the IB header's +24 word (the index data's base), GPU physical
  std::uint32_t index_address = 0, index_bytes = 0;
  std::uint32_t stream_address[2] = {0, 0}, stream_bytes[2] = {0, 0};
};
enum class FaultClass : std::uint8_t { kVbHeader = 0, kIbHeader, kVertexData, kIndexData, kOtherOnPage, kUnknownAddress, kCount };
inline const char* FaultClassName(FaultClass c) {
  static const char* const names[] = {"vb_header", "ib_header", "vertex_data", "index_data", "other_on_page", "no_address"};
  return names[std::size_t(c)];
}
constexpr std::uint32_t kHeaderBytes = 64;   // a D3D resource header (Common, ReferenceCount, Fence, ReadFence, Identifier, BaseFlush, ...)
// `physical`: the faulting word's GPU physical address. `offset`: from the header or the data range's start.
inline FaultClass ClassifyFault(std::uint32_t physical, const ArmInfo& a, std::int32_t& offset) {
  const auto in = [&](std::uint32_t base, std::uint32_t bytes) { return base != 0u && physical >= base && physical - base < bytes; };
  if (in(a.vb_header, kHeaderBytes)) {
    offset = std::int32_t(physical - a.vb_header);
    return FaultClass::kVbHeader;
  }
  if (in(a.ib_header, kHeaderBytes)) {
    offset = std::int32_t(physical - a.ib_header);
    return FaultClass::kIbHeader;
  }
  for (int k = 0; k < 2; ++k)
    if (in(a.stream_address[k], a.stream_bytes[k])) {
      offset = std::int32_t(physical - a.stream_address[k]);
      return FaultClass::kVertexData;
    }
  if (in(a.index_address, a.index_bytes)) {
    offset = std::int32_t(physical - a.index_address);
    return FaultClass::kIndexData;
  }
  offset = std::int32_t(physical & 0xFFFu);
  return FaultClass::kOtherOnPage;
}
// The layout question (header+24): how far the index data starts from its IB header, bucketed.
inline std::size_t LayoutBucket(std::uint32_t ib_header, std::uint32_t ib_base) {
  if (ib_header == 0u || ib_base == 0u) return 0;   // unknown
  if (ib_base < ib_header) return 1;                // data before its header
  const std::uint32_t d = ib_base - ib_header;
  return d < kHeaderBytes ? 2 : d < 4096u ? 3 : d < 65536u ? 4 : 5;
}
inline const char* LayoutBucketName(std::size_t b) {
  static const char* const names[] = {"unknown", "before", "<64", "64-4K", "4K-64K", ">=64K"};
  return names[b];
}

// A fixed, lock-free table of (site, class) counts, safe to bump from a signal handler: open addressing with CAS on the key.
struct SiteCount {
  std::atomic<std::uint64_t> key{0};   // host pc offset << 8 | class + 1 (0: empty)
  std::atomic<std::uint64_t> count{0};
  std::atomic<std::int64_t> offset_sum{0};
  std::atomic<std::int32_t> offset_min{INT32_MAX}, offset_max{INT32_MIN};
};
template <std::size_t N>
struct SiteTable {
  SiteCount places[N];
  std::atomic<std::uint64_t> overflow{0};
  void Add(std::uint64_t site, FaultClass c, std::int32_t offset) {
    const std::uint64_t key = (site << 8) | (std::uint64_t(c) + 1u);
    std::size_t i = std::size_t((key * 0x9E3779B97F4A7C15ull) >> 40) % N;
    for (std::size_t n = 0; n < N; ++n, i = (i + 1) % N) {
      std::uint64_t k = places[i].key.load(std::memory_order_acquire);
      if (k == 0u && places[i].key.compare_exchange_strong(k, key, std::memory_order_acq_rel)) k = key;
      if (k != key) continue;
      places[i].count.fetch_add(1, std::memory_order_relaxed);
      places[i].offset_sum.fetch_add(offset, std::memory_order_relaxed);
      for (std::int32_t m = places[i].offset_min.load(std::memory_order_relaxed);
           offset < m && !places[i].offset_min.compare_exchange_weak(m, offset, std::memory_order_relaxed);) {
      }
      for (std::int32_t m = places[i].offset_max.load(std::memory_order_relaxed);
           offset > m && !places[i].offset_max.compare_exchange_weak(m, offset, std::memory_order_relaxed);) {
      }
      return;
    }
    overflow.fetch_add(1, std::memory_order_relaxed);
  }
};

}  // namespace thps::engine_mesh_carry
