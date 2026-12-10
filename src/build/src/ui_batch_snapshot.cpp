#include "native_hot_log.h"
#include "ui_batch_snapshot.h"

#include <rex/logging.h>

#include <format>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unistd.h>
#include <string>

namespace thps::ui_batch {
namespace {

std::mutex g_mutex;
std::vector<Batch> g_batches;
std::uint32_t g_alpha_buckets[5] = {};
std::atomic<std::uint8_t> g_last_alpha{0};
std::vector<MenuArtQuad> g_menu_art;  // guarded by g_mutex
// g_batches.size(), mirrored for PendingRelaxed (a scene draw reads it without the lock: native_chain_late_scene_ui_order).
std::atomic<std::size_t> g_count{0};
std::atomic<std::uint32_t> g_append_thread{0};   // the last appending thread (diagnostic: native_chain_late_scene_ui_order)

}  // namespace

void Append(const std::uint8_t* source, std::uint32_t count, std::uint32_t address, std::uint32_t texture,
            const std::uint32_t* fetch, const std::uint8_t* device, std::uint32_t blend_control, std::uint32_t stride,
            std::uint32_t texture1, AlphaState alpha_state) {
  // A stride this path cannot read as a vertex (under the 28 bytes it reads, or implausibly long) keeps the old behaviour, a 28-byte read, and is named: a draw that
  // worked must not stop working because its stride argument was not what this path assumed.
  if (stride < 28u || stride > 64u) {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8)
      REXLOG_INFO("ui append: a batch with stride {} (count {}, texture {:08X}) is read as 28-byte vertices", stride, count, texture);
    stride = 28u;
  }
  if (stride != 28u && source != nullptr && count != 0) {
    // Each distinct stride's first vertex, as words, so the layout past the 28 bytes is read from evidence rather than guessed (big-endian in guest memory).
    static std::atomic<std::uint64_t> seen{0};
    const std::uint64_t bit = 1ull << ((stride / 4u) & 63u);
    if ((seen.fetch_or(bit, std::memory_order_relaxed) & bit) == 0) {
      std::string words;
      for (std::uint32_t k = 0; k < stride / 4u && k < 16u; ++k) {
        const std::uint32_t w = (std::uint32_t(source[k * 4]) << 24) | (std::uint32_t(source[k * 4 + 1]) << 16) | (std::uint32_t(source[k * 4 + 2]) << 8) | source[k * 4 + 3];
        float f;
        std::memcpy(&f, &w, sizeof f);
        words += std::format(" {:08X}({:.3f})", w, f);
      }
      REXLOG_INFO("ui append: stride {} batch (count {}, texture {:08X}): vertex 0 words:{}", stride, count, texture, words);
    }
  }
  {
    // Why a batch is dropped here is the difference between "the title draws panels" and "the text never arrives": count the
    // outcomes so the drop is named rather than guessed.
    static std::atomic<std::uint64_t> null_source{0}, zero_count{0}, not_quad{0}, too_big{0}, accepted{0}, full{0};
    if (source == nullptr) null_source.fetch_add(1);
    else if (count == 0) zero_count.fetch_add(1);
    else if ((count % 4) != 0) not_quad.fetch_add(1);
    else if (count > 4096) too_big.fetch_add(1);
    else accepted.fetch_add(1);
    static std::uint64_t last = 0;
    const std::uint64_t total = null_source.load() + zero_count.load() + not_quad.load() + too_big.load() + accepted.load();
    if (total / 512 != last / 512) {
      last = total;
      THPS_HOT_LOG("ui append census: accepted={} not_quad={} too_big={} zero={} null={} full={}", accepted.load(),
                  not_quad.load(), too_big.load(), zero_count.load(), null_source.load(), full.load());
    }
  }
  if (source == nullptr || count == 0 || (count % 4) != 0 || count > 4096) return;
  // The colour word is at vertex offset 16, big-endian as A, R, G, B.
  const std::uint8_t alpha = source[16];
  const std::size_t bucket = alpha == 0 ? 0 : (alpha < 0x40 ? 1 : (alpha < 0x80 ? 2 : (alpha < 0xC0 ? 3 : 4)));
  std::lock_guard guard(g_mutex);
  ++g_alpha_buckets[bucket];
  g_last_alpha.store(alpha, std::memory_order_relaxed);
  // Every batch is kept, including the transparent ones: a frame draws fading and hidden strings too, and selecting by
  // alpha is what kept the capture landing on invisible text. The presenter draws them all and the visible ones show.
  if (g_batches.size() >= kMaxBatchesPerFrame) {
    static std::atomic<std::uint64_t> dropped_full{0};
    dropped_full.fetch_add(1);
    return;
  }
  static std::atomic<std::uint32_t> next_id{0};
  Batch batch;
  batch.id = next_id.fetch_add(1, std::memory_order_relaxed);
  batch.alpha_at_append = alpha;
  if (device != nullptr)
    batch.render_target = std::uint32_t(device[12168]) << 24 | std::uint32_t(device[12169]) << 16 | std::uint32_t(device[12170]) << 8 | device[12171];
  batch.count = count;
  batch.vertex_address = address;
  batch.texture = texture;
  batch.blend_control = blend_control;
  batch.alpha = alpha_state;
  if (fetch != nullptr) {
    for (int i = 0; i < 6; ++i) batch.fetch[i] = fetch[i];
  }
  batch.vertices.resize(std::size_t(count) * 28u);
  for (std::size_t vertex = 0; vertex < count; ++vertex) {
    // The first 28 bytes of each vertex, byte-swapped a word at a time, from the draw's own stride.
    const std::uint8_t* from = source + vertex * stride;
    std::uint8_t* to = batch.vertices.data() + vertex * 28u;
    for (std::size_t i = 0; i < 28; i += 4) {
      to[i + 0] = from[i + 3];
      to[i + 1] = from[i + 2];
      to[i + 2] = from[i + 1];
      to[i + 3] = from[i + 0];
    }
  }
  if (stride == 36u && texture1 != 0u) {
    batch.texture1 = texture1;
    batch.uv1.resize(std::size_t(count) * 8u);
    for (std::size_t vertex = 0; vertex < count; ++vertex) {
      const std::uint8_t* from = source + vertex * stride + 28u;
      std::uint8_t* to = batch.uv1.data() + vertex * 8u;
      for (std::size_t i = 0; i < 8; i += 4) {
        to[i + 0] = from[i + 3];
        to[i + 1] = from[i + 2];
        to[i + 2] = from[i + 1];
        to[i + 3] = from[i + 0];
      }
    }
  }
  // The vertex constant bank, indexed by absolute guest register (the shadow window starts at 112).
  batch.vertex_constants.assign(256 * 4, 0u);
  if (device != nullptr) {
    for (std::uint32_t vector = 0; vector < 256u - 112u; ++vector) {
      const std::uint8_t* s = device + 112u * 16u + vector * 16u;
      for (int lane = 0; lane < 4; ++lane) {
        const std::uint8_t* q = s + lane * 4;
        batch.vertex_constants[(112u + vector) * 4u + lane] = (std::uint32_t(q[0]) << 24) |
                                                             (std::uint32_t(q[1]) << 16) |
                                                             (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
      }
    }
  }
  thread_local const std::uint32_t self = std::uint32_t(gettid());
  batch.thread = self;
  g_batches.push_back(std::move(batch));
  g_count.store(g_batches.size(), std::memory_order_relaxed);
  g_append_thread.store(self, std::memory_order_relaxed);
}

std::vector<Batch> TakeFrame() {
  std::lock_guard guard(g_mutex);
  std::vector<Batch> frame;
  frame.swap(g_batches);
  g_count.store(0, std::memory_order_relaxed);
  return frame;
}

void AppendRect(const std::uint8_t* source, std::uint32_t address, std::uint32_t texture, const std::uint32_t* fetch,
                const std::uint8_t* device, std::uint32_t blend_control, AlphaState alpha) {
  if (source == nullptr) return;
  // The three vertices in host order: x, y, z, w, u, v.
  float v[3][6] = {};
  for (std::size_t i = 0; i < 3; ++i) {
    for (std::size_t k = 0; k < 6; ++k) {
      const std::uint8_t* p = source + i * 24u + k * 4u;
      const std::uint32_t word = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
                                 std::uint32_t(p[3]);
      std::memcpy(&v[i][k], &word, sizeof(float));
    }
  }
  // The first few rects are logged with their fetch words, so the corner convention and the texture's tiling are read, not assumed.
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_INFO("ui rect: texture={:08X} fetch0={:08X} fetch1={:08X} v0=({:.2f},{:.2f}) uv0=({:.4f},{:.4f}) v1=({:.2f},{:.2f}) "
                "uv1=({:.4f},{:.4f}) v2=({:.2f},{:.2f}) uv2=({:.4f},{:.4f}) z={:.3f} w={:.3f}",
                texture, fetch != nullptr ? fetch[0] : 0u, fetch != nullptr ? fetch[1] : 0u, v[0][0], v[0][1], v[0][4], v[0][5],
                v[1][0], v[1][1], v[1][4], v[1][5], v[2][0], v[2][1], v[2][4], v[2][5], v[0][2], v[0][3]);
  }
  // Quad order top-left, top-right, bottom-right, bottom-left, as the text path expands its quads (vertices 0 and 2 diagonal).
  float quad[4][6] = {};
  for (std::size_t k = 0; k < 6; ++k) {
    quad[0][k] = v[0][k];
    quad[1][k] = v[1][k];
    quad[2][k] = v[1][k] + v[2][k] - v[0][k];
    quad[3][k] = v[2][k];
  }
  // The guest layout the batch expects (stride 28, big-endian words): x, y, z, w, ARGB, u, v. White, so the texture is the colour.
  std::uint8_t guest[4 * 28] = {};
  for (std::size_t i = 0; i < 4; ++i) {
    const float words[7] = {quad[i][0], quad[i][1], quad[i][2], quad[i][3], 0.f, quad[i][4], quad[i][5]};
    for (std::size_t k = 0; k < 7; ++k) {
      std::uint32_t word = 0;
      if (k == 4) {
        word = 0xFFFFFFFFu;
      } else {
        std::memcpy(&word, &words[k], sizeof(word));
      }
      std::uint8_t* p = guest + i * 28u + k * 4u;
      p[0] = std::uint8_t(word >> 24);
      p[1] = std::uint8_t(word >> 16);
      p[2] = std::uint8_t(word >> 8);
      p[3] = std::uint8_t(word);
    }
  }
  Append(guest, 4, address, texture, fetch, device, blend_control, 28u, 0u, alpha);
}

