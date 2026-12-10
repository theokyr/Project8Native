// The DrawPrimitiveUP text batches of one frame, each paired with its own sheet.
//
// A frame draws many strings - the menu alone draws dozens - and capturing one of them lands on whichever happens to be
// visible or invisible at that instant. The right shape is the one the title has: every batch between two presents is
// collected, each with the sheet its own draw sampled, and the presenter emits one packet per batch in draw order.
//
// State lives in `ui_batch_snapshot.cpp`; header-defined statics have cost this slice twice already.
#ifndef THPS_UI_BATCH_SNAPSHOT_H_
#define THPS_UI_BATCH_SNAPSHOT_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace thps::ui_batch {

// DrawPrimitiveUP calls seen so far. The caller increments one per call; BuildUiPackets reports the delta since its previous run, so
// "did this present drain batches that arrived for another" is answerable from the log.
inline std::atomic<std::uint64_t>& UpCalls() {
  static std::atomic<std::uint64_t> calls{0};
  return calls;
}


inline constexpr std::size_t kMaxBatchesPerFrame = 256;

struct AlphaState {
  bool known = false;
  std::uint32_t color_control = 0;
  std::uint32_t reference_bits = 0;
};

struct Batch {
  std::uint32_t id = 0;                      // sequence number, so a batch can be followed from Append to emit
  std::uint32_t render_target = 0;           // the device's RT0 object at the draw (device+12168; diagnostic: native_late_ui_layout_log)
  std::uint32_t thread = 0;                  // the appending thread (diagnostic: native_late_ui_layout_log)
  std::uint32_t alpha_at_append = 0;         // source[16] as the guest supplied it
  std::uint32_t count = 0;
  std::uint32_t vertex_address = 0;
  std::uint32_t texture = 0;                 // the texture object this batch's draw sampled (the text flush's chain, else stage 0)
  // The title's RB_BLENDCONTROL word at the draw. Blending is the title's state, not a fixed source-alpha: a full-screen black quad
  // drawn with one/one is a no-op, and source-alpha on the same quad covers the scene.
  std::uint32_t blend_control = 0x07060706u;
  // The title's alpha test at the draw (RB_COLORCONTROL, RB_ALPHA_REF), when the scene observers hold the raster. Unknown keeps the UI
  // fixture's own test; a fixed `alpha > 0.5` discarded every texel of the faint HUD art (the flourish under the stance sign, the special
  // bar's frame) the title draws with no alpha test and source-alpha blending.
  AlphaState alpha;
  // The six fetch-constant dwords of that texture object, at +0x1C: the words the uploader parses for size, format and tiling.
  std::uint32_t fetch[6] = {};
  std::vector<std::uint8_t> vertices;        // stride 28, host order: x, y, z, w, ARGB, u, v
  // A 36-byte draw (the dual-texture pair): its second UV per vertex (bytes 28-35, host order) and the stage-1 texture object it samples.
  std::vector<std::uint8_t> uv1;
  std::uint32_t texture1 = 0;
  std::vector<std::uint32_t> vertex_constants;  // 256 vec4s, absolute register indexed
};

// `stride` is the draw's own vertex stride (DrawPrimitiveUP's r7). The batch keeps the first 28 bytes of each vertex (x, y, z, w, ARGB, u, v); a draw whose vertices are
// longer (the trick HUD's text has 36 bytes) used to be read as if they were 28, so every vertex after the first was garbage.
void Append(const std::uint8_t* source, std::uint32_t count, std::uint32_t address, std::uint32_t texture,
            const std::uint32_t* fetch,
            const std::uint8_t* device, std::uint32_t blend_control = 0x07060706u, std::uint32_t stride = 28u,
            std::uint32_t texture1 = 0u, AlphaState alpha = {});
// A rect list (DrawPrimitiveUP, primitive 8, three vertices, stride 24: x, y, z, w, u, v, big-endian in guest memory). The rectangle
// is v0 (top-left), v1 (top-right), v2 (bottom-left); the fourth corner is v1 + v2 - v0. It is appended as a quad in the batch's own
// layout with white vertex colour, through Append, so it is drawn in draw order with the text.
void AppendRect(const std::uint8_t* source, std::uint32_t address, std::uint32_t texture, const std::uint32_t* fetch,
                const std::uint8_t* device, std::uint32_t blend_control = 0x07060706u, AlphaState alpha = {});
// Takes the batches collected since the last call and clears the list - one frame's worth.
std::vector<Batch> TakeFrame();

// The title's menu art: indexed quads (DrawIndexedPrimitive, primitive 13, four indices, base vertex 0). The geometry is copied at the
// call, in host order and in the quad's own index order, so the presenter can draw the art behind the text.
struct MenuArtQuad {
  std::array<std::uint8_t, 4 * 28> vertices{};  // four vertices in the 28-byte layout (x, y, z, w, ARGB, u, v), host order
  std::uint32_t texture = 0;                    // the texture object stage 0 held at the draw
  std::uint8_t alpha = 0;                       // the first vertex's colour alpha
};
void AppendMenuArt(const MenuArtQuad& quad);
// Takes the quads recorded since the last call and clears the list.
std::vector<MenuArtQuad> TakeMenuArt();
std::size_t Pending();
// Pending() without the lock (relaxed): exact on the thread that appends the batches, which is the thread that draws the scene.
std::size_t PendingRelaxed();
std::uint32_t LastAppendThread();   // the thread id of the last Append (0 before any)
// The batches appended from index `from` on take this blend and alpha test. The draw flushes its own raster inside the guest's call, so
// the state read before it is the previous draw's: the hook reads it again after the call and restates what that call appended.
void Restate(std::size_t from, std::uint32_t blend_control, AlphaState alpha);
std::uint32_t AlphaBucket(std::size_t bucket);
std::uint8_t LastAlpha();

}  // namespace thps::ui_batch

#endif  // THPS_UI_BATCH_SNAPSHOT_H_
