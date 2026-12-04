#pragma once

#include "draw_packet.h"
#include "title_scene_indices.h"
#include "title_scene_positions.h"
#include "title_scene_attributes.h"

#include <array>
#include <atomic>
#include <iomanip>
#include <sstream>
#include <string>
#include <cstdint>
#include <map>
#include <vector>

namespace thps::native_renderer {
// Host time spent converting scene packets, by stage (measurement; read by the native scene census). 0: material branch,
// 1: material textures, 2: material adapter, 3: adapter's untransformed build, 4: adapter's NDC tail.
extern std::atomic<std::uint64_t> g_scene_conversion_ns[12];
// native_convert_quiet: true skips those stage clocks - two clock_gettime and a fetch_add on one cache line the four converting threads
// share, ~10 times a record (0.67 ms of pool CPU a heavy present in dk404-cpu; the line feeds only native_session_profile's log) - and
// makes the converters' log-once counters read before they add (log_once below). Measurement only: no packet changes. Set once by the
// presenter at startup, before any conversion; read by the converters.
bool& convert_quiet_setting();
// A log-once counter: true for the first `limit` calls. Quiet, a saturated counter is only read (a fetch_add every record on a line four
// threads share was the cost, the same lines are logged); otherwise the old fetch_add every call.
inline bool log_once(std::atomic<std::uint32_t>& counter,std::uint32_t limit) {
    if(convert_quiet_setting() && counter.load(std::memory_order_relaxed)>=limit) return false;
    return counter.fetch_add(1,std::memory_order_relaxed)<limit;
}
// Every shape refusal names the pair it refused.
//
// The capture carries both shader hashes, so a run can say which shader was
// turned away without joining the draw inventory - and without that join's
// failure mode, where a plausible-looking pair gets attributed to a reason a
// different path produced. That is not hypothetical: the pair recorded against
// "no environment variant matched" resolves to gameplay_layered, which has a
// handling block, so the pair and the reason could not both be right and there
// was no way to tell which. Naming the pair here ends that class of doubt.
//
// Resolved, with the naming as the instrument: the contradicting pair was the
// environment vertex 0x0C9C861F0B07F49B with an unhandled pixel, not a
// gameplay_layered pair at all. The guard that refused it is the sole identity
// test among that branch's shape checks - it accepts two hardcoded pairs and
// reported "no environment variant matched", so every pair the adapter had never
// been taught arrived at the sweep as a shape failure. One term was dead outright:
// gameplay_environment is handled by an earlier block that returns on every path.
// Over one sweep, 43% of refusals were a vertex the adapter already handles paired
// with a pixel it had not been told about, which is the part a shape-driven
// dispatch recovers and an allowlist cannot.
//
// It lives in this header rather than beside its first user because more than
// one adapter refuses scene draws, and a refusal that names the pair in one
// family and not another is the same problem at a smaller scale.
inline std::string refused_pair(uint64_t vertex,uint64_t pixel) {
    std::ostringstream out;
    // Zero-padded to 16 digits, like every other hash in the registry, the draw
    // inventory and the tooling. Unpadded, a hash whose leading digit is zero prints
    // one character short - 0x05442FE55CB8DF37 came out as 0x5442FE55CB8DF37 - which
    // reads as a different number, does not match the registry by text, and cost me a
    // detour hunting a malformed row that did not exist. A name that is wrong about
    // its own digits is the failure this function exists to stop.
    out<<" vertex=0x"<<std::hex<<std::setfill('0')<<std::setw(16)<<vertex
       <<" pixel=0x"<<std::setw(16)<<pixel;
    return out.str();
}

// Retail interleaved vertex layouts shared by live admission and conversion.
// Zero means this is not one of the audited gameplay lighting families.
constexpr std::size_t gameplay_lit_vertex_stride(std::uint64_t vertex_shader) {
    switch (vertex_shader) {
    case 0xACF273A52EE8AC9Aull:
    case 0xF660E2C6F8C25B8Cull:
    case 0x4A2FFBEDD50E200Dull:
    case 0x36C3ED13036078EDull:
    case 0xBBD9FF1CA5D2A49Eull:
    case 0x73FCB3D9A8812F27ull: return 40;
    case 0x8066E5BA7C82AB10ull: return 36;
    case 0x7201670929BE650Bull: return 36;
    case 0x65D8783091AD4366ull: return 36;
    case 0x117ED964325D72C4ull: return 44;
    case 0x7490944DBC3D4B62ull: return 44;
    case 0xF11494320624E15Cull: return 44;
    case 0x7868734BBC76C399ull:
    case 0xEF0E19B166E9EA75ull: return 32;
    // 0xA6FF39AD88F92E30 shared this case and does not belong in it: its program
    // fetches at stride 7 words, 28 bytes, where 0x7868734BBC76C399 fetches at 8.
    // Grouping by "looks like the same family" is what put it here, and the guest
    // vertex buffer disagreed - a multiple of 28 is not a multiple of 32, which the
    // shape check reported as "not a whole number of 32-byte strides" thirty times a
    // zone. The declaration is the authority; this table is a copy of it, and this
    // copy was wrong.
    case 0xA6FF39AD88F92E30ull: return 28;
    case 0x8ACF7AAA9CA51833ull: return 24;
    case 0x5EF7D3976A2B9F53ull:
    case 0x1F67CCE34252F110ull:
    case 0x6B01094797BCB01Bull:
    case 0x408CA39199C01041ull: return 44;
    case 0x24A752FF1236C93Eull: return 52;
    case 0xA67094102B3B810Aull: return 48;
    case 0x1B0C072A3A86CE60ull: return 48;
    case 0xEEB60DC788FC7901ull: return 48;
    case 0x206488F3A45E6EB8ull: return 48;
    case 0xE12F4482848FA2F0ull: return 48;
    // The third family, keyed by vertex like the rows above. Two of these declare
    // 0x8066E5BA7C82AB10's fetch layout (formats 57, 16, 16, 6, 31, 31) and two declare
    // 0x0C9C861F0B07F49B's (57, 16, 6, 31, 31, 31); only the stride differs, which is
    // what this table is for. The offsets those layouts imply are derived at the call
    // site from the declaration rather than repeated here.
    case 0x9D204F4DF91FAB64ull: return 40;
    case 0x60C8B50E73C76C03ull: return 44;
    case 0x96B14AFDAFF78D48ull: return 48;
    case 0xBD46E0785E89B986ull: return 36;
    default: return 0;
    }
}

// The vertex-side layout of a scene environment draw, keyed by the vertex shader.
//
// Keyed by the vertex alone, deliberately. These six numbers - the guest stride, the
// colour attribute's offset and the three uv pairs' offsets - are properties of the
// vertex program's fetch description, not of the draw's pair. The branch used to
// require an exact pair, so the environment vertex 0x0C9C861F0B07F49B needed an entry
// per pixel shader it was ever seen with (seven, hand-added), and in sweep 5 43% of
// the refusals reaching this branch were a vertex in this table with a pixel that
// was not.
//
// The family is decided here and only here, and stride is not the test. The
// gameplay-lit vertex 0xE12F4482848FA2F0 above has a declared stride of 48 - the same
// as the second entry below - and it reaches this branch whenever its pixel is
// unrecognised, so a lookup that admitted it on stride would put a gameplay-lit draw
// through the environment path, which differs from it in more than stride.
struct EnvironmentVertexLayout {
    std::size_t stride;
    std::size_t color;
    std::size_t uv0, uv1, uv2;
};

constexpr bool environment_vertex_layout(std::uint64_t vertex_shader, EnvironmentVertexLayout& out) {
    switch (vertex_shader) {
    case 0x117ED964325D72C4ull: out = {44, 20, 28, 36, 40}; return true;
    case 0x0C9C861F0B07F49Bull: out = {48, 16, 20, 40, 44}; return true;
    // The four below are one layout, read from their own microcode rather than inferred:
    // every one fetches 57@0, 16@3, 16@4, 6@5 and format-31 pairs from word 6. So the colour
    // is byte 20 and the first three uv pairs are at 24, 28 and 32 - the same shape as
    // 8066E5BA7C82AB10, which the stride table above already carries at 36 bytes. The three
    // that fetch more pairs (four for two of them, five for 163FF9EE) keep their extras in
    // the same place; this struct names three, which is what the branch reads.
    case 0x8066E5BA7C82AB10ull: out = {36, 20, 24, 28, 32}; return true;
    case 0x5A70D05F9714FC09ull: out = {40, 20, 24, 28, 32}; return true;
    case 0xBBD9FF1CA5D2A49Eull: out = {40, 20, 24, 28, 32}; return true;
    case 0x163FF9EE2835ADADull: out = {44, 20, 24, 28, 32}; return true;
    // 7B15B2A22B8B974B is 0C9C861F0B07F49B's shape instead: 57@0, 16@3, 6@4 and pairs from
    // word 5, so the colour is byte 16 and the pairs start at 20. One format-16 field rather
    // than two, which is the difference that matters - there is no tangent to read.
    case 0x7B15B2A22B8B974Bull: out = {40, 16, 20, 24, 28}; return true;
    // The four below came out of the zones that still refused, each read from its own
    // microcode with `xenos-parsed-dump --vertex` rather than inferred from a neighbour. The
    // dump names every fetch declaration as format/word, and the stride is the stride_words
    // all of them agree on:
    //
    //   99604447b481a281  9 words  57@0  16@3  **6@4**  31@5 31@6 31@7 31@8
    //   ae4ec23fc8ca822a 10 words  57@0  16@3  **6@4**  31@5 31@6 31@7 31@8 31@9
    //   b19242f437592601 10 words  57@0  16@3  16@4  **6@5**  31@6 31@7 31@8 31@9
    //   6b01094797bcb01b 11 words  57@0  16@3  16@4  **6@5**  31@6 31@7 31@8 31@9 31@10
    //
    // So the first two carry the colour at word 4 (byte 16) with three pairs from word 5, and
    // the last two carry it at word 5 (byte 20) with three pairs from word 6. Two format-16
    // fields for those two, which is the tangent the branch reads; one for the first two,
    // which is the shape 7B15B2A22B8B974B already has.
    case 0x99604447B481A281ull: out = {36, 16, 20, 24, 28}; return true;
    case 0xAE4EC23FC8CA822Aull: out = {40, 16, 20, 24, 28}; return true;
    case 0xB19242F437592601ull: out = {40, 20, 24, 28, 32}; return true;
    case 0x6B01094797BCB01Bull: out = {44, 20, 24, 28, 32}; return true;
    // 2EB5814100655522 is the one shape the struct cannot describe on its own: its microcode
    // is 57@0, 6@4 and **two** format-31 pairs at words 5 and 6, on a 7-word stride - colour at
    // byte 16, pairs at 20 and 24, and nothing else. The branch writes three texture
    // coordinates, so a third fixed offset would either read past the vertex or repeat one of
    // the two and call it a third. It was held out until the branch read the pairs the
    // declaration carries instead of three fixed positions; the uv fields here are now the
    // fallback for a capture that declares none, and a zero means absent rather than byte 0,
    // which is safe because byte 0 is the position's first word and never a uv pair.
    case 0x2EB5814100655522ull: out = {28, 16, 20, 24, 0}; return true;
    default: return false;
    }
}

struct SceneColorCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_vertices;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> vertex_constants;
    std::optional<std::array<uint32_t,4>> pixel_constant255;
    std::uint32_t alpha_reference_bits = 0;
    std::array<float, 6> viewport{};
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t vertex_fetch = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t mode_control = 0;
    std::uint32_t blend_control = 0;
    std::uint32_t clip_control = 0;
    std::uint32_t vte_control = 0;
    std::uint32_t raster_control = 0;
};