void AppendMenuArt(const MenuArtQuad& quad) {
  std::lock_guard guard(g_mutex);
  if (g_menu_art.size() >= kMaxBatchesPerFrame) return;
  g_menu_art.push_back(quad);
}

std::vector<MenuArtQuad> TakeMenuArt() {
  std::lock_guard guard(g_mutex);
  std::vector<MenuArtQuad> quads;
  quads.swap(g_menu_art);
  return quads;
}

std::size_t Pending() {
  std::lock_guard guard(g_mutex);
  return g_batches.size();
}

std::size_t PendingRelaxed() { return g_count.load(std::memory_order_relaxed); }
std::uint32_t LastAppendThread() { return g_append_thread.load(std::memory_order_relaxed); }

void Restate(std::size_t from, std::uint32_t blend_control, AlphaState alpha) {
  std::lock_guard guard(g_mutex);
  for (std::size_t i = from; i < g_batches.size(); ++i) {
    g_batches[i].blend_control = blend_control;
    g_batches[i].alpha = alpha;
  }
}

std::uint32_t AlphaBucket(std::size_t bucket) {
  std::lock_guard guard(g_mutex);
  return bucket < 5 ? g_alpha_buckets[bucket] : 0u;
}

std::uint8_t LastAlpha() { return g_last_alpha.load(std::memory_order_relaxed); }

}  // namespace thps::ui_batch
