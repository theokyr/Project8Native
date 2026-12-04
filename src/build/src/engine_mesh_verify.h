// Verify mode (native_engine_mesh_verify, default 0 = off): phase 2a of the engine-level render hook
// (recomp/notes/native-renderer/engine-render-hook-scoping-2026-11-05.md). Product output is unchanged: the title and today's capture still
// draw everything; this only compares.
//
// Guest side (the render thread). At the mesh drawer's entry (sub_82359E88, reached only through sub_8235A0F8, matched) a call is covered when
// the walk dispatched a world mesh (return 0x8235AC40 = item type 1), the stream-0 override is clear, the world matrix at render state +0 is the
// identity, and the mesh draws through the plain branch (no custom draw at +112, no shells). Its persistent key is the mesh pointer plus the
// mesh's validation words (vertex / index buffer, declaration, material, primitive type and count, stride, flags, custom-draw / outline bytes),
// the level epoch (bumped by the zone-streaming commands, pakman_trace_hooks.h) and the view (the walk's manager / pass and the request) -
// never the bare address (dv412 / dv413). Every indexed draw the covered call submits is tagged (sub 0 the mesh draw, 1 the outline draw).
//
// Converter side (ConvertRecord, any converting thread). A tagged record's converted packet is the draw today's path issues. The persistent
// object for its key holds what a persistent path would issue, built at first sight: the program pair, the pipeline's render state, the
// texture bindings, the fetch block, the geometry and draw parameters, the pass target, viewport / scissor and system constants. Per frame the
// persistent path would take the constants from the title's observed state, so the constant classes are characterised (which registers move
// between sightings), not expected to repeat. Each class is compared field by field; a mismatch is counted, the field that differed goes into
// that class's histogram, a sample is written, and the object takes the new value (it is rebuilt), so a count is a change between sightings.
// Model 2 keys the static classes additionally by the draw's pipeline-relevant raster words (the inherited render state of the title's
// set-if-different caches), so its counts say what the key would have to include. Model 4 keys model 1 by the pass select the walk's
// depth term (sub_823750D8) left for this mesh (data_82816D14: 3 = the near variant when the view's near flag is set and the sphere is
// closer than data_826E6A00), which picks the shader variant in sub_82357268; model 5 keys by both the pass select and the raster words.
// Model 3 is model 1 without the epoch: whether the
// validation words alone keep a reused address from drawing another mesh's state across zone loads (dv412 / dv413). Constants (as one
// hash a register) are kept and compared in model 1 only; objects of an older epoch are dropped (models 1 / 2), and a shard past 4,096
// objects is emptied, so memory stays bounded.
// Also checked directly against the engine's own words: the packet's draw parameters against the mesh's primitive type and count.
//
// Output: native_engine_mesh_verify_file (default engine-mesh-verify.jsonl beside the log), JSON lines: "sum" every ~5 s (counters per class
// and model, field histograms, guest-side cover counts, objects, the verify's own time), "mis" samples. profile-analysis/engine_mesh_verify.py
// reads it; deck_level_run.sh brings it home.
#ifndef THPS_ENGINE_MESH_VERIFY_H_
#define THPS_ENGINE_MESH_VERIFY_H_

#include <rex/cvar.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

REXCVAR_DECLARE(uint32_t, native_engine_mesh_verify);
REXCVAR_DECLARE(uint32_t, native_engine_mesh);
REXCVAR_DECLARE(uint32_t, native_engine_mesh_instances);
REXCVAR_DECLARE(bool, native_engine_mesh_world);

namespace thps::native_renderer {
struct DrawPacket;
class TitleRasterState;
}  // namespace thps::native_renderer