// Empty only after validated finite triangles are clipped away under the
// qualified D3D homogeneous clip/vertex convention. Invalid input still throws.
std::optional<DrawPacket> prepare_scene_color_capture(SceneColorCapture capture,
                                     ShaderArtifact vertex_shader,
                                     ShaderArtifact pixel_shader);
DrawPacket adapt_scene_color_capture(SceneColorCapture capture,
                                     ShaderArtifact vertex_shader,
                                     ShaderArtifact pixel_shader);

struct SceneSkyCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_vertices;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> vertex_constants;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> pixel_constants;
    TexturePacket texture;
    bool native_depth=false; // Dedicated native depth attachment consumer.
    uint64_t depth_resolve_order=0;
    std::array<float, 6> viewport{};
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t vertex_fetch = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t alpha_reference_bits = 0;
    std::uint32_t blend_control = 0;
};

DrawPacket adapt_scene_sky_capture(SceneSkyCapture capture,
                                   ShaderArtifact vertex_shader,
                                   ShaderArtifact pixel_shader);

struct SceneTexturedCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_vertices;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> vertex_constants;
    TexturePacket texture;
    std::array<float, 6> viewport{};
    std::array<float, 3> ndc_scale{1.f, -1.f, 1.f};
    std::array<float, 3> ndc_offset{};
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t vertex_fetch = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t mode_control = 0;
    std::uint32_t blend_control = 0;
    std::optional<std::array<std::uint32_t,4>> pixel_color;
    std::uint32_t alpha_reference_bits = 0;
    std::optional<std::array<std::int32_t,4>> scissor;
};

