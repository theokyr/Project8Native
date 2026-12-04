#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
namespace thps::native_renderer {
// Inspect the actual native artifact, including retained older MS shaders.
// Absent bindings are unused; storage images and arrayed cubes are refused.
// `arrayed` is a 2D image sampled as a 2D array: the offline translator declares
// every 2D fetch that way (with the layer coordinate 0 for a non-stacked
// texture), so a translated program's textures need an array view to sample.
struct SpirvSampledImage {bool cube=false,multisampled=false,arrayed=false;};
// A non-zero digest (ShaderArtifact::spirv_digest) memoises the answer per shader and binding: the scan walks every word of the program and builds a
// node map, and a draw asked it once per texture binding (a few microseconds each, thousands a present).
std::optional<SpirvSampledImage> spirv_sampled_image(std::span<const uint32_t>,uint32_t set,uint32_t binding,uint64_t digest=0);
// native_first_sight_lean bit 1 (entry-cost round, 2026-11-06): a digest's first question scans the program once for every set / binding it declares
// and keeps the answers in one memo all threads share (behind each thread's own memo, which stays the first look). Without it each thread scanned
// the whole program once per binding: at inschool's first present (63 new pairs) the converters' scans were ~22 ms of CPU of the record tail the
// presenter waits for (pr563is-ctl). The answers are the per-binding scan's, an error included (a malformed program still throws on every ask).
bool& spirv_shared_scan_setting();
// native_first_sight_lean bit 2: the once-per-pair stderr dumps of a pair's first draw (the converters' 'translated system constants' block, ~50 lines
// a pair under one global mutex; the pair upgrade's 'scene translated pair' line; the presenter's 'translated draw' line) are not written.
bool& first_sight_quiet_setting();
// native_first_sight_lean bit 4: native_texture_preupload also makes each held image's view in the load-screen pass (a 2D array view for a 2D
// image, the translator's shape for every 2D fetch; a cube view for a cube), the view the bind takes with the image when it needs that view (the
// same description on the same image); a bind that needs the plain view destroys the unused one (never bound). Without it the bind made the view
// inside the entry present (~600 views at inschool's first present).
bool& preupload_views_setting();
// Shadow callers still require a 2D interface.
std::optional<bool> spirv_image_multisampled(std::span<const uint32_t>,uint32_t set,uint32_t binding,uint64_t digest=0);
// Every set binding the program declares whose variable is an image or a sampled image, ascending and deduplicated. The layout and the bind loop must
// cover exactly these: a family table is a hand-maintained subset, and a draw that reads a slot the table omits is an invalid-descriptor draw.
std::vector<uint32_t> spirv_sampled_bindings(std::span<const uint32_t>,uint32_t set,uint64_t digest=0);
// Every set binding the program declares whose variable is a constant or storage block. A layout that types such a slot as a texture (or the reverse) is
// VUID-VkGraphicsPipelineCreateInfo-layout-07990, and a block the bind loop never writes is 08114 - both seen on 2026-10-21.
std::vector<uint32_t> spirv_buffer_bindings(std::span<const uint32_t>,uint32_t set,uint64_t digest=0);
// Every input location a vertex program declares, ascending. A pipeline must describe an attribute for each of them
// (VUID-VkGraphicsPipelineCreateInfo-Input-07904): the element tables here are per family, and a translated family can declare more UVs than its table
// has, which left locations 5..14 with no attribute description at all.
std::vector<uint32_t> spirv_vertex_input_locations(std::span<const uint32_t>,uint64_t digest=0);
}