namespace thps::engine_mesh_verify {

// The engine-level identity a covered draw carries in its record (SceneRecord::engine_tag).
struct Tag {
  std::uint64_t key = 0;        // mesh pointer, validation words, epoch, view, sub (hashed)
  std::uint64_t mesh_key = 0;   // the same without the validation words: names the slot a changed mesh would reuse
  std::uint64_t key_no_epoch = 0;   // mesh, validation words, view, sub: model 3 (is the epoch needed?)
  std::uint32_t mesh = 0;
  std::uint32_t epoch = 0;
  std::uint32_t view = 0;       // hash of manager / pass / request
  std::uint32_t seq = 0;        // covered calls on the guest thread so far
  std::uint16_t prim_count = 0; // mesh+36
  std::uint8_t prim_type = 0;   // mesh+40 (low byte)
  std::uint8_t sub = 0;         // the call's n-th indexed draw
  std::uint8_t valid = 0;
  std::uint8_t outline = 0;     // mesh+57 != 0
  std::uint8_t pass_select = 0; // data_82816D14 at the call: sub_823750D8's near / far variant select (3 / 0), which 82357268 reads
  std::uint8_t kind = 0;        // 0 world mesh (walk item type 1), 1 instance mesh (item type 4 / 512; phase 3)
  std::uint32_t owner = 0;      // instances: the item's owner (item+56; its +102 bit 1 lights the draw); 0 for world meshes
  std::uint32_t world = 0;      // instances: a hash of the world matrix at render state +0 (sub_823686A8(0, item+48)); 0 for world meshes
};

inline std::atomic<std::uint32_t> g_epoch{1};
inline void NoteZoneEvent() noexcept { g_epoch.fetch_add(1, std::memory_order_relaxed); }

// Tagging (the guest half) runs for the verify mode and for phase 2b's persistent path (native_engine_mesh, native_scene_draw.cpp).
inline bool VerifyOn() noexcept {
  static const bool on = REXCVAR_GET(native_engine_mesh_verify) != 0u;
  return on;
}
inline bool Enabled() noexcept {
  static const bool on = VerifyOn() || REXCVAR_GET(native_engine_mesh) != 0u;
  return on;
}
// Phase 3 (native_engine_mesh_instances): instance meshes too. 0 off; 1 tagged with the world-mesh key (one object for every instance of a
// mesh in a view); 2 the key also names the item's owner (item+56). native_engine_mesh_world=false leaves world meshes untagged (a verify run
// of the instances alone).
inline std::uint32_t InstancesMode() noexcept {
  static const std::uint32_t mode = std::min<std::uint32_t>(REXCVAR_GET(native_engine_mesh_instances), 2u);
  return mode;
}
inline bool WorldOn() noexcept {
  static const bool on = REXCVAR_GET(native_engine_mesh_world);
  return on;
}

// Guest-side counts (render thread writes, the summary reads; relaxed).
struct GuestCounts {
  std::atomic<std::uint64_t> calls{0}, covered{0}, not_world{0}, override_set{0}, not_identity{0}, custom_draw{0}, shells{0}, implausible{0},
      empty{0}, tagged{0}, untagged_calls{0}, indexed_calls{0}, instances{0}, instance_override{0};
};
inline GuestCounts& Guest() {
  static GuestCounts counts;
  return counts;
}

struct Cover {
  bool active = false;
  Tag tag;
  std::uint32_t draws = 0;       // tagged draws in this call
  std::uint32_t indexed = 0;     // indexed draw calls in this call (tagged or not)
  std::uint32_t seq = 0;
};
inline thread_local Cover t_cover;

inline std::uint32_t BeLoad32(const std::uint8_t* base, std::uint32_t address) noexcept {
  std::uint32_t raw;
  std::memcpy(&raw, base + address, sizeof(raw));
  return __builtin_bswap32(raw);
}
inline bool GuestPointer(std::uint32_t address) noexcept { return (address & 3u) == 0 && address >= 0x10000000u && address < 0xE0000000u; }
inline std::uint64_t Mix(std::uint64_t h, std::uint64_t v) noexcept {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h * 0xBF58476D1CE4E5B9ull;
}

// At sub_82359E88's entry (r3 mesh, lr the walk's return, r4 the request, r30 the walk's item: 8235A0F8 keeps it). Returns whether the call
// is covered. `walk_rs` / `walk_idx`: the current walk's manager and pass (flight::g_walk).
// Instance meshes (phase 3): the walk's type 4 / 512 dispatch (8235AA00 at 0x8235AE80..AF48) sets the world matrix from item+48
// (sub_823686A8(0, .., 1)), runs the depth term, sets the stream-0 override (state+15092 = item+16 when item+60, else 0), lights the draw from
// item+8 when the owner's (item+56) +102 bit 1 is set, then calls 8235A0F8 with the same request as a world mesh. The world matrix and the
// light set reach the draw only as shader constants, which every persistent hit takes per draw (the lean registers); an overridden stream
// (CPU-skinned / morphed vertices, a new buffer every frame) is not covered.
inline bool BeginMesh(std::uint32_t mesh, std::uint32_t lr, std::uint32_t request, std::uint32_t walk_rs, std::uint32_t walk_idx,
                      std::uint32_t item, const std::uint8_t* base) noexcept {
  if (!Enabled()) return false;
  auto& g = Guest();
  g.calls.fetch_add(1, std::memory_order_relaxed);
  constexpr std::uint32_t kRenderState = 0x827F0050u;
  const bool instance = lr == 0x8235AF48u;
  if (instance ? InstancesMode() == 0u : (lr != 0x8235AC40u || !WorldOn())) {   // the walk's type-1 dispatch returns to 0x8235AC40
    g.not_world.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (!GuestPointer(mesh) || (instance && !GuestPointer(item))) {
    g.implausible.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (BeLoad32(base, kRenderState + 15092u) != 0u) {
    (instance ? g.instance_override : g.override_set).fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  std::uint32_t owner = 0, world = 0;
  if (instance) {
    owner = BeLoad32(base, item + 56u);
    std::uint64_t h = 0x776F726Cull;
    for (std::uint32_t i = 0; i < 16u; ++i) h = Mix(h, BeLoad32(base, kRenderState + 4u * i));
    world = std::uint32_t(h >> 32) | 1u;
  } else {
    for (std::uint32_t i = 0; i < 16u; ++i) {
      const std::uint32_t word = BeLoad32(base, kRenderState + 4u * i);
      if (word != ((i % 5u) == 0u ? 0x3F800000u : 0u)) {
        g.not_identity.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
    }
  }
  const std::uint32_t flags = BeLoad32(base, mesh + 16u), material = BeLoad32(base, mesh + 20u);
  const std::uint32_t prim_word = BeLoad32(base, mesh + 36u);   // u16 primitives at +36
  const std::uint16_t primitives = std::uint16_t(prim_word >> 16);
  const std::uint32_t prim_type = BeLoad32(base, mesh + 40u);
  const std::uint32_t outline = BeLoad32(base, mesh + 56u);     // +56 blend, +57 shader (bytes)
  const std::uint32_t vb = BeLoad32(base, mesh + 64u), decl = BeLoad32(base, mesh + 84u);
  const std::uint32_t stride_word = BeLoad32(base, mesh + 88u);   // +90 u8 stride
  const std::uint32_t ib = BeLoad32(base, mesh + 92u), custom_draw = BeLoad32(base, mesh + 112u);
  if (primitives == 0u) {
    g.empty.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (custom_draw != 0u) {
    g.custom_draw.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (!GuestPointer(material)) {
    g.implausible.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const std::uint32_t material_flags = BeLoad32(base, material + 304u);
  if (material_flags & 0x200u) {
    // 82359E88's shells test: [[material+300]+4]+12 bit 0x100
    const std::uint32_t custom = BeLoad32(base, material + 300u);
    const std::uint32_t nested = GuestPointer(custom) ? BeLoad32(base, custom + 4u) : 0u;
    if (!GuestPointer(nested) || (BeLoad32(base, nested + 12u) & 0x100u) != 0u) {
      g.shells.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
  }
  std::uint64_t validation = 0x6D657368ull;
  for (const std::uint64_t v : {std::uint64_t(flags), std::uint64_t(material), std::uint64_t(prim_word), std::uint64_t(prim_type),
                                std::uint64_t(outline), std::uint64_t(vb), std::uint64_t(decl), std::uint64_t(stride_word), std::uint64_t(ib),
                                std::uint64_t(material_flags)})
    validation = Mix(validation, v);
  const std::uint32_t view = std::uint32_t(Mix(Mix(Mix(0x76696577ull, walk_rs), walk_idx), request) >> 32);
  const std::uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
  Cover& c = t_cover;
  c.active = true;
  c.draws = 0;
  c.indexed = 0;
  c.tag = Tag{};
  c.tag.mesh = mesh;
  c.tag.epoch = epoch;
  c.tag.view = view;
  c.tag.seq = c.seq++;
  c.tag.prim_count = primitives;
  c.tag.prim_type = std::uint8_t(prim_type);
  c.tag.outline = std::uint8_t((outline >> 16) & 0xFFu) != 0u ? 1u : 0u;
  c.tag.pass_select = std::uint8_t(BeLoad32(base, 0x82816D14u));
  c.tag.kind = instance ? 1u : 0u;
  c.tag.owner = owner;
  c.tag.world = world;
  c.tag.mesh_key = Mix(Mix(Mix(0x6B6579ull, mesh), epoch), view);
  c.tag.key = Mix(c.tag.mesh_key, validation);
  c.tag.key_no_epoch = Mix(Mix(Mix(0x6E6F65ull, mesh), view), validation);
  c.tag.valid = 1;
  g.covered.fetch_add(1, std::memory_order_relaxed);
  if (instance) g.instances.fetch_add(1, std::memory_order_relaxed);
  return true;
}
inline void EndMesh() noexcept {
  Cover& c = t_cover;
  if (c.active && c.draws == 0u) Guest().untagged_calls.fetch_add(1, std::memory_order_relaxed);
  c.active = false;
}
// At the indexed draw entry (sub_823B4710's hook), before anything else: counts the covered call's draws whether or not they are captured.
inline void NoteIndexedCall() noexcept {
  if (t_cover.active) {
    ++t_cover.indexed;
    Guest().indexed_calls.fetch_add(1, std::memory_order_relaxed);
  }
}
// SubmitIndexedDraw / SubmitDrawPrimitive: the tag the new record carries (invalid outside a covered call).
inline Tag TakeDrawTag() noexcept {
  Cover& c = t_cover;
  if (!c.active) return Tag{};
  Tag tag = c.tag;
  tag.sub = std::uint8_t(c.draws < 255u ? c.draws : 255u);
  tag.key = Mix(tag.key, tag.sub);
  tag.mesh_key = Mix(tag.mesh_key, tag.sub);
  tag.key_no_epoch = Mix(tag.key_no_epoch, tag.sub);
  ++c.draws;
  Guest().tagged.fetch_add(1, std::memory_order_relaxed);
  return tag;
}

// Converter side (engine_mesh_verify in native_scene_draw.cpp). `packet` null: the record was refused (`refusal` says why).
void Compare(const Tag& tag, const thps::native_renderer::DrawPacket* packet, const thps::native_renderer::TitleRasterState& raster,
             std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t first_index, std::uint32_t index_count,
             std::uint32_t render_target, const char* refusal) noexcept;

}  // namespace thps::engine_mesh_verify

#endif  // THPS_ENGINE_MESH_VERIFY_H_