std::optional<DrawPacket> adapt_scene_textured_capture(SceneTexturedCapture capture,
                                                       ShaderArtifact vertex_shader,
                                                       ShaderArtifact pixel_shader);
// Full DE49/1594 modulation: retain clip W, source color bytes, pixel c0 and
// the captured alpha/blend state. The legacy fixture adapter above is retained
// for old inputs which did not capture the pixel constant bank.
std::optional<DrawPacket> adapt_scene_world_textured_capture(SceneTexturedCapture capture,
                                                          ShaderArtifact vertex_shader,
                                                          ShaderArtifact pixel_shader);

struct SceneDepthCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_positions;
    std::vector<std::uint8_t> guest_attributes;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> vertex_constants;
    TexturePacket texture;
    std::array<float, 6> viewport{};
    std::uint32_t samples = 0; // Required attachment sample count from the surface.
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t position_fetch = 0;
    std::uint32_t position_stride = 24;
    std::uint32_t attribute_fetch = 0;
    std::uint32_t attribute_stride = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t raster_control = 0;
    std::uint32_t clip_control = 0;   // PA_CL_CLIP_CNTL: bit 16 (clip_disable) clamps depth instead of clipping, as the SDK's pipeline does
    std::array<float,2> ndc_offset{};
    std::uint32_t alpha_reference_bits = 0;
    float depth_bias_constant_factor = 0;
    float depth_bias_slope_factor = 0;
    bool textured = false;
};

DrawPacket adapt_scene_depth_capture(SceneDepthCapture capture,
                                     ShaderArtifact vertex_shader,
                                     ShaderArtifact pixel_shader);

struct SceneAtmosphereCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_vertices;
    std::map<std::uint32_t, std::array<std::uint32_t, 4>> vertex_constants;
    std::array<TexturePacket, 2> textures;
    std::array<float, 6> viewport{};
    std::array<float, 3> ndc_scale{1.f, -1.f, 1.f};
    std::array<float, 3> ndc_offset{};
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t vertex_fetch = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t alpha_reference_bits = 0;
    std::uint32_t blend_control = 0;
    std::uint32_t raster_control = 0;
};

// Returns nullopt when the audited clipping convention removed the whole
// polygon, which the caller records as a no-op. Throws for shape or state.
std::optional<DrawPacket> prepare_scene_atmosphere_capture(SceneAtmosphereCapture capture,
                                                          ShaderArtifact vertex_shader,
                                                          ShaderArtifact pixel_shader);
DrawPacket adapt_scene_atmosphere_capture(SceneAtmosphereCapture capture,
                                          ShaderArtifact vertex_shader,
                                          ShaderArtifact pixel_shader);

struct SceneMaterialCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices;
    std::vector<std::uint8_t> guest_attributes;
    std::vector<std::uint8_t> guest_positions;
    std::array<std::array<std::uint32_t, 4>, 256> vertex_constants{};
    std::array<std::array<std::uint32_t, 4>, 256> pixel_constants{};
    std::vector<TexturePacket> textures;
    // The product path compacts every packet at once, and the default attachments it would build here are the ones compaction
    // reads back as `initial_clear = {}`. With this set, the packet carries that clear directly and the 10 MB of default
    // snapshots are never built. Off, the adapter builds them as it always did.
    bool elide_default_snapshots = false;
    // How many material maps the recipe declares. The staging admits this many, not a fixed
    // six: `asset_mask` is the map set - scene_material_7410's is 0x7f, seven maps, exactly
    // the seven its fragment samples at bindings 0..12 - and the descriptor space below
    // binding 14 is otherwise empty for this path, so seven fits where six was a number
    // somebody wrote down. Zero means a stub capture that declares nothing, and the shape
    // check falls back to the historical six.
    std::uint32_t declared_textures = 0;
    std::array<float, 6> viewport{};
    std::array<float, 3> ndc_scale{1.f, -1.f, 1.f};
    std::array<float, 3> ndc_offset{};
    std::uint32_t primitive = 0;
    std::uint32_t index_element_size = 0;
    std::uint32_t attribute_fetch = 0;
    std::uint32_t position_fetch = 0;
    std::uint32_t attribute_stride = 0;
    std::int32_t index_offset = 0;
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t mode_control = 0;
    std::uint32_t raster_control = 0;
    std::uint32_t alpha_reference_bits = 0;
    std::uint32_t blend_control = 0;
};

// Xenos vertex exports are guest clip coordinates. The SDK translator applies
// the captured guest-to-host NDC tail to every VS before host rasterization.
void apply_scene_material_ndc_tail(DrawPacket& packet,
    const std::array<float,3>& scale,const std::array<float,3>& offset);

DrawPacket adapt_scene_material_capture(SceneMaterialCapture capture,
                                        ShaderArtifact vertex_shader,
                                        ShaderArtifact pixel_shader);

struct SceneEnvironmentCapture {
    // As SceneMaterialCapture::elide_default_snapshots: the default attachments are carried as `initial_clear = {}` instead of
    // being built here, then read back and freed by compaction. Off, the adapter builds them as it always did.
    bool elide_default_snapshots = false;
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::optional<std::array<uint32_t,40>> shader_controls;
    std::uint64_t frame = 0, order = 0;
    std::uint64_t vertex_shader_hash = 0, pixel_shader_hash = 0;
    std::vector<std::uint8_t> guest_indices, guest_vertices;
    std::array<std::array<std::uint32_t, 4>, 256> vertex_constants{};
    std::array<std::array<std::uint32_t, 4>, 256> pixel_constants{};
    std::vector<TexturePacket> textures;
    std::array<float, 6> viewport{};
    std::array<float,3> ndc_scale{1.f,-1.f,1.f},ndc_offset{};
    // The attachment's sample count from the draw's own raster state (RB_SURFACE_INFO::msaa_samples: 0 is 1x, 1 is 2x). The assembly below builds its
    // default snapshots for 2x - every environment draw was into RT0, which is 2x on this title - so 2 is the default that keeps a fixture capture (no
    // raster state) unchanged. A draw into a depth-only cascade is 1x, and a packet that claimed 2x against it refused the whole frame.
    std::uint32_t samples = 2;
    std::uint32_t primitive = 0, index_element_size = 0, vertex_fetch = 0;
    std::uint32_t color_mask = 0, depth_control = 0, color_control = 0, blend_control = 0;
    std::uint32_t alpha_reference_bits = 0;
    std::uint32_t mode_control = 0, clip_control = 0, vte_control = 0, raster_control = 0;
    float depth_bias_constant_factor = 0, depth_bias_slope_factor = 0;
};

// Empty means finite indexed geometry was removed by the audited homogeneous
// clipping convention. Invalid input and unsupported state still throw.
std::optional<DrawPacket> prepare_scene_environment_capture(SceneEnvironmentCapture capture,
    ShaderArtifact vertex_shader,ShaderArtifact pixel_shader);
// The missing-material checker (native_missing_material_checker). A scene draw whose pair has no recipe has positions and a transform in the same streams
// the environment family reads, so it is drawn with the environment vertex program's 44-byte layout over the decoded position stream, the checker fragment
// and no textures. The guest's attribute bytes are synthesized as zeros because the checker reads none of them; the geometry, transform constants, target and
// depth state are the draw's own. Returns nullopt when the draw carries no decoded positions.
std::optional<DrawPacket> prepare_missing_material_checker(SceneEnvironmentCapture capture,
    ShaderArtifact vertex_shader,ShaderArtifact pixel_shader);
DrawPacket adapt_scene_environment_capture(SceneEnvironmentCapture capture,
                                            ShaderArtifact vertex_shader,
                                            ShaderArtifact pixel_shader);

}
