#include "native_hot_log.h"
#include "native_runtime_core.h"
#include "native_tail_timing.h"
#include "guest_clear_color.h"
#include "png_writer.h"
#include "ui_batch_snapshot.h"
#include "menu_draw_census.h"
#include "native_rt_census.h"
#include "native_scene_draw.h"
#include "report_pack.h"

#include <SDL3/SDL_video.h>
#include "native_cpu_profile.h"
#include "async_measure_io.h"

#include <rex/memory.h>
#include <rex/system/xmemory.h>
#include <rex/runtime.h>

#include <rex/cvar.h>
#include <rex/logging/api.h>   // native_log_flush_warn
#if !defined(THPS_P8_SDK_UPSTREAM)
#include <spdlog/spdlog.h>
#endif
#include "native_presenter_lifetime.h"
REXCVAR_DECLARE(bool, native_async_measure_io);   // native_runtime_core.cpp (async_measure_io.h)
#include <array>
#include <atomic>
#include <chrono>

namespace thps::native_presenter {
// native_vblank_display_lock: the presenter's latest correction and when it was written (steady ns). In every build: the DPC asks for it
// (TakeDisplayLockCorrectionUs, at the end of this file).
std::atomic<std::int32_t> g_display_lock_correction_us{0};
std::atomic<std::uint64_t> g_display_lock_stamp_ns{0};
}  // namespace thps::native_presenter

#ifdef THPS_NATIVE_PRESENTER

#include <exception>
#include <unistd.h>
#include <dlfcn.h>   // native_renderdoc_frames: the RenderDoc layer's in-application API
#include <sys/resource.h>   // PresentTimings: the presenter thread's minor faults (getrusage RUSAGE_THREAD)
#include <memory>

#include "native_renderer/renderer.h"
#include "native_renderer/plume_backend.h"   // DeviceLost: a lost device is terminal for the run, not a session to recover
#include "native_renderer/scene_translated_capture.h"   // lean_packed_blocks_setting
#include "native_renderer/title_scene_inputs.h"   // index_memo_shared_setting
#include "native_renderer/scene_color_capture_adapter.h"   // convert_quiet_setting (native_convert_quiet)
#include "native_renderer/spirv_image_binding.h"   // native_first_sight_lean: spirv_shared_scan_setting, first_sight_quiet_setting
#include "native_renderer/draw_packet.h"
#include "native_renderer/spirv_output_swap.h"   // native_offscreen_pass: an MRT program's oC1 as the pass's only output
#include "native_renderer/title_postfx_graph.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <pthread.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_set>
#include <string>
#include <unordered_map>
#include <vector>

#include <format>
#include <xxhash.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(native_ui_fit_target, true, "Native",

                    "Lay the UI out in the title's 1040x584 target space and stretch it to the window, as the scene is. Off draws it 1:1 in the window's "
                    "top-left (about 81% of the window).");

REXCVAR_DEFINE_BOOL(native_ui_skip_backdrop, false, "Native",
                    "DIAGNOSTIC: skip full-screen single-cell batches (menu backdrops and fades). A dark backdrop under the text is "
                    "normal, so with it removed and the clear set white, anything that remains is the text itself.");

REXCVAR_DEFINE_DOUBLE(native_ui_c255_y, 1.0, "Native",
                      "Sign of c255.y, the UI vertex program's Y multiplier. The guest's own constant is -1 in D3D's Y-up clip space, "
                      "and the scene and retail vertex programs negate Y once to reach Vulkan (gl_Position.y = -position.y). This "
                      "shader does not negate, so +1.0 is the single flip. -1.0 drew the whole layout vertically mirrored, with the "
                      "menu at the bottom and every glyph upside down.");

REXCVAR_DEFINE_BOOL(native_inset_pass_dump, false, "Native",
                    "Measurement: write the frame's other colour passes (the pedestrian inset) as PNGs, to tell a pass that renders black from a quad that never received it.");

REXCVAR_DEFINE_BOOL(native_offscreen_single_output, true, "Native",
                    "native_offscreen_pass draws each colour output of an MRT pre-pass with a program that declares that output alone "
                    "(spirv_single_output: the other outputs become Private variables), instead of the translated program (RT0) and the "
                    "location-exchanged one (RT1), which write a location the single-attachment pass has no attachment for "
                    "(Undefined-Value-ShaderOutputNotConsumed on the koi/fountain pipelines). Same values written. On by default.");
REXCVAR_DEFINE_BOOL(native_inset_pass, true, "Native",
                    "Render the frame's other colour passes natively - the pedestrian inset's 520x292 pass, which the title composites through its UI batch - and hand the "
                    "result to the quad that samples it. Off leaves that quad sampling the guest memory our path never wrote, which draws solid black.");

REXCVAR_DEFINE_BOOL(native_inset_fog_depth, true, "Native",
                    "The inset pass (native_inset_pass) is split at its depth fog (D29F793A/871053C7) as the frame's pass is: the draws before it "
                    "render with render_pass_for_fog, which snapshots the inset's own depth, and the fog and the rest continue the same attachments. "
                    "Without it the inset's fog has no depth of its size and is skipped (\"native fog skip ... 520x292\"), and the far terrain the "
                    "small view leaves out for the fog to cover shows as sky bands and floating pieces. "
                    "The snapshot is handed back after the inset, so the frame's own split and depth history are unchanged. On by default "
                    "(the inset is fogged as in Xenia Canary).");
REXCVAR_DEFINE_BOOL(native_resolve_fetch_swizzle, true, "Native",
                    "A UI batch that composites a native resolve (the goal-camera / ped-cam inset) samples it with its sheet's fetch-constant alpha "
                    "swizzle: the inset's sheet is an X8R8G8B8-style texture (dword 3 swizzle x2 y1 z0 w5, alpha = one), so the console's composite "
                    "sees an opaque texel whatever alpha the inset pass wrote. Off samples the pass's own alpha, which is under 0.5 on ~1,570 texels of "
                    "the Suburbia photo goal's inset (hedge and foliage behind the fence): the composite's alpha test drops them and the main view shows "
                    "through.");
REXCVAR_DEFINE_UINT32(native_inset_alpha_census, 0, "Native",
                      "Measurement (goalcam inset holes): every Nth frame with an inset pass, read the resolved inset texture back and log how many "
                      "of its texels have alpha under 128 (the UI composite alpha-tests the texture at 0.5, so those texels show the main view through "
                      "the inset) and their bounding box; the first 8 such textures are written to marks/inset-alpha-<present>.png. 0 = off.");
REXCVAR_DEFINE_BOOL(native_inset_pass_clear, false, "Native",
                    "The inset pass (native_inset_pass) starts from a cleared target (colour 0, depth 1, stencil 0) when its first draw carries no "
                    "clear of its own. The title never clears the inset's target itself: on the console its EDRAM tiles are cleared by the previous "
                    "frame's main-view resolve-with-clear, which our separate pass never sees, so the multisample pass began from a snapshot image "
                    "nothing wrote - the depth a previous 520x292 pass left - and far terrain failed the depth test in bands "
                    "(guest_max_occluders 80 and 16 alike). The koi pond's offscreen pass already "
                    "defaults its clear this way (RenderOffscreenPass).");
REXCVAR_DEFINE_BOOL(native_inset_batch_submit, true, "Native",
                    "The frame's other colour passes (insets, the koi pre-pass, the water ripple pass) and their resolves go to the GPU in one "
                    "submission (RenderSession::begin_submit_batch) instead of one submission and one fence each. Adds no queued frame.");
REXCVAR_DEFINE_BOOL(native_offscreen_resolve_segments, true, "Native",
                    "native_offscreen_pass renders each resolve out of a single-sample target from the draws the title made into it since the "
                    "previous clearing resolve, not from every draw into the target this frame. Suburbia's ripple pass and koi pre-pass share "
                    "40057350 (ripple: resolve 0x300 -> E7078000; koi: 0x300 -> E704B000, 0x101 -> E701E000); merged, each texture held both "
                    "(issue #22).");
REXCVAR_DEFINE_BOOL(native_skip_unchanged_presents, true, "Native",
                    "A present with no new scene and no new UI shows the last composed frame again instead of composing the retained scene and UI once more.");
REXCVAR_DEFINE_BOOL(native_ui_every_present, true, "Native",
                    "Submit the title's UI on every present, not only when the guest's clear changes or a capture asks. The window "
                    "shows the last completed target, so without this a captured menu stayed on screen and never followed the title.");

// The size the presenter renders a frame at - the scene (the title's viewport is scaled to it), the UI (laid out in the title's 1040x584 target
// and stretched to it) and the frame's root snapshot. The title renders its own target at 1040x584; this is the host's output resolution.
// 0 (the default) is the presentation surface: the swapchain's extent, so a frame is drawn at the size it is shown at on any display,
// with no stretch onto a panel of another shape. A value pins that dimension (a measurement at a fixed size).
REXCVAR_DEFINE_UINT32(native_output_width, 0, "Native",
                      "Width the native presenter renders each frame at; 0 follows the presentation surface (the window's swapchain).");
REXCVAR_DEFINE_UINT32(native_output_height, 0, "Native",
                      "Height the native presenter renders each frame at; 0 follows the presentation surface (the window's swapchain).");
// How the title's 16:9 frame meets a presentation surface of another shape (the Deck's 1280x800, a 16:10 or 21:9 window):
// guest_display_aspect.h. A 16:9 surface draws the same frame in every mode.
REXCVAR_DEFINE_STRING(native_aspect, "fill", "Native",
                      "stretch: the frame fills the surface and the 3D image is stretched with it; fill: the frame fills the surface and "
                      "the title's projection and culling follow the surface's aspect (more view above/below on 16:10, at the sides on "
                      "21:9; the UI keeps its 16:9 layout, stretched); letterbox: the frame keeps 16:9, centred with black bars.");

REXCVAR_DEFINE_BOOL(native_fog_depth_probe, false, "Native",
                    "Measurement: read the scene's depth back at the fog split on gameplay frames, and log its range.");

REXCVAR_DEFINE_BOOL(native_depth_unorm24, false, "Native",
                    "Depth attachments as D24 unorm + stencil, the title's kD24S8 (as the emulated renderer uses), instead of D32F + stencil. "
                    "For comparing the Capitol dome z-fighting, which the emulated renderer does not show.");

REXCVAR_DEFINE_BOOL(native_depth_bias, true, "Native",
                    "Apply the title's depth bias (PA_SU_POLY_OFFSET) to the main view's draws. Off: they draw unbiased (shadow "
                    "passes keep theirs).");

REXCVAR_DEFINE_UINT32(native_ui_retain_presents, 300, "Native",
                      "Presents a UI batch list stays on screen after the last batch the title drew. The title draws its menu in "
                      "bursts between presents, so the last list is kept while it is fresh and dropped after this many presents.");

REXCVAR_DEFINE_BOOL(native_late_scene_chainless, true, "Native",
                    "native_chain_late_scene_ui_order in a frame without a postfx chain: a scene draw the title made after some of the frame's UI "
                    "batches (its recorded UI count above 0) is placed among the UI at that count, as a late draw after the chain is. The first "
                    "main-menu frame after a loading screen has no chain, and the loading screen's quads, drawn last, went under the whole menu: the "
                    "menu flashed through the loading screen for a frame.");
REXCVAR_DEFINE_BOOL(native_movie_open_hold, true, "Native",
                    "A present whose Bink quads are all native_movie_skip_open_draw opens (the new movie's planes not decoded yet) shows the "
                    "last frame again instead of composing the frame without the movie: the black panel the title draws under it flashed for a "
                    "frame or two at the title -> attract switch. At most native_movie_hold_max presents in a row.");
REXCVAR_DEFINE_BOOL(native_movie_gap_hold, true, "Native",
                    "Deviation from the console (launcher: Smooth video transitions, default on; false is the original game): a present with "
                    "no Bink quad right after one with a decoded quad shows the last "
                    "frame again. The title closes one movie and opens the next a frame later (attract -> main menu): that frame is its "
                    "opaque black panel alone, then the open. With native_movie_open_hold the switch shows no black frame. At most one "
                    "present a gap, native_movie_hold_max in a row.");
REXCVAR_DEFINE_UINT32(native_movie_hold_max, 3, "Native", "native_movie_open_hold / native_movie_gap_hold: the most presents held in a row.");
REXCVAR_DEFINE_BOOL(native_ui_retained_needs_chain, true, "Native",
                    "A retained UI list that arrived with a frame that had postfx chain draws is not composed over a scene with none, on a present "
                    "with no UI of its own: the title's loading screen (three DD3D2FB3/9567C793 quads, its own complete frame) between two menus. The previous "
                    "screen's list was composed over it: skater selection for ~150 ms backing out of FREE SKATE, the CHECKING box for ~0.5 s going "
                    "in. The list is kept for the next present that has a chain. Without postfx no list "
                    "arrives with a chain, so this never acts.");
REXCVAR_DEFINE_BOOL(native_late_ui_monotonic, true, "Native",
                    "native_chain_late_scene_ui_order: a late scene draw's UI position is at least the previous late draw's, so the late "
                    "draws keep their draw order (a draw recorded between the present's UI take and its scene take counted against the next "
                    "UI list and sorted under the draws before it: the loading tip under its backdrop for a frame).");

// Exiting a career into the main menu: the loading thread's frames carry the loading screen's quads and no UI (and no postfx chain,
// so the quads are plain scene draws), and they are composed under the retained list, the main loop's last one. That list's packets the title
// drew under the loading backdrop (the main menu's opaque bar B1750000) came up over the loading screen for those presents.
REXCVAR_DEFINE_BOOL(native_late_retained_ui_order, true, "Native",
                    "On a present with a new scene and no UI batch, the retained UI packets the title drew under the late scene draws (native_chain_late_scene_ui_order) "
                    "the last time they were placed over that same list are not composed (the main menu's black bar over the loading screen's frames when "
                    "exiting a career). On by default.");

// Evidence for the loading tip flicker (single frames with the tip missing): every present's
// late-scene layout, uncapped up to N lines, with the present number, so a per-present capture can be matched to the layout that lost the tip.
REXCVAR_DEFINE_UINT32(native_late_ui_layout_log, 0, "Native",
                      "Diagnostic: log the late scene draws' UI positions and the frame's UI list on every present that places them (up to N "
                      "lines; 0 = off). native_chain_late_scene_ui_order's own line logs only layout changes, 24 at most.");

// The retained UI is the title's last list until native_ui_retain_presents. A goal's intro video (Rodney's Pro Challenge) and an
// in-level cutscene draw the scene with no UI at all, and the HUD and the goal prompt stayed on top of the video for those 300 presents.
// A present that carries a new scene but no UI batch is a frame
// the title drew without UI: with this on, the retained list goes with it.
// Only presents that carry a movie frame count: a loading screen's thread presents its backdrop without UI for up to 46 presents in a row
// between its UI bursts while its tip text stays up (dropping the list on any bare scene made the tip flicker more),
// and the menus' camera moves run up to 98. A movie drawn with no UI is the goal's video; the main menu's movie has UI on every present.
// The main menu's UI list starts with an opaque full-frame black rect; the menu's Bink sky is a scene strip layered above it, so the menu shows.
// Free Skate's storage check loads Skater Selection on the loading thread: ~0.5 s of presents carry that thread's scene (its loading-screen
// quads) and no UI, and the retained menu list composed over them put the black rect over everything - black with the CHECKING box
// (the emulated GPU shows no black). Dropping the whole list on a bare scene flickered the loading tip (above), so only the packets
// that hide the whole frame go: on a present with a new scene and no UI batch, a retained packet covering the frame with opaque vertices.
REXCVAR_DEFINE_BOOL(native_ui_stale_cover_skip, true, "Native",
                    "On a present that carries a new scene and no UI batch, retained UI packets that cover the whole frame with opaque vertex "
                    "colour are not composed (the main menu's black backdrop rect over the loading thread's frames after Free Skate). On by "
                    "default.");
REXCVAR_DEFINE_UINT32(native_ui_drop_on_bare_scene, 3, "Native",
                      "Drop the retained UI list once the title has drawn this many movie frames in a row (Bink quads) with no UI batch (a "
                      "goal's video), instead of keeping it for native_ui_retain_presents presents. 0: off.");

// Evidence only: one line every N presents with the composed UI's state (0 = off). Measures whether the window ever composes
// the clear alone between the title's UI bursts, and how old the list it composes is.
REXCVAR_DEFINE_UINT32(native_ui_trace_every, 0, "Native",
                      "Log the composed UI state every this many presents (0 = off). Diagnostic only.");

REXCVAR_DEFINE_UINT32(native_cascade_burst, 0, "Native",
                      "Measurement: after each report pack, write both cascades of the next N composed frames into the pack's burst/ folder "
                      "(raw depths), to see whether the shadow map changes from frame to frame.");
REXCVAR_DEFINE_UINT32(native_parallel_arena, 0, "Native",
                      "Helper threads that do a pass's upload copies of packet bytes after the draws are recorded (0: each in its draw's turn, at most 8).");
REXCVAR_DEFINE_UINT32(native_parallel_validate, 0, "Native",
                      "Helper threads that validate a pass's packets alongside the presenter (0: serial, at most 8).");
REXCVAR_DEFINE_BOOL(native_arena_host_memory, false, "Native",
                    "Allocate the pass's upload arena in system memory instead of the 256 MB device-local BAR window.");
REXCVAR_DEFINE_BOOL(native_index16, false, "Native",
                    "Upload and bind a draw's indices as 16-bit when they all fit (half the bytes into the pass arena).");
REXCVAR_DEFINE_BOOL(native_resident_guest_memory, false, "Native",
                    "Translated packets built from unchanged stream snapshots are bound from one resident GPU copy of their guest memory "
                    "instead of being copied into the pass arena every draw (needs native_translated_set_cache).");
REXCVAR_DEFINE_BOOL(native_translated_sets_persistent, true, "Native",
                    "Translated descriptor sets whose images, samplers and buffers all have session owners are kept across passes, keyed by the "
                    "owners' serials, instead of allocated and written again every pass. Needs native_translated_set_cache.");
REXCVAR_DEFINE_UINT32(native_parallel_lean, 2, "Native",
                      "Helper threads that plan the lean translated draws (memo and pipeline lookups) in parallel before the preparation loop "
                      "(0: each is planned in the loop, at most 8).");
REXCVAR_DEFINE_BOOL(native_lean_block_reuse, false, "Native",
                    "A lean translated draw whose system, bool/loop or fetch block is the same bytes as the pass's previous one binds that copy instead "
                    "of writing another into the write-combined ring.");
REXCVAR_DEFINE_BOOL(native_lean_resident_memory, true, "Native",
                    "A lean translated draw whose guest memory is built from unchanged stream snapshots (an identity) copies it once into a resident "
                    "region of the translated ring and binds it there in later frames, instead of copying it into the ring every draw. On by "
                    "default.");
REXCVAR_DEFINE_UINT32(native_index_resident_slot, 0, "Native",
                      "With native_lean_resident_indices: a lean draw whose indices are a view of the shared decode (native_indices_by_reference) finds "
                      "its resident copy through the decode, not a map. 2: also compares the resident bytes on every hit.");
REXCVAR_DEFINE_UINT32(native_fetch_resident, 0, "Native",
                      "With native_lean_resident_memory (and native_shared_fetch_block, which it turns on): a lean draw's fetch block is copied once into a resident "
                      "region of the translated ring (two 4 MB halves; the slot is on the shared block, no map) and bound there in later frames, and "
                      "a draw without shader_controls binds one session zero block for bool/loop, instead of both being copied into the ring every "
                      "draw (about a third of the lean ring bytes). 2: also compares the resident bytes on every hit.");
REXCVAR_DEFINE_UINT32(native_resident_table, 1, "Native",
                      "With native_lean_resident_memory: the resident regions' identity -> offset lookups (guest memory, and the indices of "
                      "native_lean_resident_indices) are one flat open-addressed table each, prefetched two draws ahead, instead of std::unordered_map "
                      "(the map's find cost three dependent cold loads a draw). 2: keeps the maps too, "
                      "compares every lookup's answer and binds the map's.");
REXCVAR_DEFINE_UINT32(native_block_prefetch, 2, "Native",
                      "The draw loop prefetches every line of what a translated draw copies (its system, vertex, pixel and fetch blocks, its indices "
                      "when not resident, its guest memory when it has no identity), this many packets ahead (0 off, 1-3; 2 is the loop's own "
                      "look-ahead), instead of only each block's first line (the copies' memmove was mostly cold source lines). Hints only.");
REXCVAR_DEFINE_UINT32(native_lean_memo_summary, 1, "Native",
                      "A binding memo keeps its texture and cascade counts (set when it is made; its textures never change after), and a lean "
                      "translated draw whose memo binds no cascade takes those counts instead of walking the memo's textures: the plan's validity "
                      "loop, the commit's counter loop outside its resident refresh pass (native_lean_lazy_last_use), and the look-ahead's "
                      "prefetch of every entry (a cold line a texture). The same counters and "
                      "writes. 2: also walks every use and counts a memo whose walk disagrees with its counts (`native lean memo summary` lines).");
REXCVAR_DEFINE_BOOL(native_lean_prefetch_fit, true, "Native",
                    "The draw loop's look-ahead fetches what a lean translated draw reads and not what it does not: every line of the plan's "
                    "binding memo (only the first was fetched, and the plan check missed on the others) "
                    "and the memo's set-use cell, but not the texture-binding list of a memo-planned packet or the guest memory of one whose "
                    "identity the resident region will hit. Hints only.");
REXCVAR_DEFINE_BOOL(native_lean_resident_indices, false, "Native",
                    "With native_lean_resident_memory, a lean draw's expanded indices are kept in the same resident region and bound from there. Off: "
                    "slower on heavy views (the region filled faster, twice the guest-memory refusals), also with halves of their own.");
REXCVAR_DEFINE_BOOL(native_lean_untextured, true, "Native",
                    "Translated draws that bind no texture (depth-only and shadow-caster pairs) are memoised and prepared by the lean path like "
                    "textured ones: they were about a quarter of the lean path's declines. On by default with native_ui_shader_digests.");
REXCVAR_DEFINE_BOOL(native_memo_precise_invalidation, true, "Native",
                    "An evicted resident texture invalidates only the binding memos that bind it, and a retired persistent set only the memos that "
                    "hold it. Both were one global epoch (a few evictions and a set retirement every few frames), each sending every translated draw "
                    "of the next pass down the full preparation. On by default.");
REXCVAR_DEFINE_UINT32(native_texture_dormant, 1, "Native",
                      "A resident texture image idle past the presenter's limit (360 passes, ~14 presents at ~25 "
                      "passes a present) is kept unpinned under a weak reference to its snapshot payload instead of destroyed, and revived - no "
                      "create, upload or copy - when the same payload is bound again while its snapshot lives (a warp back to a restart point "
                      "re-created ~1,000 images in one present with the CPU cache still holding them). The snapshot is not pinned, so "
                      "the CPU texture cache's live budget is unchanged. Byte-exact: the same immutable payload, the same image. 0 off, 1 on, "
                      "2 on and each revival compares the payload's hash with the one taken when it went dormant (a difference creates afresh "
                      "and is counted in the 'native texture dormant' line).");
REXCVAR_DEFINE_BOOL(native_payload_array_cache, true, "Native",
                    "Snapshot-less textures a translated program samples as 2D arrays (the 1x1 null images bound to unwritten or mismatched slots) are kept in the "
                    "content-keyed payload cache (same bytes, same image) instead of created, uploaded and destroyed every pass.");
REXCVAR_DEFINE_UINT32(native_memo_preclear, 2048, "Native",
                      "The presenter's translated binding memo table is cleared during a load screen (a pass under "
                      "64 packets after >= 1 s without a pass of 64+) once it holds at least this many memos, instead of at its 16,384 cap "
                      "inside a level entry's first present (a destructor stall there); every "
                      "clear's old table is destroyed on a nice-19 thread. The clear is the cap's own (same generation bump), so the binds after "
                      "it are the cap's. 0 off. Default 2048.");
REXCVAR_DEFINE_UINT32(native_texture_block_pool, 2, "Native",
                      "Scene texture images come from a VMA pool that keeps this many device-local blocks from "
                      "the session's start (up to 8), so a level entry's ~800 new images do not make a new block (VmaBlockVector::"
                      "CreateBlock stalls in the kernel inside a level's first present) and a level change does not free them. The same "
                      "images, other memory; one the pool cannot place comes from the default heap. 0 off. Default 2.");
REXCVAR_DEFINE_UINT32(native_texture_preupload, 0, "Native",
                      "The textures native_texture_preconvert's replay prepares in a load screen are offered "
                      "to the presenter, which makes and uploads up to this many of their images a load-screen pass (under 64 packets, no pass "
                      "of 64+ for 250 ms; through native_texture_upload_helper, as a bind's new image) and holds each under its payload until a "
                      "draw binds that payload, which then takes it as its resident image instead of creating and uploading one at the level "
                      "entry (a level's first presents create several hundred images). 0 off.");
REXCVAR_DEFINE_UINT32(native_texture_preupload_mb, 128, "Native",
                      "native_texture_preupload: the held (not yet bound) images' payload budget in MB.");
REXCVAR_DEFINE_UINT32(native_texture_preupload_keep_ms, 5000, "Native",
                      "native_texture_preupload: held images no draw bound this long after the last upload are destroyed, and offers older "
                      "than this are dropped.");
REXCVAR_DEFINE_UINT32(native_texture_dormant_mb, 256, "Native",
                      "native_texture_dormant: the dormant images' payload byte budget in MB; past it the longest-dormant are destroyed. Entries "
                      "whose snapshot the CPU cache dropped go at the next sweep whatever the budget.");
REXCVAR_DEFINE_BOOL(native_texture_upload_batch, false, "Native",
                    "A pass's new texture images go to COPY_DEST in one barrier, each image's levels and faces "
                    "are one vkCmdCopyBufferToImage with a region apiece, and the images go to SHADER_READ in one barrier - instead of two barriers "
                    "and a copy call per level for every image. "
                    "Byte-exact: the same copies into the same images before the same draws.");
REXCVAR_DEFINE_UINT32(native_texture_upload_helper, 1, "Native",
                      "A pass's new texture images are created at the bind as before, but their staging copy "
                      "and their barrier / copy recording (RADV's buffer-to-image meta copy) run on a helper thread "
                      "(thps-upload) into its own command buffer while the presenter binds the pass's other draws. At the copy point the presenter "
                      "submits that buffer on its own with a helper fence, before any of the pass's commands are submitted (alone or in the batch), "
                      "so every copy executes before the draws that sample it; the helper re-begins a buffer only after its fence (handing it "
                      "to the batch hit a terminal GPU timeout at the first batched scene). Byte-exact: the same copies into the same images before the same draws; no frame is delayed. Used for passes that read "
                      "nothing back (native_pass_overlap) and are not GPU-profiled; others upload inline. 0 off, 1 on, 2 on and each copy compares "
                      "the payload's hash with the one taken at the bind (the 'native texture upload helper' line counts mismatches). Default 1.");
REXCVAR_DEFINE_UINT32(native_sweep_candidates, 1, "Native",
                      "The presenter's per-pass session sweeps - the resident / payload texture idle scans (every 32 "
                      "passes) and persistent descriptor-set retirement (every 64) - walk every entry of their tables (all cold node "
                      "chases). With this on, a full scan every 8th idle sweep (5th set "
                      "sweep) also lists the entries old enough to go before the next full scan; the sweeps between walk only that list. An entry's "
                      "last use only grows and a new entry starts at the current pass, so the same entries are evicted at the same sweeps. The "
                      "dormant expiry scan (weak references whose snapshot died) runs every 4th sweep, and always when the dormant budget is "
                      "exceeded, so budget decisions see the same entries; expired dormant images are destroyed up to 96 passes later (never in "
                      "use). 0 off, 1 on, 2 on and each sweep also runs the full scan and counts (and removes) whatever the list missed "
                      "(the 'native sweep candidates' line, missed= must stay 0). Default 1.");
REXCVAR_DEFINE_UINT32(native_pipeline_prewarm, 0, "Native",
                      "Every pipeline the presenter creates is appended "
                      "to a file (its cache key, which spells out every creation input with the shaders by digest, its layout kind, and each "
                      "shader's SPIR-V once). A later session reads the file at session start and re-creates those pipelines on a nice-19 thread "
                      "with the same calls on the same inputs (a key is kept only if its decoded descriptors encode back to the same bytes and the "
                      "stored words have the key's digest). A miss of the presenter's own cache takes a ready one with an equal key; one still "
                      "being made, or a key never seen, is created on the spot as without it, so nothing waits (entry / first-warp presents create "
                      "dozens of pipelines). Byte-exact: the same pipeline from the same inputs. 0 off, 1 on, 2 record and replay but create "
                      "every miss as without it and compare the prewarmed shaders' words with the draw's (the 'native pipeline prewarm' line: differ= "
                      "must stay 0). 3 = like 1, but only the prewarmed VkPipeline and its shader modules are taken: the "
                      "pipeline layout is the presenter's own, made as a creation makes it (mode 1 adopted the prewarm thread's layout objects "
                      "and added display latency, mode 2 did not: the adoption).");
REXCVAR_DEFINE_UINT32(native_first_sight_lean, 0, "Native",
                      "The converters' first-sight costs at a level entry that are not the conversion itself (SPIR-V binding scans and the "
                      "pairs' stderr dumps, in the record tail the presenter waits for). Bits: 1 = the sampled-image scan runs once per program "
                      "for every binding and its answers are shared by all threads (each thread scanned the whole program once per binding); "
                      "the answers, errors included, are the per-binding scan's. 2 = the once-per-pair stderr dumps of a pair's first draw are not "
                      "written (the 'translated system constants' block, ~50 lines a pair under one global mutex, the 'scene translated pair' and "
                      "'translated draw' lines). 4 = native_texture_preupload also makes each held image's view (2D array / cube) in the load-screen pass, "
                      "taken by the bind that would make that view (the same description on the same image; hundreds of views are made inside a "
                      "level's first present). None changes a packet or a descriptor. 0 off.");
REXCVAR_DEFINE_UINT32(native_descriptor_pool_reset, 0, "Native",
                      "Persistent translated sets come from descriptor pools without FREE_DESCRIPTOR_SET (RADV "
                      "bump-allocates from them) instead of FREE pools, whose allocations search and insert into the pool's sorted set list once "
                      "the pool's end is reached (and whose frees search and remove): O(sets in the pool) a call, ~600 new sets at a level "
                      "entry's first present after the last level's sets were retired into holes. A retired set is counted off its pool at the "
                      "point the free would run (every pass that could bind it completed); a full pool is sealed and reset as a whole once its "
                      "count is 0, then reused. Past 24 pools with none spare, new sets take the FREE pools. The descriptors written are "
                      "the same. 0 off, 1 on.");
REXCVAR_DEFINE_UINT32(native_present_mode, 0, "Native",
                      "The window swapchain's present mode: 0 FIFO "
                      "(default, unchanged), 1 MAILBOX on the same images when the surface supports it (a present replaced before its latch is never "
                      "shown; the acquire no longer waits for a flip). The presenter's swapchain log line names the mode made.");
REXCVAR_DEFINE_BOOL(native_descriptor_trace, false, "Native",
                    "Measurement (descriptor path): the presenter's descriptor pool creation, set allocation, descriptor "
                    "writes, image view creation and scene image creation, each timed with its minor faults (getrusage around each call); "
                    "present.csv gains ds_{pool,alloc,update,view,image}_{ms,flt,n} columns.");
REXCVAR_DEFINE_UINT32(native_descriptor_pool_reserve, 0, "Native",
                      "N persistent descriptor pools (the FREE pools of 2,048 sets the translated sets come "
                      "from) are made ahead in load-screen passes (under 64 packets) and taken when the current pool is full, instead of being "
                      "made inside the present that fills it (one vkCreateDescriptorPool there takes milliseconds of minor faults at "
                      "a level entry). The same pool, created by the same call. 0 off; up to 8.");
REXCVAR_DEFINE_UINT32(native_translated_pool_reserve, 0, "Native",
                      "N per-pass translated descriptor pools kept spare at the size of the session's largest "
                      "pass (or native_translated_pool_reserve_sets, whichever is larger), made by the same call in load-screen passes (under 64 "
                      "packets, none of 64+ for 250 ms, one a pass), so an entry's passes take them instead of creating them inside the present "
                      "(several pools and milliseconds of faults in one entry present). A pass takes the first spare that fits. 0 off; up to 48.");
REXCVAR_DEFINE_UINT32(native_translated_pool_reserve_sets, 256, "Native",
                      "native_translated_pool_reserve: the reserved pools' size floor in sets (the miss path's own 256; only passes of <=5 packets take one).");
REXCVAR_DEFINE_UINT32(native_vk_pipeline_cache, 1, "Native",
                      "A VkPipelineCache every pipeline goes through, loaded from native_vk_pipeline_cache_file "
                      "once at session start and saved back by a nice-19 thread every 10 s when it grew, and at session end (written to a temp "
                      "file and renamed). Without it a pipeline new to the session that RADV's in-memory cache misses is looked up in Mesa's "
                      "on-disk shader cache, and with the page cache evicted under the running game that read sits ~35 ms in D state: one new "
                      "pipeline mid-route, two vblanks. The driver checks the file's header (vendor, device, cache UUID) and ignores data it "
                      "cannot use; a pipeline is the one the driver makes from the same inputs. 0 off, 1 on. Default 1; a player's file lives in the persistent user data root.");
REXCVAR_DEFINE_STRING(native_vk_pipeline_cache_file, "", "Native",
                      "native_vk_pipeline_cache's file. Empty: native-vk-pipeline-cache-v1.bin in the user data root (a bench run with a fresh "
                      "user data root needs an absolute path that outlives it).");
REXCVAR_DEFINE_UINT32(native_pipeline_slow_log_us, 0, "Native",
                      "Measurement: a presenter pipeline creation taking at least this many microseconds logs 'native pipeline slow:' with its "
                      "wall and thread CPU time, major faults, block reads, context switches and its shaders' digests. 0 off.");
REXCVAR_DEFINE_BOOL(native_log_flush_warn, false, "Native",
                    "The logger flushes on every info line (rex's LogConfig::flush_level = info), so each "
                    "line is a write() on the thread that logs it, under the sink's mutex - the walk's 'render head' line on about one frame in "
                    "three among them - and a write that blocks on writeback stalls every thread that logs behind it (tens of ms "
                    "off-CPU, the presenter idle, the process silent). On: flush only at warn and above, and every second "
                    "from spdlog's flusher thread, so info lines are buffered writes. The same lines, in the same order; at most the last second "
                    "of info lines is missing after a hard kill (asserts and warnings still flush). Applied when the presenter starts.");
REXCVAR_DEFINE_UINT32(native_ledger_prefetch, 8, "Native",
                      "ExecutionLedger::prepare's per-draw loop prefetches the lines it reads (identities, texture mask, texture list header, "
                      "ticket) of the packet this many draws ahead: its first read of each packet was a cold line "
                      "(execution_ledger.cpp). Hints only. 0 = off; default 8.");
REXCVAR_DEFINE_UINT32(native_index_heap, 64, "Native",
                      "MB of the translated ring buffer given to a heap of the "
                      "index decodes' GPU copies. The thread that decodes a draw's indices (the triangles hot there) copies them once into a block "
                      "of the heap, and the converter puts the block's offset in the packet; a lean draw whose indices are a view of that decode "
                      "(native_indices_by_reference) binds the copy as its index buffer instead of copying the view into the pass arena. A block is the decode's for its whole life; a freed block is reused only after "
                      "the newest submission at the next pass start has completed. Byte-exact: the same index values. 0 = off; default 64.");
REXCVAR_DEFINE_UINT32(native_index_heap_verify, 0, "Native",
                      "With native_index_heap: every Nth bound heap copy is compared with its view's bytes and differences are logged (0 = off).");
REXCVAR_DEFINE_UINT32(native_block_heap, 0, "Native",
                      "MB of the translated ring buffer given to a heap of the "
                      "packets' guest blocks. The converting thread writes a translated packet's five blocks (system, vertex, pixel, bool/loop, fetch) "
                      "into a block of the heap as it finishes the packet (the vectors are hot there), and a lean draw binds them where they are "
                      "instead of copying them into the ring. The system block is bound "
                      "in place only while no writer has changed it since (the presenter's stretch or its undo; else it is copied as before). A "
                      "block is the packet's; a freed one is reused only after the newest submission at the next pass start has completed. "
                      "Byte-exact: the same bytes at other offsets. 0 = off.");
REXCVAR_DEFINE_UINT32(native_block_heap_verify, 0, "Native",
                      "With native_block_heap: every Nth draw that could bind its blocks in place is compared, block by block, with the copy the "
                      "presenter would make, and differences are logged; while this is on the copies are what is bound (the GPU never reads the "
                      "heap). 0 = off.");
REXCVAR_DEFINE_BOOL(native_block_heap_cache, true, "Native",
                    "With native_block_heap: each converting thread takes heap blocks from a cache of "
                    "its own, refilled 32 at a time and giving freed blocks back 64 at a time under the heap lock, so a draw takes no lock and writes "
                    "no shared line (the locked path locks the heap twice a conversion and every thread writes one writers count). The reuse rule is "
                    "the same. false = the locked path.");
REXCVAR_DEFINE_BOOL(native_block_heap_walk, true, "Native",
                    "With native_block_heap: the render worker places the blocks of the records it converts while it helps the stream at the "
                    "frame's end (BeginFrame's stream wait). false = it leaves them to the presenter's copy, taking the heap's write off the "
                    "stream wait.");
REXCVAR_DEFINE_BOOL(native_record_defer_join, false, "Native",
                    "A parallel-recorded pass (native_parallel_record) in the "
                    "chain's shared batch recording does not wait for its chunks. Its recording is split at the render pass: what came before is "
                    "closed into the batch, the render pass (begin, the chunks executed in order, end) is a primary of its own placed next in the "
                    "batch and recorded at the batch's flush, after the chunks are joined, and the rest of the pass continues in a fresh primary. "
                    "Same commands in the same queue order and the same submission; the chunks' inputs are held to the batch's fence. Nothing is "
                    "queued.");
REXCVAR_DEFINE_UINT32(native_ring_copy_async, 1, "Native",
                      "A lean draw's block copies (system, vertex, pixel, bool/loop-free fetch, "
                      "packed blocks, placed guest memory) into its own ring reservation are recorded in the commit instead of done there, and "
                      "run on the pass helpers: each native_ring_copy_batch packets the recorded copies are handed over while the presenter goes "
                      "on with the loop, and the last batch is joined before the record chunks start (before the ring flush and the submit). "
                      "The destinations are the pass's own reservations, the sources the packets' bytes, alive and unchanged until the pass "
                      "returns, so the same bytes are in the same places before the GPU can read them. Passes of 256+ packets, with pass "
                      "helpers, without native_parallel_arena. 0 off, 1 on, 2 on and every 8th copy's destination is compared with its source "
                      "after the join (counted and logged). Default 1.");
REXCVAR_DEFINE_UINT32(native_ring_copy_batch, 128, "Native",
                      "native_ring_copy_async: packets per batch handed to the pass helpers (minimum 16).");
REXCVAR_DEFINE_UINT32(native_lean_pre, 0, "Native",
                      "The parts of a lean draw's commit that depend only on its packet and its plan - block sizes and "
                      "sources, the index heap decision, the record's viewport / scissor / ids / ticket / pipeline, the memo's cascade reads and "
                      "plain-texture count - are made on the pass helpers while the draw loop runs (chunks of 32 packets claimed in order; the loop "
                      "runs unclaimed chunks itself and never waits on a helper: a draw whose chunk a helper still holds reads its packet as "
                      "before), and its guest memory is looked up in the resident table with the plans (native_parallel_lean). The commit then "
                      "reads that compact result instead of the packet, in packet order with every ordered step where it was (the plan check, the "
                      "ring reservation, the arena, resident placement, counters, the ledger reads), and the loop skips the packet look-ahead for "
                      "such draws. A resident hit found with the plans is used only while neither half of the region has been dropped since. The "
                      "ring copies' batches start once every chunk is done. 0 off, 1 on, 2 verify (each result is remade from the packet in the "
                      "commit and compared field by field, each pre-found hit against a fresh lookup, and the remade one is used).");
REXCVAR_DEFINE_UINT32(native_parallel_record, 1, "Native",
                      "A pass of 512+ packets (the main scene pass, ~2,200 draws on heavy "
                      "views) records its draws into Vulkan secondary command buffers in contiguous chunks on the pass helpers - two per recording "
                      "thread (helpers and presenter), started before the ledger setup and the upload / clear commands so they overlap them - "
                      "and the primary executes them in draw order inside the same render pass, begun for secondary contents (the "
                      "loop's driver calls are a large share of a heavy present). Each chunk is the loop's own code over its range "
                      "from a cleared state, so its first draw sets viewport, scissor, pipeline and indices; chunks start at draws that bind "
                      "their own set and push nothing, and a pass whose draws read a set or push constants their chunk did not bind is recorded "
                      "inline as without it. Byte-exact: the same draws with the same bound state in the same order, in the same submission; nothing "
                      "is queued. Not for GPU-profiled passes, native_lean_records=2, native_arena_overlap, or passes opened by the MSAA "
                      "snapshot draws. Needs pass helpers (native_parallel_lean, default 2). 0 off, 1 on, 2 verify: the loop records as without it "
                      "and the chunks are recorded too (never executed); every draw's bound state is compared with the loop's (the 'native "
                      "parallel record' line: differ= must stay 0). Default 1.");
REXCVAR_DEFINE_STRING(native_pipeline_prewarm_file, "", "Native",
                      "native_pipeline_prewarm's file. Empty: native-pipelines-v1.bin in the user data root (a bench run with a fresh user data "
                      "directory per run should name a shared file here).");
REXCVAR_DEFINE_BOOL(native_target_pool, true, "Native",
                    "The presenter's render targets come from a VMA pool that keeps one block allocated when it empties. A 1280x800 render "
                    "target created in the default heap took tens of ms each time, a presenter stall on a few percent of "
                    "presents; the pool's kept block takes them without asking the driver for memory. On by default.");
REXCVAR_DEFINE_BOOL(native_arena_lean_reserve, true, "Native",
                    "A pass's upload arena reserves only the expanded indices of the translated packets the converter cleared for the lean path "
                    "(their blocks go to the translated ring, their guest memory to the resident region), plus the largest such packet's whole "
                    "payload as margin. The worst-case reservation was ~20x what heavy passes use, past the arena "
                    "pool's 64 MB, so heavy arenas were allocated again and again. On by default.");
REXCVAR_DEFINE_BOOL(native_lean_lazy_last_use, true, "Native",
                    "A lean draw refreshes its binding memo's resident textures' last use once every 16 passes (idle eviction is 360) instead "
                    "of chasing each texture's resident entry at every draw. On by default with native_lean_flags and native_lean_pipeline_ids.");
REXCVAR_DEFINE_BOOL(native_persistent_cascades, true, "Native",
                    "The shadow cascades are session images kept across frames (with a serial), so the translated draws that sample them - the "
                    "largest class of lean-path declines - keep persistent sets, binding memos and the lean path. On by default.");
REXCVAR_DEFINE_BOOL(native_lean_packed_blocks, false, "Native",
                    "The converter packs a translated packet's five guest blocks into one buffer (DrawPacket::lean_blocks), so a lean draw copies one "
                    "contiguous buffer into the ring instead of five separately allocated vectors that are cold on the presenter's core.");
REXCVAR_DEFINE_UINT32(native_present_queue_depth, 1, "Native",
                      "Frames handed to the presenter thread before the render worker waits: 1 (the worker waits while a frame is being composed) or "
                      "2 (it waits only while one is already queued behind it; one more frame of latency while the presenter lags).");
REXCVAR_DEFINE_BOOL(native_index_memo_shared, true, "Native",
                    "The converters' index decode memo is one process-wide table instead of one per thread (a draw on another worker than last "
                    "frame decoded again: ~16% of draws).");
REXCVAR_DEFINE_UINT32(native_index_memo_front, 0, "Native",
                      "1: each converting thread keeps the decode it last took for an index range (address, bytes) in a direct-mapped front "
                      "before the shared index memo; a hit is the same parameter check and full byte compare, without the XXH3 of the range "
                      "and the shared slot's lock.");
REXCVAR_DEFINE_BOOL(native_indices_by_reference, true, "Native",
                    "A translated scene packet with base vertex 0 points at its triangles in the shared decoded index sequence instead of copying "
                    "them.");
REXCVAR_DEFINE_UINT32(native_intern_memo_slots, 1024, "Native",
                      "The converters' per-thread memo of interned binding / pipeline keys, in slots (a power of two, 256-65536).");
REXCVAR_DEFINE_BOOL(native_pass_scratch_reuse, false, "Native",
                    "A pass's per-draw tables (the lean draws' compact entries and plans, the entry and skip lists, the ledger's draw lists) are kept "
                    "by the session and cleared between passes instead of allocated afresh (their first-touch stores "
                    "cost page faults). present.csv's minflt column shows them.");
REXCVAR_DEFINE_UINT32(native_convert_stretch, 1, "Native",
                      "The converters apply the presenter's RT0-to-frame stretch (viewport, scissor, the pixel-position scale in the system block, the "
                      "depth slope) to the view's scene packets as they build them, for the size the presenter last composed at, and ComposeSceneFrame "
                      "skips its own stretch for those. A packet stretched for another "
                      "size or used outside the view is put back. 2: also compares each with the presenter's stretch of the kept fields.");
REXCVAR_DEFINE_BOOL(native_shared_fetch_block, false, "Native",
                    "A translated scene packet holds its 192 fetch words as a shared block, deduplicated by content per converter thread, instead of "
                    "its own 768-byte vector.");
REXCVAR_DEFINE_BOOL(native_arena_overlap, false, "Native",
                    "With native_parallel_arena: the pass's deferred arena and ring copies run on the helpers while the presenter records the "
                    "pass, joined before the flush and the submit, instead of before the record.");
REXCVAR_DEFINE_BOOL(native_helpers_claim_join, false, "Native",
                    "A pass's parallel_for waits only for the chunks being run, not for every helper thread to wake and run the job once (the "
                    "pinned walk left the presenter in sched_yield waiting for helpers queued for a CPU).");
REXCVAR_DEFINE_BOOL(native_intern_fast_hash, true, "Native",
                    "The lean binding and pipeline intern keys are hashed eight bytes a step instead of by std::hash (Hash_bytes over 150-400 bytes a key). "
                    "Ids stay exact: a hit still compares the whole key.");
REXCVAR_DEFINE_BOOL(native_lean_intern_placeholders, false, "Native",
                    "A translated packet's small inline texture payloads (the 1x1 / cube null stand-ins, no snapshot, <= 96 bytes) get one "
                    "immortal process-wide snapshot per exact byte content, so the lean path takes those draws instead of declining them "
                    "(lean reason 4, no frame-owned image). Same bytes; at most 64 distinct contents.");
REXCVAR_DEFINE_BOOL(native_lean_flags, true, "Native",
                    "The converter decides what the lean plan checks of a translated packet's own content (its textures' kinds, the guest "
                    "memory and block sizes) and records it next to the ABI; the plan reads that instead of every texture of every draw.");
REXCVAR_DEFINE_UINT32(native_lean_pipeline_ids, 1, "Native",
                      "The converter interns each translated packet's pipeline signature to an id (without the words the composer rewrites: "
                      "cull, depth bias, samples) and the lean plan finds the bundle by that id and those live words instead of building the "
                      "state words, hashing them and comparing. 1: on; 2: on and each id checked against the full lookup; 0: off.");
REXCVAR_DEFINE_BOOL(native_packet_vector_recycle, false, "Native",
                    "A finished scene's translated packets give their eight vectors (emptied, capacity kept) back to the converters, which start "
                    "each capture and packet with them: a draw no longer allocates eight vectors on a stream worker and frees them on the discard "
                    "thread (allocation and cross-thread frees were a large share of a heavy view's CPU time).");
REXCVAR_DEFINE_BOOL(native_ui_shader_digests, true, "Native",
                    "UI packets carry their SPIR-V as one shared block per shader with its digest, so the backend "
                    "keys their declared pairs and pipelines by digest instead of parsing and hashing every word each frame.");
REXCVAR_DEFINE_BOOL(native_shadow_preplan_skip, true, "Native",
                    "A shadow pass skips the helpers' lean pre-plan (every caster declines it at once, and the "
                    "presenter spun in parallel_for until the sleeping helpers woke); its draws plan in the loop as small passes do.");
REXCVAR_DEFINE_UINT32(native_deferred_guest_memory, 1, "Native",
                      "A translated draw's composite guest memory (its placed vertex streams) is not built "
                      "on the converters when its streams are shared snapshots; the packet keeps where each goes and the presenter writes the "
                      "bytes only on a resident miss (~9% of lean draws). 1: on (default); 2: on, and each composite also built and compared; 0: off.");
REXCVAR_DEFINE_UINT32(native_lean_records, 1, "Native",
                      "A lean draw is recorded from a compact entry (pipeline, layout, set, the seven offsets, "
                      "indices, viewport, scissor, ledger ids) instead of a full per-draw resource entry and its pipeline reference. 1: on; 2: build "
                      "both, compare them per draw (logged with the binding memo line) and record the old entry; 0: off. On by default.");
// native_depth_history: the water surface CF63C4DA/1E237FE2 samples the title's depth copy at fetch 12 in the zones whose frame binds it there
// (cartoon; Suburbia binds the colour copy) and is drawn before the depth fog, where the frame has no snapshot of its depth yet: the backend
// skipped it ("native fog skip ... no depth snapshot"), and the cartoon pool at z_cartoon_TRG_Multiplayer_Restart_03 drew empty. On the
// console that fetch reads the copy the title resolved at the end of the previous frame; this binds the previous frame's snapshot.
REXCVAR_DEFINE_BOOL(native_depth_history, true, "Native",
                    "A translated draw that samples the frame's depth before this frame's snapshot exists (the water before the fog) samples the "
                    "previous frame's depth snapshot instead of being skipped (the cartoon zone's pool drew empty). Off: skipped, as before. On "
                    "by default (only the water changes).");
REXCVAR_DEFINE_UINT32(native_lean_binding_ids, 1, "Native",
                      "The converter interns each translated packet's binding signature to an id (the bytes compared, never a hash) and the "
                      "presenter's lean plan finds the draw's memo by that id instead of rebuilding the key and matching every texture. 1: on; 2: on "
                      "and each id's memo checked against the full search (logged with the binding memo line); 0: off. On by default.");
REXCVAR_DEFINE_BOOL(native_translated_lean_path, true, "Native",
                    "A translated draw whose binding memo holds a valid persistent set and whose pipeline the session already made is prepared by "
                    "a short path: its indices, its blocks in the translated ring and the memo's set and pipeline, without the generic family "
                    "classification, layout, input-layout and descriptor-capture work of the full preparation.");
REXCVAR_DEFINE_BOOL(native_translated_binding_memo, true, "Native",
                    "A translated draw whose textures are all resident binds what the bind loop bound last time for the same binding signature (pixel "
                    "program, slots, each texture's snapshot and sampler state), skipping the loop, while no resident texture has been evicted and no "
                    "resolve target has changed since. Needs native_translated_sets_persistent.");
REXCVAR_DEFINE_BOOL(native_translated_set_cache, true, "Native",
                    "Translated draws bind descriptor sets cached per pass by their images and samplers, with the guest constant and memory "
                    "blocks as dynamic buffers, instead of writing a fresh set per draw.");
REXCVAR_DEFINE_UINT32(native_resolve_peek, 0, "Native",
                      "Diagnostic: a guest resolve destination (physical address, e.g. 0x06084000 for the exposure history) whose native texture is "
                      "read back every 60th chain frame and its first pixel logged. 0 is off.");
REXCVAR_DEFINE_BOOL(native_display_gamma, true, "Native",
                    "Apply the title's display gamma ramp (823C50B8) to the presented frame, as the console's display and the emulated presenter do. "
                    "The title's ramp darkens the mid-tones (128 -> 115): without it the native frame is brighter than the reference.");
REXCVAR_DEFINE_BOOL(native_pack_display_gamma, true, "Native",
                    "Report packs (frame.png) and their burst frames get the title's display gamma ramp, as the window and the emulated packs "
                    "(CaptureGuestOutput reads the swap's gamma-applied guest output) do. Off, a native pack is the pre-ramp readback: 9-14 luma "
                    "lighter than the window shows. Capture-only: the presented frame does not change. On by default (packs match the window "
                    "grab and the emulated packs within 0-2 luma).");
REXCVAR_DEFINE_BOOL(native_lean_texture_prefetch_skip, true, "Native",
                    "Validation and the pass loop skip the texture-array prefetch of a draw the converter cleared for the lean path with a binding id "
                    "(the lean path plans it from its memo). Hints only. On by default.");
REXCVAR_DEFINE_BOOL(native_packet_prefetch_hot, true, "Native",
                    "Validation and the pass loop prefetch only the packet lines the presenter reads of every draw (the hot head of DrawPacket's "
                    "layout, 12 of 23 lines) for the packets ahead, instead of every line. Hints only. On by default.");
REXCVAR_DEFINE_BOOL(native_trust_admitted_packets, true, "Native",
                    "A pass re-validates a packet the conversion pool already admitted only in the fields the presenter sets afterwards "
                    "(target, samples, clear order), not in full a second time. On by default.");
REXCVAR_DEFINE_BOOL(native_pool_retained_targets, true, "Native",
                    "A frame's retained single-sample targets (the postfx chain's resolves and stage outputs) go back to the render-target "
                    "shape pool when the frame retires instead of being destroyed and created again next frame.");
REXCVAR_DEFINE_BOOL(native_pass_overlap, true, "Native",
                    "A scene pass that reads nothing back is left running on the GPU while the next pass is recorded, instead of the presenter "
                    "waiting for each of a scene's four passes in turn.");
REXCVAR_DEFINE_UINT32(native_gpu_draw_profile, 0, "Native",
                      "Measurement: every pass of each frame whose id is a multiple of N records a GPU timestamp and an occlusion query (samples "
                      "passed) per draw, one line a draw in native_gpu_draw_profile_file. 0 = off.");
REXCVAR_DEFINE_STRING(native_gpu_draw_profile_file, "", "Native", "Where native_gpu_draw_profile writes (empty: gpu-draws.txt beside the log).");
REXCVAR_DEFINE_STRING(native_batch_gpu_time_file, "", "Native",
                      "Measurement: the GPU time of each submission batch (the ordered postfx chain), one line a batch, written here. Empty: off.");
REXCVAR_DEFINE_UINT32(native_pack_frame_burst, 4, "Native",
                      "After each report pack, also read back the next N frames that carry a new scene and write them to the pack's frames/ "
                      "folder (frame 0 is the pack's own screenshot), so a one-frame glitch - exploding geometry, a flicker - is in the pack. "
                      "0 = off.");
// Menu-flicker diagnostic. Every present of a window is written: the composed frame read back and
// shrunk (frames.raw, RGB), or a "repeat" row when the present showed the last composed frame again, with one CSV row per present saying
// what the presenter composed (scene, UI list, retention, skips). Off by default; the readback costs a GPU wait per present.
REXCVAR_DEFINE_UINT32(native_flicker_capture, 0, "Native",
                      "Diagnostic: capture every present for this many presents from the first one (boot). The command flicker_capture N opens "
                      "another window of N presents later. Needs native_flicker_capture_dir. 0 = off.");
REXCVAR_DEFINE_STRING(native_flicker_capture_dir, "", "Native",
                      "native_flicker_capture: the directory frames.raw, presents.csv (and packets.txt) are written to.");
REXCVAR_DEFINE_UINT32(native_flicker_capture_scale, 4, "Native",
                      "native_flicker_capture: frames are box-shrunk by this factor (1-8) before they are written.");
REXCVAR_DEFINE_BOOL(native_flicker_capture_readback, false, "Native",
                    "native_flicker_capture: also read each composed frame back (frames.raw). Slow (a GPU wait and no pass overlap per present), so it "
                    "changes the run's timing; the default captures what the window blits, without a wait (shown.raw).");
REXCVAR_DEFINE_BOOL(native_flicker_capture_packets, false, "Native",
                    "native_flicker_capture: also write each captured present's composed packet list (packets.txt).");
static std::atomic<std::uint32_t> g_flicker_request{0};
REXCVAR_DEFINE_COMMAND_ARGS(flicker_capture, ([](std::string_view args) {
                              std::uint32_t n = 0;
                              for (char c : args) {
                                if (c >= '0' && c <= '9') n = n * 10u + std::uint32_t(c - '0');
                                else if (n != 0u) break;
                              }
                              g_flicker_request.store(n == 0u ? 600u : n, std::memory_order_release);
                            }),
                            "Native", "flicker_capture N - capture the next N presents (native_flicker_capture's window; default 600)");
REXCVAR_DEFINE_BOOL(native_cull, true, "Native",
                    "Translated scene draws cull faces as the title sets PA_SU_SC_MODE_CNTL; off draws every face (the old behaviour).");
REXCVAR_DEFINE_BOOL(native_ui_title_alpha, true, "Native",
                    "UI batches take the title's RB_COLORCONTROL alpha test and RB_ALPHA_REF; off restores the fixed test at native_ui_alpha_ref.");
REXCVAR_DEFINE_DOUBLE(native_ui_alpha_ref, 0.5, "Native",
                     "Alpha-test reference for the UI pass. Raising it above the shader's alpha output erases every fragment if "
                     "that output is constant, and leaves glyph shapes if it varies per texel - a one-run discriminator between "
                     "'the shader never applies texel alpha' and 'the reference was simply too low'.");

REXCVAR_DEFINE_BOOL(native_ui_force_white, false, "Native",
                    "DIAGNOSTIC: overwrite every vertex colour with opaque white. The title's text colour here is nearly black "
                    "(0x000A0500), so a correctly sampled glyph still reads as a black block; with white the sheet's content "
                    "or the sampler becomes visible.");

REXCVAR_DEFINE_BOOL(native_ui_checker_atlas, false, "Native",
                    "DIAGNOSTIC: upload a synthetic BC3 checkerboard as the sheet. If the quads stay solid, the texture is "
                    "not bound or not sampled; if they show checks, the sample path works and the real sheet's content or "
                    "UVs are the problem.");

REXCVAR_DEFINE_BOOL(native_ui_debug_white, false, "Native",
                    "DIAGNOSTIC: clear to white so the title's near-black text is visible. Pairs with the real ui_dd shader "
                    "to show the glyph mask.");

REXCVAR_DEFINE_BOOL(native_ui_debug_flat, false, "Native",
                    "DISCRIMINATOR: use the bringup fragment shader (flat vertex colour) instead of ui_dd.frag. Visible quads "
                    "mean the geometry, viewport, scissor and blend are fine and the problem is the atlas, sampling or colour; "
                    "nothing visible means it is geometry, clipping or viewport.");

REXCVAR_DEFINE_BOOL(native_ui_one_batch, false, "Native",
                    "EXPERIMENT: emit only the first on-screen batch, which is the shape commit 8d8ed1e7 used to rasterise "
                    "45,406 magenta pixels. Magenta here but not with all batches means the multi-packet pass is the "
                    "regression.");

REXCVAR_DEFINE_BOOL(native_ui_only, false, "Native",
                    "EXPERIMENT: submit only the UI packet, with no clear packet, so a single-packet pass's readback can be "
                    "compared with the two-packet pass. Magenta appearing here but not there means the multi-packet "
                    "readback is at fault, not the geometry.");

REXCVAR_DEFINE_BOOL(native_ui_pass, true, "Native",
                    "Submit the title's DrawPrimitiveUP text batch as a native pass. Off is the earlier behaviour, used "
                    "to compare the fault rate.");

REXCVAR_DEFINE_BOOL(native_ui_bootstrap_constants, true, "Native",
                    "BOOTSTRAP: supply c154/c255 for the DD UI shader from the audited title defaults instead of from live "
                    "guest memory. Logged every run. Removed once the constant writes are decoded from the guest's own "
                    "packets.");

REXCVAR_DEFINE_STRING(native_mark_capture_dir, "", "Native",
                      "Write a PNG of the presented frame into this directory every few presents (mark evidence).");

// Evidence only: with this set, a presented frame is written every 500 presents from present 1500 whether or not the frame
// carries text, so what the window shows at a given present can be read back. Off by default.
REXCVAR_DEFINE_BOOL(native_mark_capture_unconditional, false, "Native",
                    "Write a PNG every 500 presents from present 1500 regardless of text (diagnostic evidence).");


#endif

// The policy is deliberately the same in every build, and only the capability is gated. Whether
// presentation belongs to the native path is decided by the launch configuration, not by what this
// tree happened to link; a build that answered "no" because it has no presenter would hide a
// configuration whose window never appears, which is the failure this policy exists to make visible.
REXCVAR_DECLARE(bool, native_d3d_draw);     // title_replacement_hooks.cpp
REXCVAR_DECLARE(bool, native_d3d_binder);
REXCVAR_DECLARE(bool, native_convert_quiet);   // native_scene_draw.cpp
REXCVAR_DECLARE(bool, native_resolve_sheet_current);   // native_scene_draw.cpp
REXCVAR_DECLARE(uint32_t, native_template_presenter_state);   // native_scene_draw.cpp
REXCVAR_DECLARE(bool, native_offscreen_movie);   // native_scene_draw.cpp
REXCVAR_DECLARE(bool, native_offscreen_pass);   // native_scene_draw.cpp
REXCVAR_DECLARE(bool, native_chain_late_scene_ui_order);   // native_scene_draw.cpp
REXCVAR_DECLARE(uint32_t, native_corun_idle);   // native_scene_draw.cpp (diagnostic)
REXCVAR_DECLARE(uint32_t, native_template_fetch_blocks);   // native_scene_draw.cpp
namespace thps::native_presenter {
namespace {

// The plugin is assumed present until told otherwise: seizing the display is the irreversible
// direction, so the default has to be the one that changes nothing.
bool g_gpu_plugin_present = true;
// The application's own window (NoteAppWindow), handed to the session so the presenter draws into it instead of opening a second window.
std::atomic<void*> g_app_window{nullptr};
// A Wayland application window (NoteAppWaylandWindow): set together before the session is made, read once when it is.
std::atomic<void*> g_app_wayland_display{nullptr}, g_app_wayland_surface{nullptr}, g_app_sdl_window{nullptr};
// A Cocoa application window's CAMetalLayer (NoteAppCocoaWindow; g_app_window holds its NSWindow).
std::atomic<void*> g_app_metal_layer{nullptr};
// What NoteRt0Resolve records (native_rt0_debug reads it). Outside the presenter guard: the setters are defined in every build.
std::atomic<std::uint32_t> g_rt0_resolves{0};
std::atomic<std::uint32_t> g_rt0_device{0};
std::atomic<std::uint32_t> g_rt0_texture{0};

#ifdef THPS_NATIVE_PRESENTER
// Process-local Vulkan ownership, constructed on first use and destroyed at exit. Both objects are
// single-threaded by contract (see RenderSession's comment: Plume uses global dispatch, so construct,
// submit and destroy happen on one thread), and both are created here so that the window is not
// opened until the native path actually owns presentation.
std::unique_ptr<thps::native_renderer::RenderSession> g_session;
std::unique_ptr<thps::native_renderer::WindowPresenter> g_presenter;

// Presents the guest asked for and the presenter thread skipped because the presenter was busy and the present carried nothing new (native_async_present).
std::atomic<std::uint64_t> g_light_presents_dropped{0};
// The back-pressure, measured: how often a frame the guest had captured had to wait for the previous frame's composition (the guest's thread blocks in Post), and for how long.
std::atomic<std::uint64_t> g_post_waits{0}, g_post_wait_ns{0};

// The window can be up while the session still has nothing to show: a cleared or primed frame is not
// the same thing as a rendered one. Presenting a session with no completed submission throws inside
// the backend, so this is counted rather than discovered, and the count is what proves the presenter
// is delivering frames rather than merely existing.
std::atomic<std::uint64_t> g_swaps_issued{0};

uint64_t g_presents = 0;
std::string g_cascade_burst_folder;   // native_cascade_burst: where the frames after the last pack write cascade 0
uint32_t g_cascade_burst_left = 0;
// native_pack_frame_burst: the frames after the last pack, kept in memory and written together once the burst is complete (a PNG
// write between them would stall the presenter, and the frames would no longer be consecutive scenes).
struct PackBurstFrame {
  std::uint64_t present = 0;
  std::uint32_t width = 0, height = 0;
  std::vector<std::uint8_t> rgba;
};
std::string g_pack_burst_folder;
uint32_t g_pack_burst_left = 0;
std::vector<PackBurstFrame> g_pack_burst_frames;
// native_flicker_capture: rows and shrunk frames go to a writer thread (the presenter only shrinks and hashes); the queue is bounded, and a
// full queue makes the presenter wait (a diagnostic run, not a product one).
class FlickerWriter {
 public:
  static FlickerWriter& Get() {
    static FlickerWriter* writer = new FlickerWriter();   // never destroyed: its thread outlives static destruction
    return *writer;
  }
  void Push(std::string row, std::vector<std::uint8_t> rgb, std::string packets, bool shown = false) {
    std::unique_lock lock(mutex_);
    space_.wait(lock, [&] { return queue_.size() < 240u; });
    queue_.push_back({std::move(row), std::move(rgb), std::move(packets), shown});
    ready_.notify_one();
  }

 private:
  struct Job {
    std::string row;
    std::vector<std::uint8_t> rgb;
    std::string packets;
    bool shown = false;   // a window frame (shown.csv / shown.raw) rather than a composition row
  };
  FlickerWriter() {
    std::thread([this] {
      pthread_setname_np(pthread_self(), "thps-flicker");
      const std::string dir = REXCVAR_GET(native_flicker_capture_dir);
      std::error_code ignored;
      std::filesystem::create_directories(dir, ignored);
      std::FILE* csv = std::fopen((dir + "/presents.csv").c_str(), "w");
      std::FILE* raw = nullptr;
      std::FILE* shown_csv = std::fopen((dir + "/shown.csv").c_str(), "w");
      std::FILE* shown_raw = std::fopen((dir + "/shown.raw").c_str(), "wb");
      if (shown_csv != nullptr) std::fprintf(shown_csv, "present,ms,width,height,luma,dark,offset,dup_of\n");
      std::FILE* packets = nullptr;
      if (csv != nullptr)
        std::fprintf(csv, "window,present,ms,swaps,light_dropped,submitted,path,new_scene,scene_new_packets,scene_packets,scene_frame,chain_ops,"
                          "ui_arrived,ui_list,ui_list_size,ui_age,ui_expired,ui_composed,ui_skip_cover,ui_skip_under_late,late_first,bare_run,"
                          "movie_run,movie_frame,movie_quads,movie_hold,chain_draws,ui_unchained_skip,has_clear,clear,width,height,luma,dark,offset,thumb_w,thumb_h,dup_of\n");
      std::uint64_t offset = 0;
      for (;;) {
        Job job;
        {
          std::unique_lock lock(mutex_);
          ready_.wait(lock, [&] { return !queue_.empty(); });
          job = std::move(queue_.front());
          queue_.pop_front();
        }
        space_.notify_one();
        if (job.shown) {
          if (!job.rgb.empty() && shown_raw != nullptr) std::fwrite(job.rgb.data(), 1, job.rgb.size(), shown_raw);
          if (shown_csv != nullptr) std::fputs(job.row.c_str(), shown_csv);
          if (queue_.empty()) {
            if (shown_raw != nullptr) std::fflush(shown_raw);
            if (shown_csv != nullptr) std::fflush(shown_csv);
          }
          continue;
        }
        if (!job.rgb.empty() && raw == nullptr) raw = std::fopen((dir + "/frames.raw").c_str(), "wb");
        if (!job.rgb.empty() && raw != nullptr) {
          std::fwrite(job.rgb.data(), 1, job.rgb.size(), raw);
          offset += job.rgb.size();
        }
        if (csv != nullptr) {
          std::fputs(job.row.c_str(), csv);
          std::fflush(csv);
        }
        if (!job.packets.empty()) {
          if (packets == nullptr) packets = std::fopen((dir + "/packets.txt").c_str(), "w");
          if (packets != nullptr) std::fputs(job.packets.c_str(), packets);
        }
        if (raw != nullptr && queue_.empty()) std::fflush(raw);
        if (packets != nullptr && queue_.empty()) std::fflush(packets);
      }
    }).detach();
  }
  std::mutex mutex_;
  std::condition_variable ready_, space_;
  std::deque<Job> queue_;
};
// The window's state, on the composing thread only.
struct FlickerState {
  bool boot_armed = false;
  std::uint32_t left = 0, window = 0;
  std::uint64_t raw_offset = 0, last_hash = 0, last_offset = 0;
  std::uint32_t last_w = 0, last_h = 0;
  std::int64_t last_present = -1;
};
FlickerState g_flicker;
// The window frames (request_present_capture): converted to RGB, measured and deduplicated here, written by the writer thread.
struct FlickerShown {
  std::uint64_t offset = 0, last_hash = 0, last_offset = 0;
  std::uint32_t last_w = 0, last_h = 0;
  bool any = false;
} g_flicker_shown;
void DrainPresentCaptures() {
  thps::native_renderer::PresentCapture capture;
  while (thps::native_renderer::pop_present_capture(capture)) {
    const std::size_t n = std::size_t(capture.width) * capture.height;
    if (n == 0u || capture.rgba.size() < n * 4u) continue;
    std::vector<std::uint8_t> rgb(n * 3u);
    std::uint64_t hash = 1469598103934665603ull, dark_px = 0, luma_sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint8_t r = capture.rgba[i * 4u], g = capture.rgba[i * 4u + 1u], b = capture.rgba[i * 4u + 2u];
      rgb[i * 3u] = r;
      rgb[i * 3u + 1u] = g;
      rgb[i * 3u + 2u] = b;
      const std::uint32_t l = (54u * r + 183u * g + 19u * b) >> 8;
      luma_sum += l;
      if (l < 16u) ++dark_px;
      hash = (hash ^ (std::uint64_t(r) | std::uint64_t(g) << 8 | std::uint64_t(b) << 16)) * 1099511628211ull;
    }
    std::int64_t offset = -1, dup_of = -1;
    auto& st = g_flicker_shown;
    if (st.any && hash == st.last_hash && capture.width == st.last_w && capture.height == st.last_h) {
      dup_of = std::int64_t(st.last_offset);
      rgb.clear();
    } else {
      offset = std::int64_t(st.offset);
      st.offset += rgb.size();
      st.last_hash = hash;
      st.last_offset = std::uint64_t(offset);
      st.last_w = capture.width;
      st.last_h = capture.height;
      st.any = true;
    }
    const double ms = double(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000.0;
    FlickerWriter::Get().Push(std::format("{},{:.3f},{},{},{:.2f},{:.4f},{},{}\n", capture.tag, ms, capture.width, capture.height,
                                          double(luma_sum) / double(n), double(dark_px) / double(n), offset, dup_of),
                              std::move(rgb), {}, true);
  }
}
// What a present composed, filled in as SubmitBringupPass goes and written once at its end.
struct FlickerNote {
  bool submitted = false, new_scene = false, ui_arrived = false, ui_expired = false, movie_frame = false, has_clear = false, movie_hold = false;
  bool ui_unchained_skip = false;
  std::uint32_t chain_draws = 0;
  const char* path = "none";
  std::size_t scene_new = 0, scene = 0, chain = 0, ui_list_size = 0, ui_composed = 0;
  std::uint64_t scene_frame = 0, ui_list = 0, ui_age = 0, movie_quads = 0;
  std::uint32_t ui_skip_cover = 0, ui_skip_under = 0, bare_run = 0, movie_run = 0, clear = 0;
  std::int32_t late_first = -1;
  std::string packets;
};
// Where a present's composition goes (native_session_profile): the scene's conversion (TakeFrame), the retained-scene copy, the scene composition
// (the shadow passes and the main pass), the window present, and the whole of PresentFrame. Nanoseconds, summed between the profile reports.
std::uint64_t g_t_take_ns = 0, g_t_retain_ns = 0, g_t_compose_ns = 0, g_t_window_ns = 0, g_t_frame_ns = 0, g_t_scene_presents = 0;
// Sheet decodes per present: every BuildUiAtlas call, and the calls that decoded and uploaded (a cache miss). Logged with the timing.
std::atomic<std::uint64_t> g_ui_atlas_calls{0};
std::atomic<std::uint64_t> g_ui_uploads{0};

uint64_t g_present_skips = 0;
bool g_present_error_logged = false;

// The first frame this process can honestly present.
//
// An empty ordered pass cannot be one: the backend's `validate_pass` requires 1..4096 packets, each
// with valid SPIR-V, and rejects an empty list with "Invalid pass draw count". The precedent for a
// bringup frame is the replay tool, which submits exactly one packet with the cooked bringup shader
// pair and a single covering triangle - a frame the native path owns and clears and draws itself,
// rather than a stand-in for a guest frame it does not have yet. The pair is cooked by the
// `thps_p8_native_bringup_shaders` target and resolved from beside the executable, which is also the
// backend's own artifact fallback (`renderer.parent_path()`).
std::vector<uint32_t> ReadBringupShader(const char* name);
// Read once per name: the UI batch builders asked for these files several times a frame, a readlink, an open and a read each, on the guest's
// thread among others. The files do not change while the title runs; a name that failed to load is retried.
std::vector<uint32_t> LoadBringupShader(const char* name) {
  static std::mutex mutex;
  static std::unordered_map<std::string, std::vector<uint32_t>> loaded;
  {
    std::lock_guard lock(mutex);
    if (const auto found = loaded.find(name); found != loaded.end()) return found->second;
  }
  auto words = ReadBringupShader(name);
  if (!words.empty()) {
    std::lock_guard lock(mutex);
    loaded.emplace(name, words);
  }
  return words;
}
// native_ui_shader_digests: a UI stage's words as one shared block with its SPIR-V digest, both made once per name. A UI packet without a
// digest took the backend's unkeyed path every frame: two SPIR-V parses in declared_pair_for and a pipeline key holding every word
// Off: the words are copied into the packet as before, with no digest.
void UseBringupShader(thps::native_renderer::ShaderArtifact& stage, const char* name, const std::vector<uint32_t>& words) {
  if (!REXCVAR_GET(native_ui_shader_digests)) {
    stage.spirv = words;
    return;
  }
  struct Shared {
    thps::native_renderer::SharedWords words;
    std::uint64_t digest = 0;
  };
  static std::mutex mutex;
  static std::unordered_map<std::string, Shared> shared;
  std::lock_guard lock(mutex);
  auto found = shared.find(name);
  if (found == shared.end() || found->second.words.value() != words)
    found = shared.insert_or_assign(name, Shared{thps::native_renderer::SharedWords(words), thps::native_renderer::digest_spirv(words)}).first;
  stage.spirv = found->second.words;
  stage.spirv_digest = found->second.digest;
}
std::vector<uint32_t> ReadBringupShader(const char* name) {
  char executable[4096] = {};
  const ssize_t length = ::readlink("/proc/self/exe", executable, sizeof(executable) - 1);
  if (length <= 0) return {};
  const std::filesystem::path directory = std::filesystem::path(executable).parent_path();
  // The cooked UI shaders ship in `native-shaders/`, while the bringup pair sits beside the binary; try both so one
  // loader serves each.
  std::ifstream file(directory / name, std::ios::binary | std::ios::ate);
  if (!file) file.open(directory / "native-shaders" / name, std::ios::binary | std::ios::ate);
  if (!file) return {};
  const std::streamoff size = file.tellg();
  if (size < 20 || size > 1048576 || size % 4 != 0) return {};
  std::vector<uint32_t> words(size_t(size) / 4);
  file.seekg(0);
  file.read(reinterpret_cast<char*>(words.data()), size);
  if (!file || words.front() != 0x07230203u) return {};
  return words;
}

// Slice 2: one DrawPrimitiveUP text batch, submitted as a native pass.
//
// The batch is pinned by the retail UI bridge: `count` at guest `0x827E4B8C`, vertices at `0x827DDB80`, stride 28,
// `{x, y, z, w, ARGB colour, u, v}`, primitive type 13 = D3DPT_QUADLIST. Vulkan has no quad lists, so each group of four
// vertices is expanded into two triangles here.
//
// The atlas is BC3: the guest's own describe routine reports format 0x1A200054, whose low six bits are
// GPUTEXTUREFORMAT 0x14 (k_DXT4_5) and whose endian bits are 1 (k_8in16), so every 16-bit word is byte-swapped on the
// way out. `TexturePacket` has `bc3_rgba`, so the blocks are uploaded as they are - no CPU decompression.


// The atlas, from the texture `text_string`'s `begin` binds, decoded with its own fetch constant.
//
// Everything about it is read rather than assumed: size and format from the fetch dwords, tiling from dword0 bit 31, and the
// addressing from xenia's `texture_address::Tiled2D` when tiled. The earlier version hard-coded 4096x963 linear - the wrong
// texture and the wrong addressing - which is why the frame showed stripes and noise instead of glyphs.
//
// `TiledOffset2D` is a direct port of an offline atlas decoder, which was checked against the offline
// decode of the dumped bytes.
std::uint32_t TiledOffset2D(std::uint32_t bx, std::uint32_t by, std::uint32_t pitch_blocks,
                           std::uint32_t bytes_per_block_log2) {
  const std::uint32_t outer = ((by >> 5) * (pitch_blocks >> 5) + (bx >> 5)) << 6;
  const std::uint32_t inner = (((by >> 1) & 7) << 3) | (bx & 7);
  const std::uint32_t outer_inner = (outer | inner) << bytes_per_block_log2;
  const std::uint32_t bank = (by >> 4) & 1u;
  const std::uint32_t pipe = ((bx >> 3) & 3u) ^ (((by >> 3) & 1u) << 1);
  const std::uint32_t y_lsb = by & 1u;
  return ((y_lsb << 4) | (pipe << 6) | (bank << 11)) | (outer_inner & 0xFu) |
         (((outer_inner >> 4) & 1u) << 5) | (((outer_inner >> 5) & 7u) << 8) | ((outer_inner >> 8) << 12);
}

// BC2 (k_DXT2_3) blocks, untiled and already in little-endian D3D order, decoded to RGBA8 rows. Each 16-byte block is 64 bits of
// 4-bit alpha (texel i at bits 4i, row-major) followed by a BC1 colour block that always uses its four-colour mode.
std::shared_ptr<std::vector<std::uint8_t>> DecodeBc2ToRgba8(const std::vector<std::uint8_t>& blocks, std::uint32_t width,
                                                            std::uint32_t height) {
  const std::uint32_t block_width = (width + 3u) / 4u, block_height = (height + 3u) / 4u;
  auto rgba = std::make_shared<std::vector<std::uint8_t>>(std::size_t(width) * height * 4u);
  const auto expand = [](std::uint32_t c, std::uint8_t out[3]) {
    const std::uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    out[0] = std::uint8_t((r << 3) | (r >> 2));
    out[1] = std::uint8_t((g << 2) | (g >> 4));
    out[2] = std::uint8_t((b << 3) | (b >> 2));
  };
  for (std::uint32_t by = 0; by < block_height; ++by) {
    for (std::uint32_t bx = 0; bx < block_width; ++bx) {
      const std::size_t at = (std::size_t(by) * block_width + bx) * 16u;
      if (at + 16u > blocks.size()) continue;
      const std::uint8_t* q = blocks.data() + at;
      std::uint64_t alpha = 0;
      for (int i = 7; i >= 0; --i) alpha = (alpha << 8) | q[i];
      const std::uint32_t c0 = std::uint32_t(q[8]) | (std::uint32_t(q[9]) << 8);
      const std::uint32_t c1 = std::uint32_t(q[10]) | (std::uint32_t(q[11]) << 8);
      const std::uint32_t indices = std::uint32_t(q[12]) | (std::uint32_t(q[13]) << 8) | (std::uint32_t(q[14]) << 16) |
                                    (std::uint32_t(q[15]) << 24);
      std::uint8_t palette[4][3];
      expand(c0, palette[0]);
      expand(c1, palette[1]);
      for (int k = 0; k < 3; ++k) {
        palette[2][k] = std::uint8_t((2u * palette[0][k] + palette[1][k]) / 3u);
        palette[3][k] = std::uint8_t((palette[0][k] + 2u * palette[1][k]) / 3u);
      }
      for (std::uint32_t t = 0; t < 16; ++t) {
        const std::uint32_t x = bx * 4u + (t & 3u), y = by * 4u + (t >> 2);
        if (x >= width || y >= height) continue;
        const std::uint8_t* c = palette[(indices >> (2u * t)) & 3u];
        const std::uint32_t a = std::uint32_t(alpha >> (4u * t)) & 15u;
        std::uint8_t* p = rgba->data() + (std::size_t(y) * width + x) * 4u;
        p[0] = c[0];
        p[1] = c[1];
        p[2] = c[2];
        p[3] = std::uint8_t(a * 17u);
      }
    }
  }
  return rgba;
}

// Decoded sheets, keyed by (resource, fetch dwords) and never allowed to evict within a frame.
//
// The cache was eight entries, and probing several sheets per batch could evict the one just uploaded, so whether a sheet was found
// depended on what else had been probed that frame. That is what made the font re-pair fire on one run and not the next. A generous
// budget removes the question: 256 entries, with the oldest used slot replaced only when the budget is exhausted.
// A key per colour pass of the frame: the session retains a pass's output under it, and the resolve that follows reads it back as a texture.
std::uint64_t ResolvePassKey(const thps::native_renderer::DrawPacket::AttachmentTarget& target) {
  return (std::uint64_t(target.surface) << 32) ^ (std::uint64_t(target.color) << 16) ^ std::uint64_t(target.depth) ^ 0x9E3779B97F4A7C15ull;
}

struct UiAtlasEntry {
  std::uint32_t resource = 0;
  std::uint32_t base = 0;   // the guest surface the sheet was decoded from (0xA0000000 | physical)
  std::uint32_t width = 0, height = 0;
  std::uint32_t fetch0 = 0, fetch1 = 0, fetch2 = 0;   // the fetch dwords that define the decode
  std::uint64_t last_used = 0;
  thps::native_renderer::TexturePacket::Format format = thps::native_renderer::TexturePacket::Format::bc3_rgba;
  std::shared_ptr<const std::vector<std::uint8_t>> payload;
};

inline constexpr int kUiAtlasCacheEntries = 256;

UiAtlasEntry* UiAtlasCache() {
  static UiAtlasEntry cache[kUiAtlasCacheEntries];
  return cache;
}

// The atlas for one sheet, decoded from its own fetch constant and untiled if it is tiled.
//
// Everything is read from the object: size (dword2 bits 0-12 / 13-25), format (dword1 bits 0-5), tiling (dword0 bit 31),
// pitch (bits 22-30). Cached per resource, because a frame draws several strings and may use two or three sheets.
//
// The 1024x256 font atlas resource, recorded when a sheet of exactly that shape is uploaded. The title's text UVs are normalised
// against it, so it is the sheet a glyph batch must sample.
static std::atomic<std::uint32_t> g_font_sheet_resource{0};

// The captured frame's glyph quads, one line per quad: the screen rectangle in guest pixels (before the Y multiplier), the sheet
// rectangle in UV, and the vertex colour. A captured glyph is matched to its sheet cell offline from these numbers, not by eye.
static void DumpCapturePackets(const std::vector<thps::native_renderer::DrawPacket>& pass, const std::string& path) {
  std::FILE* file = std::fopen(path.c_str(), "w");
  if (file == nullptr) return;
  for (std::size_t index = 0; index < pass.size(); ++index) {
    const auto& packet = pass[index];
    const std::size_t vertices = packet.vertices.size() / 28u;
    if (vertices == 0) continue;
    const std::uint32_t sheet_w = packet.textures.empty() ? 0u : packet.textures.front().width;
    const std::uint32_t sheet_h = packet.textures.empty() ? 0u : packet.textures.front().height;
    std::fprintf(file, "packet %zu sheet %ux%u vertices %zu\n", index, sheet_w, sheet_h, vertices);
    for (std::size_t q = 0; q + 3 < vertices; q += 4) {
      float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
      std::uint32_t colour = 0;
      for (std::size_t k = 0; k < 4; ++k) {
        const std::uint8_t* vertex = packet.vertices.data() + (q + k) * 28u;
        float px = 0.f, py = 0.f, u = 0.f, w = 0.f;
        std::memcpy(&px, vertex + 0, sizeof(px));
        std::memcpy(&py, vertex + 4, sizeof(py));
        std::memcpy(&u, vertex + 20, sizeof(u));
        std::memcpy(&w, vertex + 24, sizeof(w));
        if (k == 0) std::memcpy(&colour, vertex + 16, sizeof(colour));
        x0 = std::min(x0, px); x1 = std::max(x1, px); y0 = std::min(y0, py); y1 = std::max(y1, py);
        u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, w); v1 = std::max(v1, w);
      }
      std::fprintf(file, "  quad %zu screen %.2f,%.2f..%.2f,%.2f uv %.5f,%.5f..%.5f,%.5f colour %08X\n", q / 4, x0, y0, x1,
                   y1, u0, v0, u1, v1, colour);
    }
  }
  std::fclose(file);
}
// The scene render target's debug mark (native_rt0_debug). The resolve records the device and the texture it names; from the
// first resolve on, the presenter draws a full-screen image of colour bars under the UI. It is a stand-in until the scene
// draws land in RT0. Its only purpose is the by-eye check that the resolve drives the presentation.
REXCVAR_DEFINE_BOOL(native_rt0_debug, false, "Native",
                    "Draw a debug image of the scene render target (RT0) under the UI from the first resolve on. A stand-in: colour "
                    "bars until the scene draws land in RT0.");

REXCVAR_DEFINE_STRING(native_chain_skip_pixel, "", "Native",
                      "Measurement: the ordered chain drops its ops whose pixel shader has one of these source hashes (hex, comma-separated), "
                      "e.g. the bloom modulate or the composite, to see what each contributes to the frame.");
REXCVAR_DEFINE_BOOL(native_chain_batch_submit, true, "Native",
                    "The ordered postfx chain's passes and resolves go to the GPU in one submission (RenderSession::begin_submit_batch) instead "
                    "of one submission and one fence each (~22 a frame).");
REXCVAR_DEFINE_BOOL(native_chain_one_recording, true, "Native",
                    "With native_chain_batch_submit (and native_pass_overlap): the batched frame's passes and resolves - the scene, the ordered postfx "
                    "chain's ~20 passes and ~25 resolves, the UI - are recorded into one command buffer, ended at the batch's single submit, instead of "
                    "a command list, a reset, a begin and an end each. A step that fails drops the whole recording "
                    "and fails the session (nothing of it is submitted).");
REXCVAR_DEFINE_BOOL(native_chain_rt0_aliases, true, "Native",
                    "The ordered postfx chain treats every render-target object its ops draw into RT0 through (the same EDRAM surface) as RT0 "
                    "when a resolve names it as its source. The frontend and tutorial chains draw their last op (the depth blend C2E9B6D9) "
                    "through a second object (40061610) aliasing RT0 (40056A90): off, only the last such object counts, so the scene's own "
                    "colour resolve out of 40056A90 (E45B6000) and the pre-blend copy (E70A5000) were skipped and the chain blended a stale "
                    "image over the frame (the tutorial's menu-backdrop / default-skater overlay).");
REXCVAR_DEFINE_BOOL(native_chain_late_scene, true, "Native",
                    "With the ordered postfx chain: a scene draw the title issued after the chain's last op (into RT0, over the post-processed "
                    "frame) is drawn after the chain, in the pass that draws the UI, instead of in the scene pass the chain post-processes. The "
                    "tutorial's loading screen (DD3D2FB3/9567C793: its 1280x720 backdrop, the wheel and the logo) is drawn that way over the career "
                    "room for its first seconds; in the scene pass the frontend chain bloomed and depth-blended it (the loading screen glowed). "
                    "Off: every scene draw is in the scene pass, as before. On by default (the loading screen matches the emulated GPU's).");
REXCVAR_DEFINE_BOOL(native_chain_compose, false, "Native",
                    "Chain (native_scene_path): compose the postfx chain when a present has one. Parked by default: the scene is "
                    "presented scaled to the frame (ComposeSceneFrame), with the UI over it, until the chain composes.");
REXCVAR_DEFINE_BOOL(native_root_snapshot, false, "Native",
                    "Chain root (2b): the scene before the last root resolve is read back as the sheet the rect panels sample, and the "
                    "rest of the scene and the UI continue over it. Off: the panels that sample the root are not drawn.");
REXCVAR_DEFINE_BOOL(native_session_profile, false, "Native",
                    "Measurement: the render session's own host-clock profile (pass, fence, shader and pipeline costs), logged every 240 "
                    "presents as the change since the last report. Off by default: the profile adds clock reads to every pass.");
REXCVAR_DEFINE_BOOL(native_rt_census, false, "Native",
                    "Log, every 240 presents, how often the title binds RT0, draws into it and resolves from it, and into which "
                    "textures. Measurement only.");


// Magenta, cyan, yellow and white bars across a 64x64 RGBA8 image, with a black border two texels wide.
thps::native_renderer::TexturePacket Rt0DebugTexture() {
  using thps::native_renderer::TexturePacket;
  constexpr std::uint32_t kSide = 64;
  // One immutable payload for every present, so the texture keeps the same identity across the run (as the checker does).
  // Block-compressed BC3, the layout of the presenter's checker atlas, which the UI path samples. Each 4x4 block lies inside
  // one 16-texel bar, so every block is a solid colour: an alpha block of opaque endpoints with indices 0, and a colour block
  // whose endpoints are the bar's colour with indices 0.
  static std::shared_ptr<const std::vector<std::uint8_t>> payload;
  if (!payload) {
    constexpr std::uint16_t kBars565[4] = {0xF81Fu, 0x07FFu, 0xFFE0u, 0xFFFFu};   // magenta, cyan, yellow, white
    constexpr std::uint32_t kBlocks = kSide / 4u;
    auto bytes = std::make_shared<std::vector<std::uint8_t>>(kBlocks * kBlocks * 16u, 0);
    for (std::uint32_t by = 0; by < kBlocks; ++by) {
      for (std::uint32_t bx = 0; bx < kBlocks; ++bx) {
        std::uint8_t* p = bytes->data() + (by * kBlocks + bx) * 16u;
        p[0] = 0xFF;   // alpha endpoints: both opaque
        p[1] = 0xFF;
        const std::uint16_t colour = kBars565[bx / 4u];
        p[8] = std::uint8_t(colour & 0xFFu);   // colour endpoints: the bar, both equal
        p[9] = std::uint8_t(colour >> 8);
        p[10] = p[8];
        p[11] = p[9];
      }
    }
    payload = bytes;
  }
  TexturePacket tex;
  tex.width = kSide;
  tex.height = kSide;
  tex.row_bytes = (kSide / 4u) * 16u;   // one block row: 16 blocks of 16 bytes
  tex.format = TexturePacket::Format::bc3_rgba;
  tex.dimension = TexturePacket::Dimension::image_2d;
  // The base level is implicit (it comes first); `mips` lists only the levels after it, so a one-level image leaves it empty.
  tex.shared_rgba = payload;
  return tex;
}

// The mark as a UI-fixture quad over the whole frame, in the vertex layout and with the screen constants the title's text
// uses, so the presenter's own shader draws it.
thps::native_renderer::DrawPacket BuildRt0DebugPacket(const thps::native_renderer::DrawPacket& frame_template, float x0, float y0,
                                                       float x1, float y1) {
  using thps::native_renderer::DrawPacket;
  DrawPacket packet = frame_template;
  const float width = float(frame_template.width);
  const float height = float(frame_template.height);
  packet.abi = DrawPacket::Abi::ui_dd_fixture_v1;
  packet.stride = 28;
  packet.vertex_shader.spirv = LoadBringupShader("ui_dd.vert.spv");
  packet.pixel_shader.spirv = LoadBringupShader("ui_dd.frag.spv");
  const float corners[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
  const float uvs[4][2] = {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
  packet.vertices.assign(4u * 28u, 0);
  for (std::size_t k = 0; k < 4; ++k) {
    std::uint8_t* v = packet.vertices.data() + k * 28u;
    const float position[4] = {corners[k][0], corners[k][1], 0.f, 1.f};
    std::memcpy(v + 0, position, sizeof(position));
    const std::uint8_t opaque_white[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    std::memcpy(v + 16, opaque_white, sizeof(opaque_white));
    std::memcpy(v + 20, &uvs[k][0], sizeof(float));
    std::memcpy(v + 24, &uvs[k][1], sizeof(float));
  }
  packet.indices = {0, 1, 3, 3, 1, 2};
  packet.textures.clear();
  packet.textures.push_back(Rt0DebugTexture());
  packet.vertex_constants.assign(256, std::array<std::uint32_t, 4>{0, 0, 0, 0});
  packet.ndc_scale = {1.f, 1.f, 1.f, 1.f};
  packet.ndc_offset = {0.f, 0.f, 0.f, 0.f};
  const float two_over_width = 2.f / width;
  const float two_over_height = 2.f / height;
  const float plus_one = 1.f;
  const float flip_y = float(REXCVAR_GET(native_ui_c255_y));
  std::memcpy(&packet.vertex_constants[154][2], &two_over_width, sizeof(float));
  std::memcpy(&packet.vertex_constants[154][3], &two_over_height, sizeof(float));
  std::memcpy(&packet.vertex_constants[255][0], &plus_one, sizeof(float));
  std::memcpy(&packet.vertex_constants[255][1], &flip_y, sizeof(float));
  packet.alpha_test = true;
  packet.alpha_compare = DrawPacket::Compare::greater;
  packet.alpha_reference = REXCVAR_GET(native_ui_alpha_ref);
  packet.blend = true;
  packet.color_blend.source = DrawPacket::BlendFactor::source_alpha;
  packet.color_blend.destination = DrawPacket::BlendFactor::inverse_source_alpha;
  packet.color_blend.operation = DrawPacket::BlendOperation::add;
  packet.alpha_blend.source = DrawPacket::BlendFactor::one;
  packet.alpha_blend.destination = DrawPacket::BlendFactor::inverse_source_alpha;
  packet.alpha_blend.operation = DrawPacket::BlendOperation::add;
  packet.initial_clear.reset();
  packet.initial_color.clear();
  packet.initial_depth.clear();
  packet.initial_clear_order = 0;
  packet.resource_generation = 1;
  return packet;
}

// The report-pack notice's text ("PACK 12"), as one UI packet of solid quads: each lit cell of a 5x7 glyph is a quad sampling the strip texture's white bar,
// tinted by its vertex colour (ui_dd.vert doubles the colour, so 0x80 is 1.0). A black copy one cell down-right is the shadow. Only the characters the
// notice prints are defined.
thps::native_renderer::DrawPacket BuildNoticeTextPacket(const thps::native_renderer::DrawPacket& frame_template, float x, float y, float cell,
                                                        const std::string& text) {
  auto packet = BuildRt0DebugPacket(frame_template, 0.f, 0.f, 1.f, 1.f);
  const auto glyph = [](char c) -> std::array<std::uint8_t, 7> {
    switch (c) {
      case 'P': return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
      case 'A': return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
      case 'C': return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
      case 'K': return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
      case '0': return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
      case '1': return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
      case '2': return {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F};
      case '3': return {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E};
      case '4': return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
      case '5': return {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E};
      case '6': return {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E};
      case '7': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
      case '8': return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
      case '9': return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C};
      default: return {};
    }
  };
  packet.vertices.clear();
  packet.indices.clear();
  const auto quad = [&](float x0, float y0, float x1, float y1, std::uint8_t level) {
    const float corners[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    const float u = 0.875f, v = 0.5f;   // inside the white bar
    const auto base = std::uint16_t(packet.vertices.size() / 28u);
    for (const auto& corner : corners) {
      std::uint8_t vertex[28] = {};
      const float position[4] = {corner[0], corner[1], 0.f, 1.f};
      std::memcpy(vertex + 0, position, sizeof(position));
      const std::uint8_t colour[4] = {level, level, level, 0x80};   // B, G, R, A in the batch's byte order
      std::memcpy(vertex + 16, colour, sizeof(colour));
      std::memcpy(vertex + 20, &u, sizeof(float));
      std::memcpy(vertex + 24, &v, sizeof(float));
      packet.vertices.insert(packet.vertices.end(), vertex, vertex + 28);
    }
    packet.indices.insert(packet.indices.end(), {base, std::uint16_t(base + 1), std::uint16_t(base + 3), std::uint16_t(base + 3),
                                                 std::uint16_t(base + 1), std::uint16_t(base + 2)});
  };
  for (const std::uint8_t level : {std::uint8_t(0x00), std::uint8_t(0x80)}) {   // shadow first, then the white text over it
    const float shift = level == 0 ? cell * 0.5f : 0.f;
    float pen = x;
    for (const char c : text) {
      const auto rows = glyph(c);
      for (int row = 0; row < 7; ++row)
        for (int column = 0; column < 5; ++column)
          if (rows[row] & (0x10 >> column))
            quad(pen + column * cell + shift, y + row * cell + shift, pen + (column + 1) * cell + shift, y + (row + 1) * cell + shift, level);
      pen += 6.f * cell;
    }
  }
  return packet;
}

// The chain root: the RT0 copy the title's rect panels sample. Its UI-atlas base, and the frame size its placeholder carries.
constexpr std::uint32_t kRootSheetBase = 0xA70A5000u;
// The output size: a pinned cvar, else the presentation surface, else - only before any window has a swapchain (the bringup frame of a
// session that has not presented yet) - the title's 720p video mode.
std::uint32_t OutputDimension(std::uint32_t pinned, std::uint32_t surface, std::uint32_t before_surface, std::uint32_t low) {
  return std::clamp<std::uint32_t>(pinned ? pinned : surface ? surface : before_surface, low, 4096u);
}
// native_aspect=letterbox: the largest 16:9 rectangle inside the surface (the backend centres it and clears the bars); else the surface.
std::uint64_t FrameExtent() {
  const auto extent = native_renderer::presentation_extent().load(std::memory_order_relaxed);
  if (!native_renderer::present_letterbox().load(std::memory_order_relaxed) || extent == 0) return extent;
  std::uint32_t w = std::uint32_t(extent >> 32), h = std::uint32_t(extent);
  if (std::uint64_t(w) * 9u > std::uint64_t(h) * 16u) w = std::max<std::uint32_t>(1u, (h * 16u + 4u) / 9u);
  else h = std::max<std::uint32_t>(1u, (w * 9u + 8u) / 16u);
  return (std::uint64_t(w) << 32) | h;
}
std::uint32_t OutputWidth() {
  const auto extent = FrameExtent();
  return OutputDimension(REXCVAR_GET(native_output_width), std::uint32_t(extent >> 32), 1280u, 320u);
}
std::uint32_t OutputHeight() {
  const auto extent = FrameExtent();
  return OutputDimension(REXCVAR_GET(native_output_height), std::uint32_t(extent), 720u, 180u);
}

bool BuildUiAtlas(rex::memory::Memory* memory, std::uint32_t resource, thps::native_renderer::TexturePacket* out) {
  if (out == nullptr || memory == nullptr || resource == 0) return false;
  g_ui_atlas_calls.fetch_add(1, std::memory_order_relaxed);
  if (REXCVAR_GET(native_ui_checker_atlas)) {
    // 64x64 BC3 checkerboard: alternating solid-white and solid-black 4x4 blocks. If the quads do not show checks, the
    // texture is not reaching the shader at all.
    static std::shared_ptr<const std::vector<std::uint8_t>> checker;
    if (!checker) {
      auto payload = std::make_shared<std::vector<std::uint8_t>>(16u * 16u * 16u);
      std::uint8_t* p = payload->data();
      for (int by = 0; by < 16; ++by) {
        for (int bx = 0; bx < 16; ++bx) {
          const bool white = ((bx + by) & 1) == 0;
          // Alpha: both endpoints 0xFF, all indices 0 (opaque).
          p[0] = 0xFF; p[1] = 0xFF; p[2] = p[3] = p[4] = p[5] = p[6] = p[7] = 0x00;
          // Colour: RGB565 endpoint white (0xFFFF) or black (0x0000), both endpoints equal, indices 0.
          const std::uint16_t c = white ? 0xFFFF : 0x0000;
          p[8] = std::uint8_t(c & 0xFF); p[9] = std::uint8_t(c >> 8);
          p[10] = std::uint8_t(c & 0xFF); p[11] = std::uint8_t(c >> 8);
          p[12] = p[13] = p[14] = p[15] = 0x00;
          p += 16;
        }
      }
      checker = payload;
    }
    out->width = 64;
    out->height = 64;
    out->row_bytes = 16u * 16u;
    out->format = thps::native_renderer::TexturePacket::Format::bc3_rgba;
    out->dimension = thps::native_renderer::TexturePacket::Dimension::image_2d;
    out->shared_rgba = checker;
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
      REXLOG_INFO("native ui: DIAGNOSTIC checkerboard 64x64 BC3 uploaded as the sheet");
    }
    return true;
  }
  UiAtlasEntry* cache = UiAtlasCache();
  UiAtlasEntry* slot = nullptr;
  // Keyed by resource alone here; the fetch dwords are recorded on insert and compared below, so a resource whose fetch constant
  // changed is treated as a different sheet rather than served stale.
  static std::atomic<std::uint64_t> clock{0};
  for (auto& entry : std::span(cache, kUiAtlasCacheEntries)) {
    if (entry.resource == resource) {
      slot = &entry;
      entry.last_used = clock.fetch_add(1, std::memory_order_relaxed);
      break;
    }
  }
  if (slot == nullptr) {
    const auto* object = memory->TranslateVirtual<const std::uint8_t*>(resource);
    if (object == nullptr) return false;
    const auto word = [&](std::uint32_t offset) -> std::uint32_t {
      const auto* q = object + offset;
      return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) |
             std::uint32_t(q[3]);
    };
    const std::uint32_t fetch0 = word(0x1C), fetch1 = word(0x20), size_dword = word(0x24);
    const std::uint32_t fetch2 = size_dword;   // the third dword that defines the decode
    const std::uint32_t width = (size_dword & 0x1FFFu) + 1u;
    const std::uint32_t height = ((size_dword >> 13) & 0x1FFFu) + 1u;
    const std::uint32_t format = fetch1 & 0x3Fu;
    // The base address is the 4 KB-aligned field of the second fetch dword (bits 12-31); bits 0-11 carry the format (0-5) and the
    // endianness (6-7). Masking only the low six bits read every sheet 64 bytes late. On the font sheet B1F23028 that moved each
    // glyph one cell (16 texels) to the right, so CAREER drew as DBSFFS. Measured: fetch dword1 0xB1F24054 gives base B1F24000,
    // and sampling the same cells 16 texels left reads C-A-R-E-E-R.
    // The fetch holds the physical address: bits 0-28 of the physical window, which the title's virtual view maps at 0xA0000000 +
    // physical. The earlier mask kept the fetch's high bits, which only happened to be right for the font sheet (0xB1 = 0xA0 + 0x11):
    // a 0xE7-based 8888 panel read the unmapped window and decoded to zeros.
    const std::uint32_t base = ((fetch1 & 0x1FFFFFFFu) & ~0xFFFu) | 0xA0000000u;
    if (REXCVAR_GET(native_root_snapshot) && base == kRootSheetBase) {
      // The chain root is a resolve destination: its memory is not backed in zero emulation, so it is not read. The presenter fills
      // this placeholder from the frame's own root snapshot (ComposeRootSnapshotFrame).
      out->width = OutputWidth();
      out->height = OutputHeight();
      out->row_bytes = OutputWidth() * 4u;
      out->format = thps::native_renderer::TexturePacket::Format::rgba8;
      out->dimension = thps::native_renderer::TexturePacket::Dimension::image_2d;
      out->shared_rgba.reset();
      out->rgba.clear();
      out->mips.clear();
      return true;
    }
    const bool tiled = ((fetch0 >> 31) & 1u) != 0;
    const std::uint32_t pitch_texels = ((fetch0 >> 22) & 0x1FFu) * 32u;
    // Packed mips (fetch dword 5, bit 11): a texture whose shorter side is 16 texels or less keeps its base level inside the 32x32 mip
    // tail, 16 texels in - along x when square or taller than wide, along y when wider (the SDK's GetPackedMipOffset, packed_mip 0). Read
    // from block (0,0), the 8x8 white sheet the bars are tinted from, and the 64x16 and 32x16 bar sheets, decoded to zeros and drew black.
    const std::uint32_t fetch5 = word(0x30);
    std::uint32_t tail_x_blocks = 0, tail_y_blocks = 0;
    if (((fetch5 >> 11) & 1u) != 0) {
      const auto log2_ceil = [](std::uint32_t v) { std::uint32_t l = 0; while ((1u << l) < v) ++l; return l; };
      const std::uint32_t log2_width = log2_ceil(width), log2_height = log2_ceil(height);
      if (std::min(log2_width, log2_height) <= 4u) {
        const std::uint32_t block_size = format == 0x06u ? 1u : 4u;
        (log2_width > log2_height ? tail_y_blocks : tail_x_blocks) = 16u / block_size;
      }
    }
    // 0x14 = k_DXT4_5 (BC3, 16 bytes per block) and 0x12 = k_DXT1 (BC1, 8 bytes per block). Both are formats the renderer
    // already accepts, so they need no CPU decode - only the block size differs.
    // 0x13 = k_DXT2_3 (BC2): 16 bytes per block, the first eight explicit 4-bit alpha and the last eight a four-colour BC1 block. BC2 has
    // no TexturePacket format and its alpha cannot be re-encoded as BC3 alpha indices exactly, so these sheets (small: the 8x32 balance-bar
    // arrow at 0xB1E57028 is one) are decoded to RGBA8 here. Before, every batch sampling one was dropped as 'not handled'.
    // 0x06 = k_8_8_8_8 (ARGB, one texel per 4 bytes): the panels the title draws as rect lists sample it.
    const bool rgba8 = format == 0x06u;
    const bool bc2 = format == 0x13u;
    const std::uint32_t endian = (fetch1 >> 6) & 3u;
    const std::uint32_t bytes_per_block = format == 0x14u ? 16u : (bc2 ? 16u : (format == 0x12u ? 8u : (rgba8 ? 4u : 0u)));
    if (bytes_per_block == 0 || width == 0 || height == 0 || width > 4096 || height > 4096) {
      static std::atomic<std::uint32_t> warned{0};
      if (warned.fetch_add(1, std::memory_order_relaxed) < 12) {
        REXLOG_WARN("native ui: sheet {:08X} is {}x{} format 0x{:02X} (dword1 {:08X}), not handled", resource, width,
                    height, format, fetch1);
      }
      return false;
    }
    const std::uint32_t bytes_per_block_log2 = bytes_per_block == 16u ? 4u : (bytes_per_block == 4u ? 2u : 3u);
    const std::uint32_t block_width = rgba8 ? width : (width + 3u) / 4u;
    const std::uint32_t block_height = rgba8 ? height : (height + 3u) / 4u;
    const std::uint32_t pitch_blocks = rgba8 ? (pitch_texels ? pitch_texels : block_width)
                                             : (pitch_texels ? ((pitch_texels / 4u + 31u) / 32u) * 32u : block_width);
    const std::size_t bytes = std::size_t(block_width) * block_height * bytes_per_block;
    const auto* source = memory->TranslateVirtual<const std::uint8_t*>(base);
    if (source == nullptr) return false;
    // The bytes this sheet's blocks occupy. The tiled layout reaches past width x height, so the footprint is the largest block
    // offset read, not the image size. A footprint that is not mapped is not read: the read faulted the presenter thread, the fault
    // handler re-entered it, and presents stopped while the guest waited in its retirement wait.
    // In zero emulation a resolve destination is such a sheet, since its copy-out never writes its memory.
    const auto source_offset = [&](std::uint32_t bx, std::uint32_t by) -> std::size_t {
      bx += tail_x_blocks;
      by += tail_y_blocks;
      return tiled ? TiledOffset2D(bx, by, pitch_blocks, bytes_per_block_log2)
                   : (std::size_t(by) * pitch_blocks + bx) * bytes_per_block;
    };
    std::size_t footprint = 0;
    for (std::uint32_t by = 0; by < block_height; ++by) {
      for (std::uint32_t bx = 0; bx < block_width; ++bx) {
        const std::size_t src = source_offset(bx, by);
        if (src + bytes_per_block <= 0x400000u) footprint = std::max(footprint, src + bytes_per_block);
      }
    }
    if (footprint == 0) return false;
    const std::uint32_t last = base + std::uint32_t(footprint) - 1u;
    auto* heap_first = memory->LookupHeap(base);
    auto* heap_last = memory->LookupHeap(last);
    if (heap_first == nullptr || heap_last == nullptr ||
        heap_first->QueryRangeAccess(base, last) == rex::memory::PageAccess::kNoAccess ||
        heap_last->QueryRangeAccess(base, last) == rex::memory::PageAccess::kNoAccess) {
      static std::atomic<std::uint32_t> unmapped{0};
      if (unmapped.fetch_add(1, std::memory_order_relaxed) < 12) {
        REXLOG_WARN("native ui: sheet {:08X} reads {:08X}..{:08X}, which is not mapped; not sampled", resource, base, last);
      }
      return false;
    }
    auto payload = std::make_shared<std::vector<std::uint8_t>>(bytes);
    for (std::uint32_t by = 0; by < block_height; ++by) {
      for (std::uint32_t bx = 0; bx < block_width; ++bx) {
        const std::size_t src = source_offset(bx, by);
        const std::size_t dst = (std::size_t(by) * block_width + bx) * bytes_per_block;
        if (src + bytes_per_block > 0x400000u || dst + bytes_per_block > bytes) continue;
        if (rgba8) {
          // One ARGB texel, its bytes put in ARGB order by the fetch's endianness (fetch dword 1, bits 6-7): 2 = k_8in32 (each 32-bit
          // word reversed), 1 = k_8in16 (each 16-bit half reversed), 0 = none. Written out as RGBA8.
          std::uint8_t b[4] = {source[src], source[src + 1], source[src + 2], source[src + 3]};
          if (endian == 2) {
            std::swap(b[0], b[3]);
            std::swap(b[1], b[2]);
          } else if (endian == 1) {
            std::swap(b[0], b[1]);
            std::swap(b[2], b[3]);
          }
          (*payload)[dst + 0] = b[1];
          (*payload)[dst + 1] = b[2];
          (*payload)[dst + 2] = b[3];
          (*payload)[dst + 3] = b[0];
          continue;
        }
        for (std::size_t i = 0; i + 1 < bytes_per_block; i += 2) {   // k_8in16: swap each 16-bit word
          (*payload)[dst + i] = source[src + i + 1];
          (*payload)[dst + i + 1] = source[src + i];
        }
      }
    }
    if (bc2) payload = DecodeBc2ToRgba8(*payload, width, height);
    // Insert: first free slot, otherwise the least recently used one.
    UiAtlasEntry* target = nullptr;
    for (auto& entry : std::span(cache, kUiAtlasCacheEntries)) {
      if (entry.resource == 0) { target = &entry; break; }
    }
    if (target == nullptr) {
      target = &cache[0];
      for (auto& entry : std::span(cache, kUiAtlasCacheEntries)) {
        if (entry.last_used < target->last_used) target = &entry;
      }
    }
    target->fetch0 = fetch0;
    target->fetch1 = fetch1;
    target->fetch2 = fetch2;
    target->last_used = clock.fetch_add(1, std::memory_order_relaxed);
    target->resource = resource;
    target->base = base;
    target->width = width;
    target->height = height;
    if (width == 1024u && height == 256u) g_font_sheet_resource.store(resource, std::memory_order_relaxed);
    target->format = (rgba8 || bc2)           ? thps::native_renderer::TexturePacket::Format::rgba8
                     : bytes_per_block == 16u ? thps::native_renderer::TexturePacket::Format::bc3_rgba
                                              : thps::native_renderer::TexturePacket::Format::bc1_rgba;
    {   // The packet validator rejects a sheet whose row_bytes or payload size disagrees with its declared shape, so log the
        // numbers that decide it rather than only the rejection.
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 16) {
        THPS_HOT_LOG("native ui: sheet {:08X} {}x{} format=0x{:02X} pitch={} blocks={}x{} row_bytes={} bytes={} tail={},{}", resource,
                    width, height, format, pitch_texels, block_width, block_height, (block_width) * bytes_per_block, bytes,
                    tail_x_blocks, tail_y_blocks);
      }
    }
    // Dump each sheet as it is first cached (this block runs only on insert), up to six per run, so the in-game upload can be compared
    // pixel for pixel with the verified offline decoder. Two files per sheet:
    //   guest-<resource>.bin    the raw guest bytes this sheet decodes from (tiled, k_8in16),
    //   upload-<resource>.bin   the untiled payload actually handed to the GPU.
    // atlas_decode the first with --tiled and the second without, and any difference means the upload path (tile order, the 16-bit
    // swap, or the block pitch) diverges from the offline decoder; no difference means the UVs are what is wrong.
    {
      const std::string directory = REXCVAR_GET(native_mark_capture_dir);
      static std::atomic<std::uint32_t> dumped{0};
      if (!directory.empty() && dumped.fetch_add(1, std::memory_order_relaxed) < 6) {
        const std::string tag = std::to_string(resource);
        if (std::FILE* f = std::fopen((directory + "/upload-" + tag + ".bin").c_str(), "wb"); f != nullptr) {
          std::fwrite(payload->data(), 1, payload->size(), f);
          std::fclose(f);
        }
        if (std::FILE* f = std::fopen((directory + "/guest-" + tag + ".bin").c_str(), "wb"); f != nullptr) {
          std::fwrite(source, 1, bytes, f);
          std::fclose(f);
        }
        REXLOG_INFO("native ui: dumped guest and upload bytes for sheet {:08X} ({} bytes)", resource, bytes);
      }
    }
    target->payload = payload;
    slot = target;
    g_ui_uploads.fetch_add(1, std::memory_order_relaxed);
    THPS_HOT_LOG("native ui: uploaded sheet {}x{} BC3 from {:08X} (resource {:08X}, {} bytes, tiled={}, pitch={})",
                width, height, base, resource, bytes, tiled, pitch_blocks * 4u);
  }
  out->width = slot->width;
  out->height = slot->height;
  out->row_bytes = slot->format == thps::native_renderer::TexturePacket::Format::rgba8
                       ? slot->width * 4u
                       : ((slot->width + 3u) / 4u) *
                             (slot->format == thps::native_renderer::TexturePacket::Format::bc1_rgba ? 8u : 16u);
  // The format must match the block size used for row_bytes above. Forcing bc3 here gave a DXT1 sheet 16-byte blocks with an
  // 8-byte row, so DrawPacket validation computed expected_row=16 against row_bytes=8 and rejected the whole pass with
  // "Incomplete texture bytes or native sampler payload" - which read like a size problem and was a format problem.
  out->format = slot->format;
  out->dimension = thps::native_renderer::TexturePacket::Dimension::image_2d;
  out->shared_rgba = slot->payload;
  // The guest surface this sheet was decoded from, so composition can recognise a texture the title composited from its own render target (the
  // picture-in-picture inset) instead of from an asset.
  out->guest_address = slot->base;
  // Said once per sheet: the address a UI batch samples, and the resolve destinations the title has produced. The inset's quad is a UI batch sampling a
  // resolve destination, and this pair of lines is what tells a missed match from a wrong one.
  {
    static std::mutex sheet_mutex;
    static std::set<std::uint32_t> sheets_seen;
    std::lock_guard lock(sheet_mutex);
    if (sheets_seen.size() < 40u && sheets_seen.insert(slot->base).second) {
      std::string resolved;
      for (const auto& target : thps::native_scene_draw::ResolvedTargets())
        resolved += std::format(" {:08X}x{}x{}", target.base, target.width, target.height);
      THPS_HOT_LOG("native ui sheet {:08X} ({}x{}) resolved-targets so far [{}]", slot->base, slot->width, slot->height, resolved);
    }
  }
  return slot->payload != nullptr;
}

// Set by BuildUiPackets when the frame contains a batch that looks like text: an opaque vertex colour (alpha >= 0xC0) and
// UVs that address a sub-rectangle of the sheet rather than the whole 0..1 panel. Capturing on batch count caught panels.
static std::atomic<bool> g_frame_has_text{false};
// Set when any batch in the frame was text-like *before* the transparency skip. The gate selects on this so the capture lands on a
// frame that contains text even when that text is among the batches the skip removes; otherwise the skip can hide the very frame
// the capture is looking for, which is what stopped four consecutive runs from capturing.
// Per frame: how many text-like batches were actually emitted (after the sheet, short, offscreen and transparency skips). This is
// the number the capture decision must use: a run-wide latch captures arbitrary frames, so a frame is captured only when this is
// non-zero. The histogram over the run says whether such frames exist at all, which distinguishes "the gate never lands on them"
// from "no text batch is ever emitted".
// NDC bounds of the batch the clip filter last examined, so the emit-side log can report them without recomputing.
static float g_last_bounds[4] = {0, 0, 0, 0};
static std::atomic<std::uint32_t> g_frame_text_emitted{0};
// Per-frame id lists, so the gate's idea of "text" can be compared with what actually reaches the pass. The gate used to count
// batches by vertex colour alone (`text_alpha`), which every opaque backdrop quad satisfies, so it fired on frames whose emitted
// batches were all single full-sheet quads - the gate and the emit list disagreed and the contradiction went unnoticed.
struct FrameIdList {
  std::uint32_t ids[64] = {};
  int count = 0;
  void Add(std::uint32_t id) {
    if (count < 64) ids[count++] = id;
  }
};
static FrameIdList g_frame_alpha_ids;      // counted by vertex colour alone
static FrameIdList g_frame_multiglyph_ids;  // 8+ vertices and 3+ distinct UV cells
static FrameIdList g_frame_emitted_ids;     // actually reached the pass
static std::atomic<std::uint64_t> g_frames_0{0}, g_frames_1_5{0}, g_frames_6p{0};
static std::atomic<std::uint32_t> g_frames_total{0};
// Why a text-coloured batch did not reach the pass.
static std::atomic<std::uint32_t> g_text_drop_short{0}, g_text_drop_sheet{0}, g_text_drop_offscreen{0},
    g_text_drop_transparent{0};
// The title's menu art: the indexed quads recorded since the last present (`NoteMenuArt`, title_replacement_hooks.cpp), composed as
// textured quads in the text's vertex layout, screen mapping and fixture shader, so they sit behind the text. The geometry and the
// sheet are the title's; the shader is the UI fixture (texture times vertex colour). A quad whose sheet cannot be uploaded is skipped.
std::vector<thps::native_renderer::DrawPacket> BuildMenuArtPackets(rex::memory::Memory* memory,
                                                                    const thps::native_renderer::DrawPacket& frame_template) {
  using thps::native_renderer::DrawPacket;
  std::vector<DrawPacket> packets;
  const auto quads = thps::ui_batch::TakeMenuArt();
  if (memory == nullptr || quads.empty()) return packets;
  const auto vertex_shader = LoadBringupShader("ui_dd.vert.spv");
  const auto pixel_shader = LoadBringupShader("ui_dd.frag.spv");
  if (vertex_shader.empty() || pixel_shader.empty()) return packets;
  const float two_over_width = 2.f / float(frame_template.width);
  const float two_over_height = 2.f / float(frame_template.height);
  const float plus_one = 1.f;
  const float flip_y = float(REXCVAR_GET(native_ui_c255_y));
  std::size_t skipped = 0, skipped_w = 0;
  for (const auto& quad : quads) {
    if (packets.size() >= thps::ui_batch::kMaxBatchesPerFrame) break;
    // The UI fixture's validator requires clip W of exactly 1 on every vertex, and one refused packet refuses the whole pass (the
    // text with it). A quad whose W is not 1 is not a screen-space quad this fixture can draw, so it is skipped and counted.
    bool unit_w = true;
    for (std::size_t k = 0; k < 4; ++k) {
      float w = 0.f;
      std::memcpy(&w, quad.vertices.data() + k * 28u + 12u, sizeof(w));
      if (w != 1.f) unit_w = false;
    }
    if (!unit_w) {
      ++skipped_w;
      continue;
    }
    thps::native_renderer::TexturePacket atlas;
    if (!BuildUiAtlas(memory, quad.texture, &atlas)) {
      ++skipped;
      continue;
    }
    DrawPacket packet = frame_template;
    packet.abi = DrawPacket::Abi::ui_dd_fixture_v1;
    packet.stride = 28;
    UseBringupShader(packet.vertex_shader, "ui_dd.vert.spv", vertex_shader);
    UseBringupShader(packet.pixel_shader, "ui_dd.frag.spv", pixel_shader);
    packet.vertices.assign(quad.vertices.begin(), quad.vertices.end());
    // The quad list's two triangles over the four vertices in index order, as the title's index buffer names them.
    packet.indices = {0, 1, 3, 3, 1, 2};
    packet.textures.clear();
    packet.textures.push_back(std::move(atlas));
    packet.vertex_constants.assign(256, std::array<std::uint32_t, 4>{0, 0, 0, 0});
    packet.ndc_scale = {1.f, 1.f, 1.f, 1.f};
    packet.ndc_offset = {0.f, 0.f, 0.f, 0.f};
    std::memcpy(&packet.vertex_constants[154][2], &two_over_width, sizeof(two_over_width));
    std::memcpy(&packet.vertex_constants[154][3], &two_over_height, sizeof(two_over_height));
    std::memcpy(&packet.vertex_constants[255][0], &plus_one, sizeof(plus_one));
    std::memcpy(&packet.vertex_constants[255][1], &flip_y, sizeof(flip_y));
    packet.alpha_test = true;
    packet.alpha_compare = DrawPacket::Compare::greater;
    packet.alpha_reference = REXCVAR_GET(native_ui_alpha_ref);
    packet.blend = true;
    packet.color_blend.source = DrawPacket::BlendFactor::source_alpha;
    packet.color_blend.destination = DrawPacket::BlendFactor::inverse_source_alpha;
    packet.color_blend.operation = DrawPacket::BlendOperation::add;
    packet.alpha_blend.source = DrawPacket::BlendFactor::one;
    packet.alpha_blend.destination = DrawPacket::BlendFactor::inverse_source_alpha;
    packet.alpha_blend.operation = DrawPacket::BlendOperation::add;
    packet.initial_clear.reset();
    packet.initial_color.clear();
    packet.initial_depth.clear();
    packet.initial_clear_order = 0;
    packet.resource_generation = 1;
    packets.push_back(std::move(packet));
  }
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 40) {
    REXLOG_INFO("native menu art: {} quads composed, {} refused for their sheet, {} skipped for clip W not 1", packets.size(),
                skipped, skipped_w);
  }
  return packets;
}

// The title's blend word (RB_BLENDCONTROL): colour source, destination and operation in bits 0-4, 8-12 and 5-7; alpha in 16-20,
// 24-28 and 21-23. The codes are the ones postfx_capture_adapter decodes for the postfx path, so both paths read one word.
thps::native_renderer::DrawPacket::BlendFactor BlendFactorOf(std::uint32_t code) {
  using F = thps::native_renderer::DrawPacket::BlendFactor;
  switch (code) {
    case 0: return F::zero;
    case 1: return F::one;
    case 4: return F::source_color;
    case 5: return F::inverse_source_color;
    case 6: return F::source_alpha;
    case 7: return F::inverse_source_alpha;
    case 8: return F::destination_color;
    case 9: return F::inverse_destination_color;
    case 10: return F::destination_alpha;
    case 11: return F::inverse_destination_alpha;
    case 16: return F::source_alpha_saturate;
    default: return F::source_alpha;
  }
}
thps::native_renderer::DrawPacket::BlendOperation BlendOperationOf(std::uint32_t code) {
  using O = thps::native_renderer::DrawPacket::BlendOperation;
  switch (code) {
    case 1: return O::subtract;
    case 2: return O::minimum;
    case 3: return O::maximum;
    case 4: return O::reverse_subtract;
    default: return O::add;
  }
}
void ApplyBlendControl(thps::native_renderer::DrawPacket& packet, std::uint32_t raw) {
  packet.blend = true;
  packet.color_blend = {BlendFactorOf(raw & 31u), BlendFactorOf((raw >> 8) & 31u), BlendOperationOf((raw >> 5) & 7u)};
  packet.alpha_blend = {BlendFactorOf((raw >> 16) & 31u), BlendFactorOf((raw >> 24) & 31u), BlendOperationOf((raw >> 21) & 7u)};
}

std::vector<thps::native_renderer::DrawPacket> BuildUiPackets(rex::memory::Memory* memory,
                                                           const thps::native_renderer::DrawPacket& frame_template) {
  // One packet per batch, in draw order, each with the sheet its own draw sampled. Selecting a single batch was what
  // kept landing on strings that are faded or hidden at that instant; drawing every batch means whatever is genuinely
  // visible appears, and the invisible ones cost a degenerate packet each.
  std::vector<thps::native_renderer::DrawPacket> packets;
  const auto batches_now = thps::ui_batch::TakeFrame();
  // native_late_ui_layout_log: which render target each of this present's batches was drawn into (the loading screen's own target or RT0).
  if (REXCVAR_GET(native_late_ui_layout_log) != 0u && !batches_now.empty()) {
    static std::atomic<std::uint32_t> lines{0};
    if (lines.fetch_add(1, std::memory_order_relaxed) < REXCVAR_GET(native_late_ui_layout_log)) {
      std::string targets;
      for (const auto& batch : batches_now) targets += std::format(" {:08X}/t{}", batch.render_target, batch.thread);
      REXLOG_INFO("native late ui batches: present {} capture t{} targets{}", g_presents, std::uint32_t(gettid()), targets);
    }
  }
  {
    // The two numbers the drain question turns on: batches taken by this call, and DrawPrimitiveUP calls since the previous one.
    static std::atomic<std::uint64_t> last_calls{0};
    static std::atomic<std::uint32_t> logged{0};
    const std::uint64_t calls_now = thps::ui_batch::UpCalls().load(std::memory_order_relaxed);
    const std::uint64_t previous = last_calls.exchange(calls_now, std::memory_order_relaxed);
    // Sample across the whole run, not the first forty presents: the capture window is 6000-18000, so a 40-line cap caught only
    // boot. Every 500th call covers present 500, 1000, ... including every capture present.
    const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed);
    if (n % 500u == 0u) {
      THPS_HOT_LOG("native ui: takedown present={} batches={} up_calls_delta={} up_calls={}", g_presents, batches_now.size(),
                  calls_now - previous, calls_now);
    }
  }
  g_frame_has_text.store(false, std::memory_order_relaxed);
  g_frame_text_emitted.store(0, std::memory_order_relaxed);
  g_frame_alpha_ids.count = 0;
  g_frame_multiglyph_ids.count = 0;
  g_frame_emitted_ids.count = 0;
  const auto& batches = batches_now;
  if (memory == nullptr || batches.empty()) return packets;
  const auto shaders_ok = [&](const char* name) { return !LoadBringupShader(name).empty(); };
  if (!shaders_ok("ui_dd.vert.spv") || !shaders_ok("ui_dd.frag.spv")) {
    static bool reported = false;
    if (!reported) {
      reported = true;
      REXLOG_WARN("native ui: ui_dd shaders not found beside the binary or under native-shaders/");
    }
    return packets;
  }
  const auto vertex_shader = LoadBringupShader("ui_dd.vert.spv");
  // The dual-texture pair (ui_dual, the audited 8AD8A17EC2D63185 / C58F737150D97311): colour from stage 1 at the second UV, alpha from stage 0.
  const auto dual_vertex_shader = LoadBringupShader("ui_dual.vert.spv");
  const auto dual_pixel_shader = LoadBringupShader("ui_dual.frag.spv");
  const bool debug_flat = REXCVAR_GET(native_ui_debug_flat);
  const auto pixel_shader = debug_flat ? LoadBringupShader("magenta.frag.spv")
                                       : LoadBringupShader("ui_dd.frag.spv");
  {
    // Which pixel shader is actually bound, by name and size: magenta writes alpha 1 regardless of anything, so if the frame
    // is empty the shader may simply not be the one believed to be loaded.
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 3) {
      REXLOG_INFO("native ui: pixel shader {} ({} words), vertex {} ({} words), debug_flat={}",
                  debug_flat ? "magenta.frag.spv" : "ui_dd.frag.spv", pixel_shader.size(),
                  "ui_dd.vert.spv", vertex_shader.size(), debug_flat);
    }
    if (pixel_shader.empty()) return packets;
  }
  std::uint64_t draw_id = 2;
  std::size_t emitted = 0, skipped_sheet = 0, skipped_short = 0, skipped_offscreen = 0, skipped_transparent = 0,
               skipped_backdrop = 0;
  for (const auto& batch : batches) {
    const bool text_alpha = batch.alpha_at_append >= 0xC0u;   // opaque vertex colour (a fade also has this)
    if (text_alpha) g_frame_alpha_ids.Add(batch.id);
    // Declared at the loop's own scope so the emit-side log can report them: the classification below happens inside nested blocks
    // and a variable declared there is not visible at the emit point.
    std::uint32_t distinct_uv_cells = 0;
    bool text_like = false;

    if (batch.count < 4 || packets.size() >= thps::ui_batch::kMaxBatchesPerFrame) {
      ++skipped_short;
      if (text_alpha) {
        if (g_text_drop_short.fetch_add(1, std::memory_order_relaxed) < 8)
          REXLOG_INFO("native ui: text batch id={} dropped: short (count={})", batch.id, batch.count);
      }
      continue;
    }
    thps::native_renderer::DrawPacket packet = frame_template;
    packet.abi = thps::native_renderer::DrawPacket::Abi::ui_dd_fixture_v1;
    packet.stride = 28;
    UseBringupShader(packet.vertex_shader, "ui_dd.vert.spv", vertex_shader);
    UseBringupShader(packet.pixel_shader, debug_flat ? "magenta.frag.spv" : "ui_dd.frag.spv", pixel_shader);
    packet.vertices = batch.vertices;
    if (REXCVAR_GET(native_ui_force_white)) {
      // Vertex layout: x, y, z, w (host-order floats), then the colour word at offset 16 (host order after the swap).
      for (std::size_t i = 0; i + 27 < packet.vertices.size(); i += 28) {
        packet.vertices[i + 16] = 0xFF; packet.vertices[i + 17] = 0xFF;
        packet.vertices[i + 18] = 0xFF; packet.vertices[i + 19] = 0xFF;
      }
    }
    packet.vertex_constants.assign(256, std::array<std::uint32_t, 4>{0, 0, 0, 0});
    for (std::size_t i = 0; i + 3 < batch.vertex_constants.size() && i / 4 < 256; i += 4) {
      for (int lane = 0; lane < 4; ++lane) packet.vertex_constants[i / 4][lane] = batch.vertex_constants[i + lane];
    }
    // BOOTSTRAP constants (labelled): c154.zw is the screen scale, c255 = (+1, +1) - the x offset and the Y multiplier, see below.
    // ndc_scale/ndc_offset come from the guest viewport and are (1,1,1,1)/(0,0,0,0) here. They must be set: the packet
    // inherits the template's, which are zero, and the shader ends with `* ndc_scale + ndc_offset * w`, so a zero scale
    // collapses every vertex to the origin and nothing rasterises. The packet diff against the magenta-visible run showed
    // exactly this one field differing.
    packet.ndc_scale = {1.f, 1.f, 1.f, 1.f};
    packet.ndc_offset = {0.f, 0.f, 0.f, 0.f};
    // The title lays its UI out in the pixels of the target it draws into (RT0, 1040x584), not of the 1280x720 window: the ESRB notice's text is
    // centred at x=518 (1040 / 2), not 640, and the whole layer sat at about 81% of the window (the user's "about 75%"). The scene is stretched to the
    // window by scaling its viewport (4d12a212); the UI gets the same stretch from the screen scale, c154.zw = 2 / target size.
    constexpr float kUiTargetWidth = 1040.f, kUiTargetHeight = 584.f;
    const bool fit_target = REXCVAR_GET(native_ui_fit_target);
    const float two_over_width = 2.f / (fit_target ? kUiTargetWidth : float(packet.width));
    const float two_over_height = 2.f / (fit_target ? kUiTargetHeight : float(packet.height));
    const float offset_zero = 0.f, minus_one = -1.f;
    std::memcpy(&packet.vertex_constants[154][2], &two_over_width, sizeof(two_over_width));
    std::memcpy(&packet.vertex_constants[154][3], &two_over_height, sizeof(two_over_height));
    // The vertex program computes `guest_x = x * c154.z - c255.x`, so getting `px * c154.z - 1` (the mapping the clip filter uses,
    // and the only one that puts 0..width on -1..1) requires c255.x = **+1**, not -1 and not 0:
    //   c255.x = 0  -> px=0 maps to  0, px=width maps to +2   (UI one screen-width right)
    //   c255.x = -1 -> px=0 maps to +1, px=width maps to +3   (UI pushed off the right edge entirely - measured as an 18x drop
    //                                                          in drawn area that looked like progress and was not)
    //   c255.x = +1 -> px=0 maps to -1, px=width maps to +1   (correct)
    // For y the shader multiplies by c255.y: with +1 the screen top (y = 0) maps to Vulkan's NDC -1, which is the top of the target.
    const float plus_one = 1.f;
    std::memcpy(&packet.vertex_constants[255][0], &plus_one, sizeof(plus_one));
    // The Y multiplier. `ui_dd.vert` multiplies by c255.y and does not negate, so this value is the one flip between the guest's
    // Y-up convention and Vulkan's Y-down. +1 is the flip the scene passes make; -1 turned the whole layout upside down.
    const float flip_y = float(REXCVAR_GET(native_ui_c255_y));
    std::memcpy(&packet.vertex_constants[255][1], &flip_y, sizeof(flip_y));
    (void)offset_zero;
    if (REXCVAR_GET(native_ui_bootstrap_constants)) {
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 1) {
        REXLOG_INFO("native ui: BOOTSTRAP constants c154.zw=({:.7f},{:.7f}) c255=(+1,{:+.0f}) (live shadow was zero; NOT the "
                    "end state)", two_over_width, two_over_height, flip_y);
      }
    }
    // The sheet for this batch is the one its own DrawPrimitiveUP sampled, recorded in the snapshot (`batch.texture`). For a text
    // batch that is the sheet the text flush computed from the decomp's chain (`sub_8234FCA0`); for any other draw it is the stage-0
    // bind at the draw. Measured: a glyph batch's quads are 16x36 texel cells on the 4096x963 linear sheet B1F23028, where they read
    // as capital letters, and the 1024x256 sheet EA777028 is a string cache of whole strings, which those UVs do not address.
    packet.textures.clear();
    thps::native_renderer::TexturePacket atlas;
    const std::uint32_t sheet_resource = batch.texture;
    // Whiten every UI batch when asked. This is the second half of the agreed diagnostic: same route, same frames, one capture with
    // the guest's own vertex colours and one with white, compared on nonblack pixel count (r+g+b > 60) and looked at side by side.
    if (REXCVAR_GET(native_ui_force_white)) {
      for (std::size_t i = 0; i + 27 < packet.vertices.size(); i += 28) {
        packet.vertices[i + 16] = 0xFF; packet.vertices[i + 17] = 0xFF;
        packet.vertices[i + 18] = 0xFF; packet.vertices[i + 19] = 0xFF;
      }
    }
    // A sheet the title resolved its own render target into (the picture-in-picture inset) is not an asset: its guest memory is never written by our path, and
    // reading it as a sheet fails the batch - which is why the inset's quad was missing and only the black panel under it drew (`dropped: sheet
    // (resource=40060CC0)`). The pass it composits is rendered natively in composition, which fills this placeholder by its address.
    // The batch's sheet may name a resolve destination by its *object* (as in funpark) or only by its data address - and the address in the next zone is
    // another alias of the same physical page (0xA6734000 is 0xE6734000 through the 64 KB window). Both are looked up, the second by physical page, so a
    // zone change no longer turns the composite into an unmapped-sheet read that decodes to black.
    thps::native_scene_draw::ResolvedTarget resolved_target;
    bool is_resolve = thps::native_scene_draw::ResolvedTargetFor(sheet_resource, &resolved_target);
    // The registry knows a destination by the texture object last resolved through it, and the title reuses a freed object's address: after a movie
    // shown through a resolve, the pedestrian inset's first texture took the movie texture's object, and the lookup by object found the movie's
    // destination (E656B000, no longer written: the composite was dropped and the inset showed its black panel).
    // A match whose object no longer names that destination's page is stale; counted always, looked up again by page with native_resolve_sheet_current.
    if (is_resolve && memory != nullptr) {
      if (const auto* object = memory->TranslateVirtual<const std::uint8_t*>(sheet_resource); object != nullptr) {
        const auto* fetch = object + 0x20;
        const std::uint32_t fetch1 = (std::uint32_t(fetch[0]) << 24) | (std::uint32_t(fetch[1]) << 16) | (std::uint32_t(fetch[2]) << 8) | std::uint32_t(fetch[3]);
        const std::uint32_t page = (fetch1 & 0x1FFFFFFFu) & ~0xFFFu;
        if (page != (resolved_target.base & 0x1FFFFFFFu & ~0xFFFu)) {
          static std::atomic<std::uint64_t> stale{0};
          const bool current = REXCVAR_GET(native_resolve_sheet_current);
          const std::uint64_t n = stale.fetch_add(1, std::memory_order_relaxed) + 1u;
          thps::native_scene_draw::ResolvedTarget by_page;
          const bool found = thps::native_scene_draw::ResolvedTargetForPhysical(page, &by_page);
          if (n <= 16u || (n & (n - 1u)) == 0u)
            REXLOG_INFO("native ui: sheet object {:08X} matched resolve destination {:08X} ({}x{}) by a stale object: it names page {:08X} now ({}) - {} (#{})",
                        sheet_resource, resolved_target.base, resolved_target.width, resolved_target.height, page,
                        found ? std::format("destination {:08X} {}x{}", by_page.base, by_page.width, by_page.height) : std::string("no destination"),
                        current ? "taken by its page" : "kept (native_resolve_sheet_current off)", n);
          if (current) {
            is_resolve = found;
            if (found) resolved_target = by_page;
          }
        }
      }
    }
    if (!is_resolve && memory != nullptr) {
      if (const auto* object = memory->TranslateVirtual<const std::uint8_t*>(sheet_resource); object != nullptr) {
        const auto* fetch = object + 0x20;
        const std::uint32_t fetch1 = (std::uint32_t(fetch[0]) << 24) | (std::uint32_t(fetch[1]) << 16) | (std::uint32_t(fetch[2]) << 8) | std::uint32_t(fetch[3]);
        is_resolve = thps::native_scene_draw::ResolvedTargetForPhysical((fetch1 & 0x1FFFFFFFu) & ~0xFFFu, &resolved_target);
      }
    }
    if (const auto& resolved = resolved_target; is_resolve && resolved.width >= 64u && resolved.height >= 64u) {
      atlas.width = resolved.width;
      atlas.height = resolved.height;
      atlas.row_bytes = resolved.width * 4u;
      atlas.format = thps::native_renderer::TexturePacket::Format::rgba8;
      atlas.dimension = thps::native_renderer::TexturePacket::Dimension::image_2d;
      atlas.guest_address = resolved.base;
      // native_resolve_fetch_swizzle: the sheet's fetch constant (dword 3 at object + 0x28) names what the sampled alpha is; 5 is one.
      if (REXCVAR_GET(native_resolve_fetch_swizzle) && memory != nullptr)
        if (const auto* object = memory->TranslateVirtual<const std::uint8_t*>(sheet_resource); object != nullptr) {
          const auto* b = object + 0x28;
          const std::uint32_t word3 = (std::uint32_t(b[0]) << 24) | (std::uint32_t(b[1]) << 16) | (std::uint32_t(b[2]) << 8) | std::uint32_t(b[3]);
          atlas.alpha_one = ((word3 >> 10) & 7u) == 5u;
        }
      // No payload: the content is the native texture the resolve writes (RenderSession::resolve_region), bound by this address.
      packet.textures.push_back(std::move(atlas));
      packet.alpha_test = true;
      packet.alpha_compare = thps::native_renderer::DrawPacket::Compare::greater;
      packet.alpha_reference = REXCVAR_GET(native_ui_alpha_ref);
      // The same continuation state every other UI packet carries: without it the backend refuses this one with "Pass continuation must not reinitialize
      // attachments" and the batch is dropped at arrival - which is why the inset stayed a black rectangle even once its pass was rendered.
      // The batch's own blend and alpha test, as the console draws it: the quad composites the resolved texture over its panel.
      ApplyBlendControl(packet, batch.blend_control);
      {
        // The composite's own state, once per sheet object (goalcam inset holes): the title's
        // blend word, its alpha test (RB_COLORCONTROL / RB_ALPHA_REF at the batch) and the sheet's texture fetch constant, whose dword 3
        // swizzle says what the sampled alpha is (component 3 = the texel's alpha, 5 = one).
        static std::mutex mutex;
        static std::set<std::uint32_t> said;
        std::lock_guard lock(mutex);
        if (said.size() < 16u && said.insert(sheet_resource).second) {
          std::uint32_t words[6] = {};
          if (memory != nullptr)
            if (const auto* object = memory->TranslateVirtual<const std::uint8_t*>(sheet_resource); object != nullptr)
              for (int w = 0; w < 6; ++w) {
                const auto* b = object + 0x1C + 4 * w;
                words[w] = (std::uint32_t(b[0]) << 24) | (std::uint32_t(b[1]) << 16) | (std::uint32_t(b[2]) << 8) | std::uint32_t(b[3]);
              }
          const std::uint32_t swizzle = (words[3] >> 1) & 0xFFFu;
          REXLOG_INFO("native ui: inset composite state: sheet {:08X} -> {:08X} {}x{} blend_control={:08X} alpha_known={} color_control={:08X} "
                      "alpha_ref={:08X} fetch={:08X} {:08X} {:08X} {:08X} {:08X} {:08X} swizzle x{} y{} z{} w{} format={} alpha_one={}",
                      sheet_resource, resolved.base, resolved.width, resolved.height, batch.blend_control, batch.alpha.known,
                      batch.alpha.color_control, batch.alpha.reference_bits, words[0], words[1], words[2], words[3], words[4], words[5],
                      swizzle & 7u, (swizzle >> 3) & 7u, (swizzle >> 6) & 7u, (swizzle >> 9) & 7u, words[1] & 0x3Fu,
                      packet.textures.empty() ? false : packet.textures.front().alpha_one);
        }
      }
      packet.initial_clear.reset();
      packet.initial_color.clear();
      packet.initial_depth.clear();
      packet.initial_clear_order = 0;
      packet.draw_id = draw_id++;
      packet.resource_generation = 1;
      // QUADLIST -> triangles, the same mapping the rest of the batches get further down. Without it this packet went out with the
      // frame template's indices (the bootstrap's `0,0,0`), a zero-area triangle: the binding was right, the pass was right, and
      // nothing rasterised ("verts=112 indices=3 ... indices: 0 0 0").
      packet.indices.clear();
      for (std::uint32_t q = 0; q + 3 < batch.count; q += 4) {
        packet.indices.insert(packet.indices.end(),
                              {std::uint16_t(q), std::uint16_t(q + 1), std::uint16_t(q + 2),
                               std::uint16_t(q), std::uint16_t(q + 2), std::uint16_t(q + 3)});
      }
      // The object as well as the address: after a zone change the title reuses the address for a new object, and this line is how the two frames are told
      // apart in the log (sheet is the guest resource the UI batch names; guest is the physical base the resolve wrote).
      REXLOG_INFO("native ui: inset composite packet admitted (draw {}, {}x{} texture from the native resolve at {:08X}, object {:08X}, {} vertices {} indices, "
                  "blend {}, alpha_test {}, atlas {}x{} strides {} guest {:08X})",
                  packet.draw_id, resolved.width, resolved.height, resolved.base, sheet_resource, packet.vertices.size(), packet.indices.size(), packet.blend,
                  packet.alpha_test, packet.textures.front().width, packet.textures.front().height, packet.textures.front().row_bytes,
                  packet.textures.front().guest_address);
      packet.ui_position = std::int32_t(&batch - batches.data());   // the batch it came from: where a UI-walk scene packet goes
      packets.push_back(std::move(packet));
      ++emitted;
      continue;
    }
    // A batch whose sheet cannot be uploaded is skipped rather than submitted with no texture: the UI ABI then rejects the
    // whole pass for its texture count, which fails every other batch in the frame along with it.
    if (!BuildUiAtlas(memory, sheet_resource, &atlas)) {
      ++skipped_sheet;
      if (text_alpha) {
        if (g_text_drop_sheet.fetch_add(1, std::memory_order_relaxed) < 8)
          REXLOG_INFO("native ui: text batch id={} dropped: sheet (resource={:08X})", batch.id, batch.texture);
      }
      continue;
    }
    // The UV mip-scaling experiment was measured and refuted (it turns the frame fully black) and is deleted rather than left
    // behind a cvar: the sheet is now whatever stage 0 has bound, so scaling the UVs into another sheet's space has no meaning.
    packet.textures.push_back(std::move(atlas));
    // The UI ABI's own specialization is `alpha_test_enabled`, and the validator accepts an alpha test only with
    // `compare == greater`. Without it the shader's `colour + colour` writes a filled quad wherever the glyph's coverage is
    // non-zero, because nothing discards the transparent texels - which reads as a solid black block, not as text.
    packet.alpha_test = true;
    packet.alpha_compare = thps::native_renderer::DrawPacket::Compare::greater;
    packet.alpha_reference = REXCVAR_GET(native_ui_alpha_ref);
    // `ui_dd.frag` gates its discard on a *specialization constant*
    // (`layout(constant_id=0) const bool alpha_test_enabled=false;`), and a specialization constant is baked at pipeline
    // creation - setting the packet's alpha_test field changes nothing unless this vector carries id 0. No one set it, so the
    // discard was compiled out and every quad rasterised its whole cell: the alpha test was never running, which is why raising
    // the reference to 0.95 erased nothing.
    // NOTE: do **not** populate `pixel_shader.specialization` here. The backend builds its own
    // `RenderSpecConstant(alpha_test_enabled_id=0, packet.alpha_test)` for UI pipelines (plume_backend.cpp:1219) and rejects any
    // packet that carries a specialization of its own with "Packet operation is not implemented by the native backend"
    // (plume_backend.cpp:153-156). Setting it here made every UI pass fail to submit, which is why captures stopped.
    // Source-alpha blending, so glyph fragments composite over the clear instead of replacing it.
    //
    // `blend` was never set, and it is the flag the pipeline reads (`blend.blendEnabled = packet.blend`), so the factors below
    // were inert and every fragment replaced the target outright - measured as `blend=false` in the emit log. That is why colour
    // alpha never mattered and the panels covered the text.
    // The title's own blend for this batch (the word at its draw). Text is 07060706, source-alpha; the full-screen quads under the
    // menu are additive or source-alpha by the title's own choice, and a fixed blend here covered the scene with them.
    ApplyBlendControl(packet, batch.blend_control);
    // The title's own alpha test, when the raster is observed: off where it draws none (the HUD's faint art, which the fixed test above
    // discarded whole), its reference where it tests. The UI pipeline compares `greater` only; the title's GEQUAL tests differ from it at
    // the one reference value.
    if (batch.alpha.known && REXCVAR_GET(native_ui_title_alpha)) {
      packet.alpha_test = (batch.alpha.color_control & 8u) != 0;
      const float reference = std::bit_cast<float>(batch.alpha.reference_bits);
      if (packet.alpha_test && std::isfinite(reference)) packet.alpha_reference = std::clamp(reference, 0.f, 1.f);
    }
    packet.initial_clear.reset();
    packet.initial_color.clear();
    packet.initial_depth.clear();
    packet.initial_clear_order = 0;
    packet.draw_id = draw_id++;
    packet.resource_generation = 1;
    {
      // Is this batch text? An opaque vertex colour plus UVs that are a sub-rectangle of the sheet. A panel is 0..1 and
      // often transparent; text carries alpha >= 0xC0 and addresses a glyph cell.
      // Append byte-swaps each 4-byte group, so the guest's big-endian colour word (A,R,G,B) lands as (B,G,R,A) - the alpha
      // byte is at offset 19, not 16. Reading 16 read blue, which is 0x00 for text, which is why every text batch in the frame
      // was classified as a panel while the raw hook census counted 16,988 of them.
      std::uint8_t alpha = 0;
      if (packet.vertices.size() >= 20) alpha = packet.vertices[19];
      float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
      for (std::size_t v = 0; v + 27 < packet.vertices.size(); v += 28) {
        float u = 0.f, w = 0.f;
        // The 28-byte text vertex is x, y, z, w (16 bytes), the colour word (4), then u and v. Reading u at +24 and v at +28
        // ran into the next vertex, which is why every batch looked like a panel with absurd UVs (v up to 276).
        std::memcpy(&u, packet.vertices.data() + v + 20, sizeof(u));
        std::memcpy(&w, packet.vertices.data() + v + 24, sizeof(w));
        u0 = std::min(u0, u); u1 = std::max(u1, u);
        v0 = std::min(v0, w); v1 = std::max(v1, w);
      }
      // What the shader will see: the colour DWORD as a little-endian uint from the packet buffer, unpacked the way
      // ui_dd.vert does it (unpackUnorm4x8(packed).zyxw).
      std::uint32_t colour_dword = 0;
      if (packet.vertices.size() >= 20) {
        std::memcpy(&colour_dword, packet.vertices.data() + 16, sizeof(colour_dword));
      }
      const float bx = float(colour_dword & 0xFFu) / 255.f, gx = float((colour_dword >> 8) & 0xFFu) / 255.f;
      const float rx = float((colour_dword >> 16) & 0xFFu) / 255.f, ax = float((colour_dword >> 24) & 0xFFu) / 255.f;
      // .zyxw on (bx, gx, rx, ax) gives (rx, gx, bx, ax).
      // A batch whose every vertex has alpha 0 is invisible under any blend that respects alpha: the fragment is
      // texel * colour, so alpha comes out texel_alpha * 0 = 0. That is measured from the guest's own vertex data, not inferred
      // from a register layout, and it is why the title's panels are overlays rather than opaque quads.
      // A batch whose every vertex has alpha 0 draws nothing under alpha blending, so it no longer needs a skip of its own: the
      // blend state from the guest does that job. The measurement stays for the record.
      bool fully_transparent = true;
      std::uint32_t first_packet_alpha = 0;
      for (std::size_t v = 0; v + 27 < packet.vertices.size(); v += 28) {
        if (v == 0) first_packet_alpha = packet.vertices[v + 19];
        if (packet.vertices[v + 19] != 0) { fully_transparent = false; break; }
      }
      // The discrepancy under test: the same batch's alpha as the guest supplied it (source[16]) and as the packet carries it
      // (vertices[19]). Append maps out[19] = source[16], so these must be equal; logging both keyed by batch id settles it.
      {
        static std::atomic<std::uint32_t> pair_logged{0};
        if (pair_logged.fetch_add(1, std::memory_order_relaxed) < 24) {
          REXLOG_INFO("native ui: batch id={} alpha_append=0x{:02X} alpha_packet=0x{:02X} transparent={}", batch.id,
                      batch.alpha_at_append, first_packet_alpha, fully_transparent);
          REXLOG_INFO("native ui: batch id={} alpha_test={} ref={:.3f} blend={} cw={:#04x} abi={}", batch.id,
                      packet.alpha_test, packet.alpha_reference, packet.blend, packet.color_write_mask,
                      std::uint32_t(packet.abi));
        }
      }
      // A text batch exists in this frame even if the skip below removes it. Recording that separately is what lets the capture
      // gate select a frame with text instead of a frame whose only survivor is a panel.
      if (false && fully_transparent) {
        if (text_alpha) g_text_drop_transparent.fetch_add(1, std::memory_order_relaxed);
        ++skipped_transparent;
        static std::atomic<std::uint32_t> skip_logged{0};
        if (skip_logged.fetch_add(1, std::memory_order_relaxed) < 16) {
          // The skip tests vertices[19]. If a batch the draw-time classifier called text lands here, the byte being read is not
          // the alpha, so log the whole colour word of every vertex that decided it.
          std::uint32_t colours[4] = {};
          std::size_t n = 0;
          for (std::size_t v = 0; v + 27 < packet.vertices.size() && n < 4; v += 28, ++n) {
            std::memcpy(&colours[n], packet.vertices.data() + v + 16, sizeof(std::uint32_t));
          }
          REXLOG_INFO("native ui: skip id={} alpha_append=0x{:02X} words={:08X},{:08X},{:08X},{:08X} src_words_present={}",
                      batch.id, batch.alpha_at_append, colours[0], colours[1], colours[2], colours[3],
                      batch.vertices.size() >= 20);
        }
        continue;
      }
      const bool panel_uvs = u0 <= 0.001f && v0 <= 0.001f && u1 >= 0.999f && v1 >= 0.999f;
      // Text is several glyph cells, not one sub-rectangle. A single full-screen quad with a small UV window is a fade or a
      // backdrop (measured: x -292..1332, opaque, alpha ~0xF0, UV (0,0)-(0.071,0.037)) - classifying that as text is what captured
      // transition frames instead of a settled menu. So require at least two quads and at least three distinct UV cells.
      distinct_uv_cells = 0;
      {
        float prev_u = -999.f, prev_v = -999.f;
        for (std::size_t v = 0; v + 27 < packet.vertices.size(); v += 28) {
          float u = 0.f, w = 0.f;
          std::memcpy(&u, packet.vertices.data() + v + 20, sizeof(u));
          std::memcpy(&w, packet.vertices.data() + v + 24, sizeof(w));
          if (std::fabs(u - prev_u) > 0.0005f || std::fabs(w - prev_v) > 0.0005f) { ++distinct_uv_cells; prev_u = u; prev_v = w; }
        }
      }
      const bool multi_glyph = (packet.vertices.size() / 28u) >= 8u && distinct_uv_cells >= 3u;
      text_like = alpha >= 0xC0u && !panel_uvs && multi_glyph;
      // Gate on what is actually emitted: set the flag only after the skip checks above have passed, so a frame marked as
      // containing text is a frame that draws it.
      if (text_like) g_frame_has_text.store(true, std::memory_order_relaxed);
      static std::atomic<std::uint32_t> logged{0}, logged_text{0};
      const bool should_log = text_like ? logged_text.fetch_add(1, std::memory_order_relaxed) < 24
                                        : logged.fetch_add(1, std::memory_order_relaxed) < 4;
      if (should_log) {
        THPS_HOT_LOG("native ui: batch sheet={}x{} colour={:08X} -> rgba({:.2f},{:.2f},{:.2f},{:.2f}) uv=({:.3f},{:.3f})-({:.3f},{:.3f}) {}",
                    packet.textures.empty() ? 0 : packet.textures.front().width,
                    packet.textures.empty() ? 0 : packet.textures.front().height, colour_dword, rx, gx, bx, ax, u0, v0, u1,
                    v1, text_like ? "TEXT" : "panel");
      }
    }
    // QUADLIST -> triangles.
    packet.indices.clear();
    for (std::uint32_t q = 0; q + 3 < batch.count; q += 4) {
      packet.indices.insert(packet.indices.end(),
                            {std::uint16_t(q), std::uint16_t(q + 1), std::uint16_t(q + 2),
                             std::uint16_t(q), std::uint16_t(q + 2), std::uint16_t(q + 3)});
    }
    if (packet.indices.empty()) continue;
    // Skip a batch whose quad lands outside the clip volume. Commit 8d8ed1e7 rasterised magenta precisely because the on-screen
    // filter selected a batch inside `[-1, 1]`; drawing every batch unfiltered leaves the frame dominated by strings positioned
    // off-screen (other screens, scrolled text), which draw nothing at all. The filter belongs per batch, not per frame.
    {
      const float scale_x = reinterpret_cast<const float&>(packet.vertex_constants[154][2]);
      const float scale_y = reinterpret_cast<const float&>(packet.vertex_constants[154][3]);
      const float offset_x = reinterpret_cast<const float&>(packet.vertex_constants[255][0]);
      (void)offset_x;   // measured 0.0; the NDC offset is the -1 in the mapping below, not this constant
      const float sign_y = reinterpret_cast<const float&>(packet.vertex_constants[255][1]);
      // Overlap, not containment. A quad larger than the viewport is perfectly visible, but every one of its corners lies outside
      // [-1,1] - the text batch measured raw x -292..1332 (ndc -1.457..1.082) failed a per-vertex test while covering the screen.
      bool on_screen = false;
      {
        float nx0 = 1e9f, nx1 = -1e9f, ny0 = 1e9f, ny1 = -1e9f;
        for (std::size_t vertex = 0; vertex < packet.vertices.size() / 28u; ++vertex) {
          const auto* v = packet.vertices.data() + vertex * 28u;
          float px = 0.f, py = 0.f;
          std::memcpy(&px, v + 0, sizeof(px));
          std::memcpy(&py, v + 4, sizeof(py));
          const float x = px * scale_x - 1.f;
          const float y = (py * scale_y - 1.f) * sign_y;
          nx0 = std::min(nx0, x); nx1 = std::max(nx1, x);
          ny0 = std::min(ny0, y); ny1 = std::max(ny1, y);
        }
        on_screen = nx1 >= -1.f && nx0 <= 1.f && ny1 >= -1.f && ny0 <= 1.f;
        g_last_bounds[0] = nx0; g_last_bounds[1] = nx1; g_last_bounds[2] = ny0; g_last_bounds[3] = ny1;
      }
      // A backdrop covers the whole viewport and samples one cell: the fades and dark panels that legitimately sit under the
      // text. Skipping them for one capture separates "the panel is drawn over the text" from "the text itself draws black".
      const bool backdrop = g_last_bounds[0] <= -1.f && g_last_bounds[1] >= 1.f && g_last_bounds[2] <= -1.f &&
                            g_last_bounds[3] >= 1.f && distinct_uv_cells <= 1u;
      if (backdrop && REXCVAR_GET(native_ui_skip_backdrop)) {
        ++skipped_backdrop;
        continue;
      }
      if (!on_screen) {
        ++skipped_offscreen;
        if (text_alpha) {
          if (g_text_drop_offscreen.fetch_add(1, std::memory_order_relaxed) < 3) {
            // Raw guest positions and the NDC they map to, for a text batch the clip filter rejects. Real menu text is on
            // screen, so if this says otherwise either the transform is wrong for text or the batch is genuinely elsewhere.
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, nx0 = 1e9f, nx1 = -1e9f, ny0 = 1e9f, ny1 = -1e9f;
            for (std::size_t vertex = 0; vertex < packet.vertices.size() / 28u; ++vertex) {
              const auto* v = packet.vertices.data() + vertex * 28u;
              float px = 0.f, py = 0.f;
              std::memcpy(&px, v + 0, sizeof(px));
              std::memcpy(&py, v + 4, sizeof(py));
              const float x = px * scale_x - 1.f;
              const float y = (py * scale_y - 1.f) * sign_y;
              x0 = std::min(x0, px); x1 = std::max(x1, px);
              y0 = std::min(y0, py); y1 = std::max(y1, py);
              nx0 = std::min(nx0, x); nx1 = std::max(nx1, x);
              ny0 = std::min(ny0, y); ny1 = std::max(ny1, y);
            }
            REXLOG_INFO("native ui: text batch id={} offscreen raw x {:.2f}..{:.2f} y {:.2f}..{:.2f} -> ndc x {:.3f}..{:.3f} "
                        "y {:.3f}..{:.3f} | c154.z={:.6f} c154.w={:.6f} c255.x={:.6f} c255.y={:.6f}",
                        batch.id, x0, x1, y0, y1, nx0, nx1, ny0, ny1, scale_x, scale_y, offset_x, sign_y);
          }
        }
        continue;
      }
    }
    {
      // Emitted list in draw order, with each vertex's raw position beside its raw UV.
      //
      // This sits after the clip filter, so `g_last_bounds` belongs to *this* batch; the earlier placement logged the previous
      // batch's bounds. Positions and UVs together decide whether the guest positions are corner-origin (0..1280) or centred
      // (-1..1 or -640..640), which is the question the filter-versus-shader mapping turns on.
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 24) {
        char verts[512];
        int written = 0;
        for (std::size_t v = 0; v + 27 < packet.vertices.size() && v < 4 * 28; v += 28) {
          float px = 0.f, py = 0.f, u = 0.f, w = 0.f;
          std::memcpy(&px, packet.vertices.data() + v + 0, sizeof(px));
          std::memcpy(&py, packet.vertices.data() + v + 4, sizeof(py));
          std::memcpy(&u, packet.vertices.data() + v + 20, sizeof(u));
          std::memcpy(&w, packet.vertices.data() + v + 24, sizeof(w));
          written += std::snprintf(verts + written, sizeof(verts) - written, " [%.2f,%.2f uv %.4f,%.4f]", px, py, u, w);
          if (written >= static_cast<int>(sizeof(verts)) - 48) break;
        }
        REXLOG_INFO("native ui: emit #{} id={} verts={} alpha=0x{:02X} ndc x {:.2f}..{:.2f} y {:.2f}..{:.2f} c154.z={:.6f} "
                    "c154.w={:.6f} c255.x={:.6f} c255.y={:.6f}{}",
                    emitted, batch.id, packet.vertices.size() / 28u, batch.alpha_at_append, g_last_bounds[0],
                    g_last_bounds[1], g_last_bounds[2], g_last_bounds[3],
                    reinterpret_cast<const float&>(packet.vertex_constants[154][2]),
                    reinterpret_cast<const float&>(packet.vertex_constants[154][3]),
                    reinterpret_cast<const float&>(packet.vertex_constants[255][0]),
                    reinterpret_cast<const float&>(packet.vertex_constants[255][1]), verts);
      }
    }
    ++emitted;
    // Counted after every skip, so `text` in the per-frame line means "text batches that really go to the pass". Counting it
    // before the offscreen filter made the histogram report frames with text that then emitted nothing.
    // The gate must count what the classifier calls text, not what merely has an opaque vertex colour: every backdrop quad is
    // opaque, so counting `text_alpha` made "three text batches" mean "three full-screen quads".
    if (text_like) g_frame_text_emitted.fetch_add(1, std::memory_order_relaxed);
    if (text_like) g_frame_multiglyph_ids.Add(batch.id);
    g_frame_emitted_ids.Add(batch.id);
    {
      // Dump the exact packet once, so it can be diffed against a run whose frame was visibly correct.
      static std::atomic<std::uint32_t> dumped{0};
      const std::string directory = REXCVAR_GET(native_mark_capture_dir);
      if (!directory.empty() && dumped.fetch_add(1, std::memory_order_relaxed) == 0) {
        if (std::FILE* file = std::fopen((directory + "/ui_packet.txt").c_str(), "w"); file != nullptr) {
          std::fprintf(file, "abi=%u stride=%u %ux%u samples=%u\n", std::uint32_t(packet.abi), packet.stride,
                       packet.width, packet.height, packet.samples);
          std::fprintf(file, "vertices=%zu indices=%zu textures=%zu constants=%zu\n", packet.vertices.size(),
                       packet.indices.size(), packet.textures.size(), packet.vertex_constants.size());
          std::fprintf(file, "c154=%08X %08X %08X %08X\n", packet.vertex_constants[154][0],
                       packet.vertex_constants[154][1], packet.vertex_constants[154][2],
                       packet.vertex_constants[154][3]);
          std::fprintf(file, "c255=%08X %08X %08X %08X\n", packet.vertex_constants[255][0],
                       packet.vertex_constants[255][1], packet.vertex_constants[255][2],
                       packet.vertex_constants[255][3]);
          std::fprintf(file, "ndc_scale=%.6f %.6f %.6f %.6f ndc_offset=%.6f %.6f %.6f %.6f\n",
                       packet.ndc_scale[0], packet.ndc_scale[1], packet.ndc_scale[2], packet.ndc_scale[3],
                       packet.ndc_offset[0], packet.ndc_offset[1], packet.ndc_offset[2], packet.ndc_offset[3]);
          if (!packet.textures.empty()) {
            const auto& texture = packet.textures.front();
            std::fprintf(file, "texture %ux%u row_bytes=%u format=%u bytes=%zu\n", texture.width, texture.height,
                         texture.row_bytes, std::uint32_t(texture.format), texture.bytes().size());
          }
          std::fprintf(file, "indices:");
          for (auto index : packet.indices) std::fprintf(file, " %u", index);
          std::fprintf(file, "\nvertices:\n");
          for (std::size_t i = 0; i + 27 < packet.vertices.size(); i += 28) {
            std::fprintf(file, " ");
            for (int b = 0; b < 28; ++b) std::fprintf(file, "%02X", packet.vertices[i + b]);
            std::fprintf(file, "\n");
          }
          std::fclose(file);
        }
      }
    }
    if (REXCVAR_GET(native_ui_one_batch) && emitted >= 1) break;
    // A 36-byte batch is the dual-texture pair: `oC0.rgb = 2 * tex1(uv1).rgb * colour.rgb + c255.x`, `oC0.a = 2 * tex0(uv0).a * colour.a + c255.x`
    // (shader_C58F737150D97311). The special meter's fill is one: its stage-0 sheet is an alpha mask with black colour, so drawn with the
    // single-texture pair it came out black where the console draws it orange. Its vertices get their second UV back (stride 36), and the
    // stage-1 sheet is the second texture. A stage-1 sheet that does not upload leaves the batch as it was.
    if (!batch.uv1.empty() && batch.uv1.size() == std::size_t(batch.count) * 8u && !dual_vertex_shader.empty() &&
        !dual_pixel_shader.empty()) {
      thps::native_renderer::TexturePacket colour_sheet;
      if (BuildUiAtlas(memory, batch.texture1, &colour_sheet)) {
        std::vector<std::uint8_t> vertices(std::size_t(batch.count) * 36u);
        for (std::size_t v = 0; v < batch.count; ++v) {
          std::memcpy(vertices.data() + v * 36u, packet.vertices.data() + v * 28u, 28u);
          std::memcpy(vertices.data() + v * 36u + 28u, batch.uv1.data() + v * 8u, 8u);
        }
        packet.vertices = std::move(vertices);
        packet.stride = 36;
        packet.abi = thps::native_renderer::DrawPacket::Abi::ui_dual_fixture_v1;
        UseBringupShader(packet.vertex_shader, "ui_dual.vert.spv", dual_vertex_shader);
        UseBringupShader(packet.pixel_shader, "ui_dual.frag.spv", dual_pixel_shader);
        packet.textures.push_back(std::move(colour_sheet));
        // Pixel c255.x is the dp2add addend; the title's value is not captured here and is taken as zero, as the audited fixture does.
        packet.pixel_constants.assign(256, std::array<std::uint32_t, 4>{0, 0, 0, 0});
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 4)
          REXLOG_INFO("native ui: dual-texture batch id={} (stage 0 {:08X}, stage 1 {:08X}, {} vertices)", batch.id, batch.texture,
                      batch.texture1, batch.count);
      } else {
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 4)
          REXLOG_INFO("native ui: dual-texture batch id={} drawn single: stage-1 sheet {:08X} not uploaded", batch.id, batch.texture1);
      }
    }
    packet.ui_position = std::int32_t(&batch - batches.data());   // the batch it came from: where a UI-walk scene packet goes
    packets.push_back(std::move(packet));
  }
  {
    // Per frame: how many batches arrived, how many were skipped for an unuploadable sheet, how many packets were emitted.
    // If a frame emits nothing while batches arrived, the frame is empty for the skip reason alone and the geometry was
    // never the question.
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 12) {
      // Run-wide histogram of "how many emitted text batches does a frame have": 0, 1-5, 6+. This answers whether frames with
    // emitted text exist at all, which is the question a per-frame capture decision depends on.
    const std::uint32_t text_emitted = g_frame_text_emitted.load(std::memory_order_relaxed);
    if (text_emitted == 0) g_frames_0.fetch_add(1, std::memory_order_relaxed);
    else if (text_emitted <= 5) g_frames_1_5.fetch_add(1, std::memory_order_relaxed);
    else g_frames_6p.fetch_add(1, std::memory_order_relaxed);
    const std::uint32_t frame_index = g_frames_total.fetch_add(1, std::memory_order_relaxed) + 1;
    if (frame_index % 2000 == 0) {
      REXLOG_INFO("native ui: text histogram frames={} text0={} text1_5={} text6p={} | text drops short={} sheet={} "
                  "offscreen={} transparent={}",
                  frame_index, g_frames_0.load(), g_frames_1_5.load(), g_frames_6p.load(),
                  g_text_drop_short.load(), g_text_drop_sheet.load(), g_text_drop_offscreen.load(),
                  g_text_drop_transparent.load());
    }
    REXLOG_INFO("native ui: frame batches={} skipped_sheet={} short={} offscreen={} transparent={} backdrop={} emitted={} text={}",
                  batches.size(), skipped_sheet, skipped_short, skipped_offscreen, skipped_transparent, skipped_backdrop,
                  emitted, text_emitted);
    {
      // The gate's lists next to what was emitted. Anything in the alpha list but not the emitted list was dropped after being
      // counted; anything in the emitted list but not the multi-glyph list is a batch the gate should not have counted as text.
      static std::atomic<std::uint32_t> id_logged{0};
      if (g_frame_alpha_ids.count >= 3 && id_logged.fetch_add(1, std::memory_order_relaxed) < 6) {
        char alpha_ids[256], mg_ids[256], emit_ids[256];
        int a = 0, m = 0, e = 0;
        for (int i = 0; i < g_frame_alpha_ids.count && a < 240; ++i)
          a += std::snprintf(alpha_ids + a, sizeof(alpha_ids) - a, " %u", g_frame_alpha_ids.ids[i]);
        for (int i = 0; i < g_frame_multiglyph_ids.count && m < 240; ++i)
          m += std::snprintf(mg_ids + m, sizeof(mg_ids) - m, " %u", g_frame_multiglyph_ids.ids[i]);
        for (int i = 0; i < g_frame_emitted_ids.count && e < 240; ++i)
          e += std::snprintf(emit_ids + e, sizeof(emit_ids) - e, " %u", g_frame_emitted_ids.ids[i]);
        REXLOG_INFO("native ui: ids alpha-only:{} | multi-glyph:{} | emitted:{}", alpha_ids, mg_ids, emit_ids);
      }
    }
    }
  }
  return packets;
}

static std::atomic<std::uint32_t> g_capture_count{0};
static std::atomic<std::uint32_t> g_inset_dumps{0};   // inset frame dumps written this run (native_capture_inset_frames)
// Marks the input script fired that no frame has been written for yet (RequestMarkCapture): labels queued by the input thread, popped by whichever thread composes.
static std::mutex g_mark_mutex;
static std::vector<std::string> g_mark_requests;
static std::atomic<bool> g_mark_pending{false};
// Where a mark's frame is written: the run's own mark directory, else the presenter's capture directory. Empty: no capture, and no readback cost.
static std::string MarkDirectory() {
  std::string dir = REXCVAR_QUERY(std::string, mark_screenshot_dir);
  if (dir.empty()) dir = REXCVAR_GET(native_mark_capture_dir);
  // A capture is often the first thing a run writes into the directory (a run started without `mkdir marks`). Creating it here means a dump
  // that was asked for is written, rather than a warning that the file could not be created.
  if (!dir.empty()) {
    std::error_code error;
    std::filesystem::create_directories(dir, error);
  }
  return dir;
}
static std::string PopMarkRequest() {
  if (!g_mark_pending.load(std::memory_order_acquire)) return {};
  std::lock_guard lock(g_mark_mutex);
  if (g_mark_requests.empty()) {
    g_mark_pending.store(false, std::memory_order_release);
    return {};
  }
  std::string label = std::move(g_mark_requests.front());
  g_mark_requests.erase(g_mark_requests.begin());
  g_mark_pending.store(!g_mark_requests.empty(), std::memory_order_release);
  return label;
}
// The title's UI as last drawn, kept while fresh (native_ui_retain_presents). Composed over the clear on every present.
static std::vector<thps::native_renderer::DrawPacket> g_ui_retained;
static std::uint64_t g_ui_retained_present = 0;
// native_late_retained_ui_order: the retained list the late scene draws were last placed over, and the first late draw's position in it.
static std::uint64_t g_late_placed_list = UINT64_MAX;
static std::int32_t g_late_placed_first = -1;
// The execution ledger keeps a record of every submission until `RenderSession::retire_frame` clears it, and refuses a submission
// once it holds 4098 (`ExecutionLedger::prepare`). A present per frame reached that in about 70 seconds. The presenter retires the
// record every kRetireEverySubmissions submissions, after the present has shown it, and submits again before the next present.
constexpr std::uint32_t kRetireEverySubmissions = 1024;
static std::uint32_t g_submissions_since_retire = 0;
static bool g_force_submit = false;

// The scene path. RT0's draws of this frame are rendered first, into a target of the frame's size: each scene draw keeps its own
// viewport (RT0 is 1040x584, the top-left of the frame), so nothing is resampled. The UI then continues onto that same colour target.
// One target carries both, so the UI and the scene need no copy. A refused scene falls back to the UI-only composition.
// The chain composition (native_scene_path). The scene is drawn at RT0's own size and samples, the title's postfx chain runs over it
// in the title's order (the graph is compiled as the bridge compiles it), and the UI draws over the chain's output. That output stays
// retained until the next chain, so a present with no new scene composes the UI over it rather than the bare scene (which would flicker).
struct ChainOutput {
  bool valid = false;
  thps::native_renderer::DrawPacket copy;   // the postfx copy that starts a UI pass over the output (its draw id is set per pass)
  std::uint64_t key = 0;                    // the retained key of the output (the last chain op's draw id)
  thps::native_renderer::DrawPacket identity_packet;   // carries the RT0 identity the UI packets share
};
ChainOutput g_chain_output;
std::vector<uint32_t> g_copy_spirv;

// The copy that starts a UI pass: the chain's last op's geometry (a full-target rect list), sampling the chain's output and writing it.
thps::native_renderer::DrawPacket MakeChainCopy(const thps::native_renderer::DrawPacket& last, std::uint64_t frame_id) {
  using thps::native_renderer::DrawPacket;
  using thps::native_renderer::TexturePacket;
  DrawPacket copy = last;
  copy.postfx_source_draws.reset();
  copy.exposure_history.reset();
  copy.postfx_graph.reset();
  copy.frame_id = frame_id;
  copy.resource_generation = 1;
  copy.samples = 1;
  if (g_copy_spirv.empty()) g_copy_spirv = LoadBringupShader("postfx_copy.frag.spv");
  copy.pixel_shader.spirv = g_copy_spirv;
  copy.pixel_shader.source_hash = 0;
  copy.pixel_shader.source_words.clear();
  copy.pixel_shader.specialization.clear();
  copy.pixel_constants.clear();
  copy.vertex_constants.clear();
  copy.blend = false;
  copy.alpha_test = false;
  copy.depth_test = false;
  copy.depth_write = false;
  copy.color_write_mask = 15;
  copy.initial_clear = DrawPacket::AttachmentClear{};
  copy.initial_color.clear();
  copy.initial_depth.clear();
  copy.native_texture_mask = 1;
  copy.textures.clear();
  copy.textures.emplace_back();
  auto& source = copy.textures.back();
  source.width = last.width;
  source.height = last.height;
  source.row_bytes = last.width * 4u;
  source.format = TexturePacket::Format::rgba8;
  source.dimension = TexturePacket::Dimension::image_2d;
  source.shared_rgba.reset();
  source.rgba.clear();
  return copy;
}

// The packet's viewport and scissor cover the whole output. A UI packet carries the frame's own (1280x720) rectangle, which is outside
// the output's 1040x584 target and makes the pass invalid.
void FitToOutput(thps::native_renderer::DrawPacket& packet, const thps::native_renderer::DrawPacket& output) {
  packet.viewport = {0.f, 0.f, float(output.width), float(output.height), 0.f, 1.f};
  packet.scissor = {0, 0, int32_t(output.width), int32_t(output.height)};
}

// A UI pass over the chain's output: the copy first (it writes the target from the output), then the UI draws at the output's size.
// A pass with no UI still needs a second packet (the pass is a copy and later draws), so it repeats the copy.
thps::native_renderer::Image ComposeUiOverChain(thps::native_renderer::RenderSession& session,
                                                const std::vector<thps::native_renderer::DrawPacket>& pass,
                                                std::uint64_t frame_id, bool readback) {
  using thps::native_renderer::DrawPacket;
  const DrawPacket& output = g_chain_output.copy;
  const std::uint64_t base = thps::native_scene_draw::ReserveChainOrder(pass.size() + 2);
  std::vector<DrawPacket> composed;
  composed.reserve(pass.size() + 1);
  DrawPacket copy = output;
  copy.draw_id = base;
  FitToOutput(copy, output);
  composed.push_back(std::move(copy));
  std::uint64_t next = base + 1;
  if (pass.size() <= 1) {
    DrawPacket again = output;
    again.draw_id = next++;
    FitToOutput(again, output);
    composed.push_back(std::move(again));
  }
  for (std::size_t i = 1; i < pass.size(); ++i) {
    DrawPacket packet = pass[i];
    packet.width = output.width;
    packet.height = output.height;
    packet.samples = 1;
    FitToOutput(packet, output);
    packet.frame_id = frame_id;
    packet.resource_generation = 1;
    packet.attachment_target = g_chain_output.identity_packet.attachment_target;
    packet.initial_clear.reset();
    packet.initial_color.clear();
    packet.initial_depth.clear();
    packet.initial_clear_order = 0;
    packet.draw_id = next++;
    composed.push_back(std::move(packet));
  }
  return session.render_pass_from_postfx(std::span(composed.data(), composed.size()), g_chain_output.key, readback);
}

// A present with the chain's output retained and no new scene: the UI over that output. Nothing when no output is retained.
std::optional<thps::native_renderer::Image> ComposeChainUiOnly(thps::native_renderer::RenderSession& session,
                                                              const std::vector<thps::native_renderer::DrawPacket>& pass,
                                                              bool readback, std::uint64_t frame_id) {
  if (!g_chain_output.valid) return std::nullopt;
  try {
    return ComposeUiOverChain(session, pass, frame_id, readback);
  } catch (const std::exception& error) {
    static std::atomic<std::uint32_t> refused{0};
    if (refused.fetch_add(1, std::memory_order_relaxed) < 8)
      REXLOG_WARN("native chain: UI over the retained output refused: {}", error.what());
    return std::nullopt;
  }
}

// The chain of a present with a new scene: the scene pass (retained under its last draw plus one, the bridge's convention for the
// chain's external sources), the compiled chain, then the UI. Returns nothing when the chain cannot be composed, and the caller keeps
// the scene composition it always had.
std::optional<thps::native_renderer::Image> ComposeChainFrame(thps::native_renderer::RenderSession& session,
                                                              const thps::native_scene_draw::SceneFrame& scene,
                                                              const std::vector<thps::native_renderer::DrawPacket>& chain_ops,
                                                              const std::vector<thps::native_renderer::DrawPacket>& pass,
                                                              const thps::native_renderer::DrawPacket& frame_template, bool readback,
                                                              std::uint64_t frame_id) {
  using thps::native_renderer::DrawPacket;
  using thps::native_renderer::Image;
  if (scene.empty() || !scene.front().attachment_target || chain_ops.empty()) return std::nullopt;
  const auto identity = scene.front().attachment_target;
  try {
    // The previous chain's targets are released before this one builds its own (the output it had is no longer needed).
    g_chain_output.valid = false;
    session.retire_frame();
    std::vector<DrawPacket> scene_pass;
    scene_pass.reserve(scene.size() + 1);
    DrawPacket clear = frame_template;
    clear.width = scene.front().width;
    clear.height = scene.front().height;
    clear.samples = scene.front().samples;
    FitToOutput(clear, scene.front());
    clear.frame_id = frame_id;
    clear.resource_generation = 1;
    clear.attachment_target = identity;
    clear.draw_id = 1;
    if (clear.initial_clear) clear.initial_clear->color[3] = 255;   // the window's frame is opaque
    scene_pass.push_back(std::move(clear));
    for (const auto& source : scene) {
      if (!source.attachment_target || !(*source.attachment_target == *identity)) continue;
      DrawPacket packet = source;
      thps::native_scene_draw::UndoConvertStretch(packet);   // drawn at the scene's own size here (native_convert_stretch)
      packet.frame_id = frame_id;
      packet.resource_generation = 1;
      packet.initial_clear.reset();
      packet.initial_color.clear();
      packet.initial_depth.clear();
      packet.initial_clear_order = 0;
      scene_pass.push_back(std::move(packet));
    }
    const std::uint64_t scene_key = scene_pass.back().draw_id + 1;
    session.render_pass_for_postfx(std::span(scene_pass.data(), scene_pass.size()), scene_key, false);
    std::vector<DrawPacket> chain = chain_ops;
    for (auto& packet : chain) {
      packet.frame_id = frame_id;
      packet.resource_generation = 1;
    }
    const auto nodes = thps::native_renderer::compile_title_postfx_graph(chain, scene_pass.back(), true);
    const bool has_ui = pass.size() > 1;
    Image image;
    for (std::size_t i = 0; i < chain.size(); ++i) {
      const bool last = i + 1 == chain.size();
      const bool rb = readback && !has_ui && last;
      if (chain[i].exposure_history) {
        image = session.render_exposure_stage(chain[i], nodes[i].sources[0], rb).image;
      } else {
        image = session.render_postfx_node(chain[i], nodes[i].sources, nodes[i].target_load, rb, nodes[i].target_overlays);
      }
    }
    const DrawPacket& output = chain.back();
    g_chain_output.copy = MakeChainCopy(output, frame_id);
    g_chain_output.key = output.draw_id;
    g_chain_output.identity_packet = output;
    g_chain_output.identity_packet.attachment_target = identity;
    g_chain_output.valid = true;
    if (!has_ui) return image;
    return ComposeUiOverChain(session, pass, frame_id, readback);
  } catch (const std::exception& error) {
    g_chain_output.valid = false;
    static std::atomic<std::uint32_t> refused{0};
    if (refused.fetch_add(1, std::memory_order_relaxed) < 8)
      REXLOG_WARN("native chain: frame refused, presenting the scene composition: {}", error.what());
    return std::nullopt;
  }
}

// A packet of a depth-only pass. The renderer keeps each such pass's depth image as a shadow cascade for the main pass to sample.
bool IsDepthScenePacket(const thps::native_renderer::DrawPacket& packet) { return thps::native_renderer::is_shadow_depth_packet(packet); }

// Measurement (native_scene_structure_trace): the shape of a composed scene frame, logged when its coarse state changes (the shadow
// groups and their first packet's kind, the cascades the session holds, whether any draw was skipped for lack of both). The title's
// ground samples both cascades, so the line that precedes a frame with no ground is the one that says what the cascades were.
REXCVAR_DEFINE_BOOL(native_scene_structure_trace, false, "Native",
                    "Log the structure of a composed scene frame (shadow groups, cascades, skipped draws) when it changes.");
const char* SceneAbiName(thps::native_renderer::DrawPacket::Abi abi) {
  using Abi = thps::native_renderer::DrawPacket::Abi;
  switch (abi) {
    case Abi::scene_depth_v1: return "depth1";
    case Abi::scene_depth_textured_v1: return "depth_tex1";
    case Abi::scene_depth_textured_v2: return "depth_tex2";
    case Abi::scene_material_v1: return "material";
    case Abi::scene_color_v1: return "color";
    case Abi::scene_textured_v1: return "textured";
    case Abi::scene_fog_v1: return "fog";
    case Abi::scene_atmosphere_v1: return "atmosphere";
    default: return "other";
  }
}
// The packets [offset, offset + count) of a pass list, as the session takes them.
thps::native_renderer::PacketRefs Refs(const std::vector<thps::native_renderer::DrawPacket*>& list, std::size_t offset, std::size_t count) {
  return thps::native_renderer::PacketRefs(std::span<thps::native_renderer::DrawPacket* const>(list.data() + offset, count));
}
void TraceSceneStructure(thps::native_renderer::RenderSession& session,
                         const std::vector<std::vector<thps::native_renderer::DrawPacket*>>& groups, std::size_t main_draws,
                         std::uint64_t skipped_before) {
  if (!REXCVAR_GET(native_scene_structure_trace)) return;
  static std::string last_state;
  static std::atomic<std::uint32_t> lines{0};
  const std::uint64_t skipped = session.performance().draws_skipped_shadow - skipped_before;
  std::string state = "groups=" + std::to_string(groups.size());
  std::string detail;
  for (const auto& group : groups) {
    state += std::string(" first=") + SceneAbiName(group.front()->abi);
    std::uint32_t kinds[4] = {0, 0, 0, 0};
    for (const auto* entry : group) {
      const auto& packet = *entry;
      using Abi = thps::native_renderer::DrawPacket::Abi;
      if (packet.abi == Abi::scene_depth_v1) ++kinds[0];
      else if (packet.abi == Abi::scene_depth_textured_v1) ++kinds[1];
      else if (packet.abi == Abi::scene_depth_textured_v2) ++kinds[2];
      else ++kinds[3];
    }
    detail += "[" + std::to_string(group.front()->width) + "x" + std::to_string(group.front()->height) + " n=" + std::to_string(group.size()) +
              " depth1=" + std::to_string(kinds[0]) + " tex1=" + std::to_string(kinds[1]) + " tex2=" + std::to_string(kinds[2]) +
              " wide=" + std::to_string(kinds[3]) + "] ";
  }
  state += " cascades=";
  for (const auto& size : session.shadow_cascade_sizes()) state += std::to_string(size[0]) + "x" + std::to_string(size[1]) + ",";
  state += skipped != 0 ? " SKIPPING" : " ok";
  if (state == last_state) return;
  last_state = state;
  if (lines.fetch_add(1, std::memory_order_relaxed) >= 400) return;
  std::string pairs;
  for (const auto& skip : session.last_pass_skipped_shadow_draws()) {
    char text[96];
    std::snprintf(text, sizeof text, "%016llX/%016llX tex=%u x%u; ", static_cast<unsigned long long>(skip.vertex),
                  static_cast<unsigned long long>(skip.pixel), skip.textures, skip.count);
    pairs += text;
  }
  REXLOG_INFO("native scene structure: present={} {} | {}| main_draws={} skipped={} {}", g_presents, state, detail, main_draws, skipped, pairs);
}

// Measurement (native_scene_pair_trace): the main pass's draws by shader pair, with the state the first draw of each carries, its pixel
// constants and, per texture, the size, format and how much of it is content. A region that draws black or as noise is one of these pairs;
// the table says which, and whether the bytes it samples are an image at all. native_scene_dump_textures writes the encoded bytes once per
// pair and slot (the run directory is the working directory) so they can be decoded and looked at.
REXCVAR_DEFINE_UINT32(native_scene_pair_trace, 0, "Native",
                      "Every Nth composed scene frame, log the main pass's draws by shader pair (draws, indices, state, textures). 0 is off.");
REXCVAR_DEFINE_BOOL(native_scene_dump_textures, false, "Native",
                    "With native_scene_pair_trace: write each traced pair's texture bytes beside run.log, once per pair and slot.");
const char* SceneTextureFormatName(thps::native_renderer::TexturePacket::Format format) {
  using Format = thps::native_renderer::TexturePacket::Format;
  switch (format) {
    case Format::rgba8: return "rgba8";
    case Format::bc1_rgba: return "bc1";
    case Format::bc3_rgba: return "bc3";
    case Format::bc5_unorm: return "bc5";
    case Format::d24fs8_bits: return "d24s8";
    case Format::r32_float: return "r32f";
  }
  return "?";
}
void TraceScenePairs(const std::vector<thps::native_renderer::DrawPacket*>& pass, std::size_t begin, std::size_t end) {
  const std::uint32_t every = REXCVAR_GET(native_scene_pair_trace);
  if (every == 0) return;
  static std::uint64_t composed = 0;
  if (composed++ % every != 0) return;
  struct Row {
    std::uint64_t vertex = 0, pixel = 0, draws = 0, indices = 0;
    std::size_t first = 0;
  };
  std::map<std::pair<std::uint64_t, std::uint64_t>, Row> rows;
  for (std::size_t i = begin; i < end && i < pass.size(); ++i) {
    const auto& packet = *pass[i];
    auto& row = rows[{packet.vertex_shader.source_hash, packet.pixel_shader.source_hash}];
    if (row.draws == 0) {
      row.vertex = packet.vertex_shader.source_hash;
      row.pixel = packet.pixel_shader.source_hash;
      row.first = i;
    }
    ++row.draws;
    row.indices += packet.indices_size();
  }
  std::vector<Row> sorted;
  for (const auto& entry : rows) sorted.push_back(entry.second);
  std::sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) { return a.indices > b.indices; });
  REXLOG_INFO("native scene pairs: present={} pairs={} draws={}", g_presents, sorted.size(), end > begin ? end - begin : 0);
  static std::set<std::string> dumped;
  for (std::size_t r = 0; r < sorted.size() && r < 28; ++r) {
    const Row& row = sorted[r];
    const auto& p = *pass[row.first];
    REXLOG_INFO("native scene pair: #{} vs={:016X} ps={:016X} abi={} stride={} draws={} indices={} textures={} blend={} dtest={} dwrite={} "
                "dcmp={} stencil_eq={} cwm={} bias={:.3g}/{:.3g} pc={}",
                r, row.vertex, row.pixel, SceneAbiName(p.abi), p.stride, row.draws, row.indices, p.textures.size(), p.blend ? 1 : 0,
                p.depth_test ? 1 : 0, p.depth_write ? 1 : 0, std::uint32_t(p.depth_compare), p.stencil_equal ? int(*p.stencil_equal) : -1,
                p.color_write_mask, p.depth_bias_constant_factor, p.depth_bias_slope_factor, p.pixel_constants.size());
    for (std::size_t c = 0; c < p.pixel_constants.size() && c < 6; ++c) {
      float v[4];
      std::memcpy(v, p.pixel_constants[c].data(), sizeof v);
      REXLOG_INFO("  pc{} = ({:.4g}, {:.4g}, {:.4g}, {:.4g})", c, v[0], v[1], v[2], v[3]);
    }
    for (std::size_t t = 0; t < p.textures.size(); ++t) {
      const auto& texture = p.textures[t];
      const auto bytes = texture.bytes();
      const std::size_t sample = std::min<std::size_t>(bytes.size(), 65536);
      std::uint64_t nonzero = 0, hash = 1469598103934665603ull;
      for (std::size_t b = 0; b < sample; ++b) {
        nonzero += bytes[b] != 0;
        hash = (hash ^ bytes[b]) * 1099511628211ull;
      }
      REXLOG_INFO("  t{}: {}x{} {} {} mips={} bytes={} nonzero={:.0f}% hash={:08X} filter={}/{} aniso={} addr={}/{}", t, texture.width,
                  texture.height, SceneTextureFormatName(texture.format),
                  texture.dimension == thps::native_renderer::TexturePacket::Dimension::cube ? "cube" : "2d", texture.mips.size(),
                  bytes.size(), sample ? 100.0 * double(nonzero) / double(sample) : 0.0, std::uint32_t(hash),
                  std::uint32_t(texture.min_filter), std::uint32_t(texture.mag_filter), texture.max_anisotropy,
                  std::uint32_t(texture.address_u), std::uint32_t(texture.address_v));
      if (REXCVAR_GET(native_scene_dump_textures) && !bytes.empty() && dumped.size() < 600) {
        char name[160];
        std::snprintf(name, sizeof name, "pair-%08X-%08X-t%zu-%ux%u-%s-m%zu-%08X.bin", std::uint32_t(row.vertex), std::uint32_t(row.pixel), t,
                      texture.width, texture.height, SceneTextureFormatName(texture.format), texture.mips.size(), std::uint32_t(hash));
        if (dumped.insert(name).second) {
          if (std::FILE* file = std::fopen(name, "wb"); file != nullptr) {
            std::fwrite(bytes.data(), 1, bytes.size(), file);
            std::fclose(file);
          }
        }
      }
    }
  }
}

// A pass that throws after command recording began leaves the session terminal: every later pass and present was refused for the rest of
// the process, and the window froze while the guest ran on. The session is recovered instead (its frame state rebuilt, its device kept)
// and the next frame is composed afresh. The first few are logged: a session that recovers every frame is a bug, and must stay visible.
// The GPU going away is not recoverable inside a run: every later submit fails, and "recovering" turned one loss into a refusal on every present for the rest
// of the run. The first loss names the pass that hung - the packets that composed it, written beside the marks - and stops composing for good;
// the guest keeps running and the window keeps its last image.
std::atomic<bool> g_presenting_stopped{false};
void NoteDeviceLost(const std::exception& error, const std::vector<thps::native_renderer::DrawPacket*>& refs) {
  if (g_presenting_stopped.exchange(true)) return;
  std::vector<thps::native_renderer::DrawPacket> pass;   // the dump takes packets; a lost device happens once a run
  for (const auto* packet : refs) pass.push_back(*packet);
  REXLOG_ERROR("native presenter: the GPU device is lost ({}); the pass that hung had {} packets, written to device-lost-packets.txt - this run cannot "
               "present again",
               error.what(), pass.size());
  DumpCapturePackets(pass, MarkDirectory() + "/device-lost-packets.txt");
}

void RecoverFailedSession(thps::native_renderer::RenderSession& session, const char* cause) {
  if (!session.failed()) return;
  // Nothing to rebuild on a device Vulkan has declared lost.
  if (thps::native_renderer::DeviceLost()) return;
  static std::atomic<std::uint32_t> recoveries{0};
  const std::uint32_t count = recoveries.fetch_add(1, std::memory_order_relaxed) + 1;
  try {
    session.recover();
    g_chain_output.valid = false;
    g_submissions_since_retire = 0;
    g_force_submit = true;
    // The first eight, then every power of two: the count was capped at eight lines, so "recoveries=8" hid a session that failed
    // continually.
    if (count <= 8 || (count & (count - 1)) == 0) REXLOG_WARN("native presenter: session recovered (#{}) after: {}", count, cause);
  } catch (const std::exception& error) {
    if (count <= 8) REXLOG_ERROR("native presenter: session recovery failed after {}: {}", cause, error.what());
  }
}

// The stretch itself (RT0's 1040x584 scaled to the frame's size) is thps::native_scene_draw::StretchRt0ToFrame: native_convert_stretch applies it
// in the converters, and ComposeSceneFrame skips it for a packet already stretched for the frame's size.
using thps::native_scene_draw::StretchRt0ToFrame;

// native_convert_stretch's presenter side, per frame of the view: packets the converter stretched for this size (the presenter's stretch skipped),
// packets the presenter stretched itself, packets put back (stretched for another size), and with native_convert_stretch=2 the packets whose
// converter stretch was compared with the presenter's on the unstretched fields, and those that differed. Logged every 600 composed frames.
struct ConvertStretchCounts {
  std::uint64_t frames = 0, converted = 0, presenter = 0, restored = 0, checked = 0, differ = 0;
};
ConvertStretchCounts g_convert_stretch;

// native_convert_stretch=2: the presenter's stretch on the fields the converter kept, compared bit for bit with what the converter produced.
bool ConvertStretchMatches(const thps::native_renderer::DrawPacket& packet, std::uint32_t frame_width, std::uint32_t frame_height) {
  thread_local thps::native_renderer::DrawPacket probe;
  probe.viewport = packet.viewport;
  probe.scissor = packet.scissor;
  probe.depth_bias_slope_factor = packet.depth_bias_slope_factor;
  probe.system_constants = packet.system_constants;
  probe.param_gen_scale_offset_x = packet.param_gen_scale_offset_x;
  probe.param_gen_scale_offset_y = packet.param_gen_scale_offset_y;
  probe.convert_stretch = packet.convert_stretch;
  thps::native_scene_draw::UndoConvertStretch(probe);
  // ComposeSceneFrame zeroes the bias before its stretch when native_depth_bias is off; zero scaled is zero, so the converter's order agrees.
  if (!REXCVAR_GET(native_depth_bias)) probe.depth_bias_slope_factor = 0.f;
  StretchRt0ToFrame(probe, frame_width, frame_height);
  const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
  bool same = probe.scissor == packet.scissor && bits(probe.depth_bias_slope_factor) == bits(packet.depth_bias_slope_factor) &&
              probe.system_constants == packet.system_constants;
  for (std::size_t i = 0; i < 4; ++i) same = same && bits(probe.viewport[i]) == bits(packet.viewport[i]);
  if (!same) {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8u)
      REXLOG_WARN("native convert stretch: differ vs={:016X} ps={:016X} viewport {},{},{},{} against {},{},{},{} scissor {},{},{},{} against {},{},{},{}",
                  packet.vertex_shader.source_hash, packet.pixel_shader.source_hash, packet.viewport[0], packet.viewport[1], packet.viewport[2],
                  packet.viewport[3], probe.viewport[0], probe.viewport[1], probe.viewport[2], probe.viewport[3], packet.scissor[0], packet.scissor[1],
                  packet.scissor[2], packet.scissor[3], probe.scissor[0], probe.scissor[1], probe.scissor[2], probe.scissor[3]);
  }
  return same;
}

thps::native_renderer::Image ComposeOrderedChain(thps::native_renderer::RenderSession& session, const thps::native_scene_draw::SceneFrame& scene,
                                                 const std::vector<std::size_t>& chain_at,
                                                 const std::vector<thps::native_scene_draw::ResolveMarker>& resolves,
                                                 std::vector<thps::native_renderer::DrawPacket*>& first, std::size_t rest_count, std::size_t depth_split,
                                                 const thps::native_renderer::DrawPacket& frame_template,
                                                 const thps::native_renderer::DrawPacket::AttachmentTarget& identity, bool readback);

// Composes `scene` and leaves it as it found it, ready to be composed again: the packets are moved into the passes and moved back, and every change
// made to them (ids, the main pass's size, the stretch of its viewport and scissor) is idempotent. The retained scene used to be a deep copy made every
// present and a second one for every present that recomposed it.
// native_renderdoc_frames: RenderDoc's in-application API (renderdoc_app.h, API 1.1.2: entry 11 SetCaptureFilePathTemplate, entry 22
// TriggerMultiFrameCapture), reached only when the capture layer already loaded librenderdoc.so into the process (RTLD_NOLOAD).
void TriggerRenderDocCapture(const std::string& path_template, std::uint32_t frames) {
  void* library = dlopen("librenderdoc.so", RTLD_NOW | RTLD_NOLOAD);
  if (library == nullptr) {
    REXLOG_INFO("renderdoc: librenderdoc.so is not loaded (run under the capture layer); no capture");
    return;
  }
  using GetApi = int (*)(int, void**);
  auto get_api = reinterpret_cast<GetApi>(dlsym(library, "RENDERDOC_GetAPI"));
  void* api = nullptr;
  if (get_api == nullptr || get_api(10102, &api) != 1 || api == nullptr) {
    REXLOG_INFO("renderdoc: RENDERDOC_GetAPI(1.1.2) failed; no capture");
    return;
  }
  auto** table = static_cast<void**>(api);
  reinterpret_cast<void (*)(const char*)>(table[11])(path_template.c_str());
  reinterpret_cast<void (*)(std::uint32_t)>(table[22])(frames);
  REXLOG_INFO("renderdoc: capturing the next {} frames to {}*", frames, path_template);
}

// native_offscreen_pass: a single-sample colour pass the title draws into a target of its own (`packets`: the frame's draws into it, copied, in
// order; the first one carries the pass's clear) and resolves into pages a later scene draw samples. Suburbia's koi pond: the five-item walk
// (flags 82020800) draws 5ED5A9A0/D9BC28E0 into 40057350 (260x146) with two colour outputs, and the title resolves RT0 into 0704C000 and RT1
// into 0701F000 (resolve flags 0x300 / 0x101); the stencilled composite EBEB69D2/7B739169 samples them at fetches 11 and 10 (native_scene_copy
// points those fetches at the native resolves). The session's retained handoff is a multisample resolve, so the pass is drawn at the frame's
// sample count. Each colour output the title resolves is its own pass: RT1's draws the program with its outputs exchanged
// (spirv_swap_output_locations01) under the second target's blend and write mask; with native_offscreen_single_output each pass draws a
// program that declares its output alone (spirv_single_output keep 0 / keep 1). False when nothing was resolved (the caller's old path).
// One segment of an offscreen target's draws (`packets`) and the resolves (`markers`) the title made out of it after them.
static void RenderOffscreenSegment(thps::native_renderer::RenderSession& session, const std::vector<thps::native_renderer::DrawPacket>& packets,
                                   const std::vector<thps::native_scene_draw::ResolveMarker>& markers,
                                   const thps::native_renderer::DrawPacket& frame_template, std::uint64_t& next_id, const std::string& segment_note) {
  using thps::native_renderer::DrawPacket;
  const std::uint32_t object = packets.front().chain_target;
  const auto destination = [](const thps::native_scene_draw::ResolveMarker& m) { return m.fetch_base ? m.fetch_base : m.atlas_base; };
  // A colour output's program, once per pixel program (by digest) and kind: 0 = output 0 alone, 1 = output 1 alone (as location 0), 2 = the
  // plain location exchange (native_offscreen_single_output off).
  static std::mutex variants_mutex;
  static std::map<std::pair<std::uint64_t, std::uint32_t>, std::pair<thps::native_renderer::SharedWords, std::uint64_t>> variants;   // words (empty: none), digest
  const auto output_program = [&](const DrawPacket& packet, std::uint32_t kind) -> std::pair<thps::native_renderer::SharedWords, std::uint64_t> {
    std::lock_guard lock(variants_mutex);
    const std::uint64_t key = packet.pixel_shader.spirv_digest ? packet.pixel_shader.spirv_digest
                                                               : thps::native_renderer::digest_spirv(packet.pixel_shader.spirv.value());
    auto found = variants.find({key, kind});
    if (found == variants.end()) {
      const auto& source = packet.pixel_shader.spirv.value();
      auto words = kind == 2u ? thps::native_renderer::spirv_swap_output_locations01(source) : thps::native_renderer::spirv_single_output(source, kind);
      const std::uint64_t digest = words.empty() ? 0u : thps::native_renderer::digest_spirv(words);
      found = variants.emplace(std::make_pair(key, kind), std::make_pair(thps::native_renderer::SharedWords(std::move(words)), digest)).first;
    }
    return found->second;
  };
  const bool single_output = REXCVAR_GET(native_offscreen_single_output);
  static std::uint64_t next_key = 1ull << 51;
  std::size_t resolved = 0, passes = 0;
  std::string skipped;
  for (std::uint32_t output = 0; output < 2u; ++output) {
    std::vector<const thps::native_scene_draw::ResolveMarker*> wanted;
    for (const auto& m : markers)
      if ((m.flags & 7u) == output) wanted.push_back(&m);
    if (wanted.empty()) continue;
    std::vector<DrawPacket> pass;
    pass.reserve(packets.size());
    for (const auto& source : packets) {
      DrawPacket copy = source;
      copy.samples = frame_template.samples;
      // The surface word's MSAA field (bits 16-17) names the sample count the packet validator holds the packet to.
      if (copy.attachment_target)
        copy.attachment_target->surface = (copy.attachment_target->surface & ~0x30000u) |
                                          (std::uint32_t(std::countr_zero(frame_template.samples)) << 16);
      copy.draw_id = next_id++;
      if (output == 0u && single_output && !copy.pixel_shader.spirv.empty()) {
        // The first output alone: the program's second output (when it has one) is no longer declared.
        auto [words, digest] = output_program(copy, 0u);
        if (!words.empty()) {
          copy.pixel_shader.spirv = std::move(words);
          copy.pixel_shader.spirv_digest = digest;
          copy.lean_pipeline_id = copy.lean_binding_id = 0;
          copy.lean_checked = false;
        }
      }
      if (output == 1u) {
        if (!copy.rt1) continue;   // a draw that writes no second target leaves it as it was
        auto [words, digest] = output_program(copy, single_output ? 1u : 2u);
        if (words.empty()) continue;
        copy.pixel_shader.spirv = std::move(words);
        copy.pixel_shader.spirv_digest = digest;
        copy.lean_pipeline_id = copy.lean_binding_id = 0;
        copy.lean_checked = false;
        ApplyBlendControl(copy, copy.rt1_blend_control);
        copy.blend = copy.rt1_blend_control != 0x10001u;
        copy.color_write_mask = copy.rt1_write_mask;
      }
      pass.push_back(std::move(copy));
    }
    if (pass.empty()) {
      skipped += output == 1u ? " rt1:no-oC1-draws" : " rt0:empty";
      continue;
    }
    // The pass's clear is the first draw's (the title clears both targets after each resolve, flags 0x100/0x200), else zero. A snapshot is
    // sized for one sample, so it is never carried to the raised sample count.
    for (auto& packet : pass) {
      packet.initial_clear.reset();
      packet.initial_color.clear();
      packet.initial_depth.clear();
      packet.initial_clear_order = 0;
    }
    pass.front().initial_clear = packets.front().initial_clear.value_or(DrawPacket::AttachmentClear{});
    const std::uint64_t key = next_key += 4;
    try {
      session.render_pass_for_postfx(std::span(pass.data(), pass.size()), key, false);
      ++passes;
      for (const auto* m : wanted)
        if (session.resolve_region(destination(*m), m->width, m->height, m->rect, key)) {
          ++resolved;
          if (REXCVAR_GET(native_inset_pass_dump)) {
            static std::atomic<std::uint32_t> dumped{0};
            if (dumped.fetch_add(1, std::memory_order_relaxed) < 8u) {
              const auto image = session.read_resolve_target(destination(*m));
              if (!image.rgba.empty())
                thps::png::WritePngRgba(MarkDirectory() + "/offscreen-" + std::format("{:08X}-rt{}-{:08X}-{}.png", object, output, destination(*m), g_presents),
                                        image.rgba.data(), image.width, image.height);
            }
          }
        }
    } catch (const std::exception& error) {
      static std::atomic<std::uint32_t> refused{0};
      if (refused.fetch_add(1, std::memory_order_relaxed) < 6u)
        REXLOG_WARN("native offscreen pass: {:08X} output {} refused: {}", object, output, error.what());
      RecoverFailedSession(session, error.what());
      return;
    }
  }
  // A pass that is one segment of several logs on its own budget (the single-segment passes of the frontend use theirs up first).
  static std::atomic<std::uint32_t> logged{0}, logged_segments{0};
  if ((segment_note.empty() ? logged : logged_segments).fetch_add(1, std::memory_order_relaxed) < 6u) {
    std::string where;
    for (const auto& m : markers) where += std::format(" rt{}->{:08X}", m.flags & 7u, destination(m));
    REXLOG_INFO("native offscreen pass: {:08X} ({}x{}, {} draws, first {:016X}/{:016X}, rt1 {}) drawn at {} samples as {} passes, {} of {} resolves:{}{}",
                object, packets.front().width, packets.front().height, packets.size(), packets.front().vertex_shader.source_hash,
                packets.front().pixel_shader.source_hash, packets.front().rt1 ? std::format("blend {:08X} mask {:X}", packets.front().rt1_blend_control,
                                                                                           packets.front().rt1_write_mask)
                                                                             : std::string("none"),
                frame_template.samples, passes, resolved, markers.size(), where, skipped + segment_note);
  }
}

bool RenderOffscreenPass(thps::native_renderer::RenderSession& session, const std::vector<thps::native_renderer::DrawPacket>& packets,
                         const std::vector<std::size_t>& scene_indices, const std::vector<thps::native_scene_draw::ResolveMarker>& resolves,
                         const thps::native_renderer::DrawPacket& frame_template, std::uint64_t& next_id) {
  using thps::native_renderer::DrawPacket;
  if (packets.empty() || frame_template.samples <= 1u) return false;
  const std::uint32_t object = packets.front().chain_target;
  if (object == 0u) return false;
  const auto page = [](std::uint32_t address) { return (address & 0x1FFFFFFFu) & ~0xFFFu; };
  const auto destination = [](const thps::native_scene_draw::ResolveMarker& m) { return m.fetch_base ? m.fetch_base : m.atlas_base; };
  // The title's resolves out of this target into pages a scene draw samples, one per page, less a page another target also resolves into.
  // A page resolved more than once a frame keeps one native target: with native_offscreen_resolve_segments it is the frame's last resolve into
  // it (the goal camera's inset job runs its own ripple pass into 40057350 -> E7078000 before the main view's; the main view must sample its
  // own), else the first, as before.
  const bool keep_last = REXCVAR_GET(native_offscreen_resolve_segments);
  std::vector<thps::native_scene_draw::ResolveMarker> markers;
  for (const auto& marker : resolves) {
    if (marker.source != object || destination(marker) == 0u || (marker.flags & 7u) > 1u) continue;
    if (!thps::native_scene_draw::SceneCopyPage(page(destination(marker)))) continue;
    const bool shared = std::any_of(resolves.begin(), resolves.end(), [&](const auto& other) {
      return other.source != object && destination(other) != 0u && page(destination(other)) == page(destination(marker));
    });
    if (shared) continue;
    const auto same = std::find_if(markers.begin(), markers.end(), [&](const auto& m) { return page(destination(m)) == page(destination(marker)); });
    if (same == markers.end()) markers.push_back(marker);
    else if (keep_last) *same = marker;
  }
  if (markers.empty()) return false;
  // native_offscreen_resolve_segments: a resolve takes the draws made since the target was last cleared - by a resolve out of it with a clear
  // flag (0x100 colour / 0x200 depth) earlier in the stream - up to the resolve itself (its index: the scene packets queued before it).
  const bool segmented = REXCVAR_GET(native_offscreen_resolve_segments) && scene_indices.size() == packets.size();
  if (!segmented) {
    RenderOffscreenSegment(session, packets, markers, frame_template, next_id, std::string());
    return true;
  }
  std::map<std::pair<std::size_t, std::size_t>, std::vector<thps::native_scene_draw::ResolveMarker>> segments;   // [start, end) -> its resolves
  for (const auto& m : markers) {
    std::size_t start = 0;
    for (const auto& other : resolves)
      if (other.source == object && (other.flags & 0x300u) != 0u && other.index < m.index) start = std::max(start, other.index);
    segments[{start, m.index}].push_back(m);
  }
  for (const auto& [range, segment_markers] : segments) {
    std::vector<DrawPacket> segment;
    for (std::size_t i = 0; i < packets.size(); ++i)
      if (scene_indices[i] >= range.first && scene_indices[i] < range.second) segment.push_back(packets[i]);
    if (segment.empty()) continue;   // nothing drawn since the last clear: the resolve copies a cleared target (the native target starts cleared)
    if (segments.size() > 1u && !segment.front().initial_clear)
      segment.front().initial_clear = DrawPacket::AttachmentClear{};   // the clearing resolve before it left the target cleared
    RenderOffscreenSegment(session, segment, segment_markers, frame_template, next_id,
                           segments.size() > 1u ? std::format(" segment [{},{}) of {}", range.first, range.second, segments.size()) : std::string());
  }
  return true;
}

thps::native_renderer::Image ComposeSceneFrame(thps::native_renderer::RenderSession& session,
                                               thps::native_scene_draw::SceneFrame& scene,
                                               const std::vector<thps::native_renderer::DrawPacket>& pass,
                                               const thps::native_renderer::DrawPacket& frame_template, bool readback,
                                               const std::vector<thps::native_scene_draw::ResolveMarker>* resolves = nullptr,
                                               bool new_scene = true) {
  using thps::native_renderer::DrawPacket;
  // The frame's view is its largest non-depth pass, not the first one drawn. The title renders its shadow maps first (depth targets of their own, and
  // excluded), and a title may also draw a *picture-in-picture* pass before the view: the pedestrian inset renders the current camera into a 520x292 pool
  // surface first. Taking the first non-depth pass made that inset the frame's target, so the
  // frame was composed from the inset's draws alone - the inset's view stretched into the frame's top-left corner (520x292 scaled by 720/584 = 640x360)
  // over the clear colour's black, with every draw of the view itself dropped. The area decides, and the packet count breaks a tie between equal areas.
  struct TargetGroup {
    DrawPacket::AttachmentTarget target{};
    std::uint64_t area = 0, count = 0;
  };
  std::vector<TargetGroup> groups;
  for (const auto& packet : scene) {
    if (IsDepthScenePacket(packet) || !packet.attachment_target || packet.chain_op) continue;
    const std::uint64_t area = std::uint64_t(packet.width) * std::uint64_t(packet.height);
    auto found = std::find_if(groups.begin(), groups.end(), [&](const TargetGroup& g) { return g.target == *packet.attachment_target; });
    if (found == groups.end()) groups.push_back(TargetGroup{*packet.attachment_target, area, 1});
    else ++found->count;
  }
  std::optional<DrawPacket::AttachmentTarget> identity;
  std::uint64_t identity_area = 0, identity_count = 0;
  for (const auto& group : groups) {
    if (!identity || group.area > identity_area || (group.area == identity_area && group.count > identity_count)) {
      identity = group.target;
      identity_area = group.area;
      identity_count = group.count;
    }
  }
  // Said once when the frame holds more than one colour pass: which one was taken as the view, and what the others are.
  if (groups.size() > 1) {
    static std::atomic<std::uint32_t> reported{0};
    if (reported.fetch_add(1, std::memory_order_relaxed) < 6) {
      std::string others;
      for (const auto& group : groups)
        others += (others.empty() ? "" : " ") + std::format("{:08X}x{}/{}", group.target.surface, group.area, group.count);
      REXLOG_INFO("native scene: {} colour passes, the view is {:08X} ({} pixels, {} draws); all: [{}]", groups.size(), identity ? identity->surface : 0u,
                  identity_area, identity_count, others);
    }
  }
  // native_convert_stretch: the view and the size this frame is composed at, for the converters' next packets. The paths that use the scene's
  // packets unstretched elsewhere (the chain frame, the root snapshot) publish nothing, so nothing is stretched for them.
  if (thps::native_scene_draw::ConvertStretchSetting())
    thps::native_scene_draw::PublishConvertStretch(identity && !REXCVAR_GET(native_chain_compose) && !REXCVAR_GET(native_root_snapshot) ? &*identity : nullptr,
                                                   frame_template.width, frame_template.height);
  {
    // What the scene is made of, once per run: how many packets have no colour target (depth-only) and how many the depth predicate classifies, against
    // the colour-pass census. A composition that presents the UI over black has no colour pass, and this line says whether the scene had none or the
    // predicate took all of them.
    static std::atomic<std::uint32_t> census_logged{0};
    if (census_logged.fetch_add(1, std::memory_order_relaxed) < 3u) {
      std::size_t no_colour = 0, colour_no_depth = 0, no_target = 0, depth_classified = 0;
      for (const auto& packet : scene) {
        if (!packet.attachment_target) ++no_target;
        else if (packet.attachment_target->color == 0u) {
          if (packet.attachment_target->depth != 0u) ++no_colour;
        } else if (packet.attachment_target->depth == 0u) ++colour_no_depth;
        if (IsDepthScenePacket(packet)) ++depth_classified;
      }
      REXLOG_INFO("native scene census: scene={} no_colour_depth={} colour_no_depth={} no_target={} depth_classified={} colour_groups={}", scene.size(), no_colour,
                  colour_no_depth, no_target, depth_classified, groups.size());
    }
  }
  if (groups.empty() && !scene.empty()) {
    // No colour pass at all: say what the scene's first packets look like, because the composition below then presents the UI over black. Bounded.
    static std::atomic<std::uint32_t> empty_logged{0};
    if (empty_logged.fetch_add(1, std::memory_order_relaxed) < 4u)
      for (std::size_t i = 0; i < scene.size() && i < 4u; ++i)
        REXLOG_INFO("native scene: no colour pass; packet {} abi={} {}x{} target={:08X}/{:08X}/{:08X} depth_pass={}", i, int(scene[i].abi), scene[i].width,
                    scene[i].height, scene[i].attachment_target ? scene[i].attachment_target->surface : 0u,
                    scene[i].attachment_target ? scene[i].attachment_target->color : 0u,
                    scene[i].attachment_target ? scene[i].attachment_target->depth : 0u, IsDepthScenePacket(scene[i]));
  }
  if (!identity) return readback ? session.render_pass(std::span(pass.data(), pass.size())) : session.render_pass_gpu_only(std::span(pass.data(), pass.size()));
  std::uint64_t next_id = 2;
  // The frame's other colour passes, rendered natively into targets of their own. The pedestrian inset is one: the title renders the current camera into a
  // 520x292 target, resolves it into a texture, and composites that texture through its UI batch. Our path never writes the guest's surface, so the resolve
  // destination holds nothing and the quad draws black (with the UI layer off the black rectangle disappears, so the quad is a UI packet).
  // Rendering the pass here and handing its result to the packet that samples it is what makes the inset show the scene.
  if (REXCVAR_GET(native_inset_pass)) {
    // native_inset_batch_submit: the frame's other colour passes and their resolves go to the GPU as one submission, as the ordered chain's do.
    // One submission and one fence each (the koi pre-pass alone is 2 passes and 2 resolves, the ripple pass 1 + 1) filled the session's
    // in-flight window (8): the reap then waited for the previous frame's GPU work every frame.
    struct InsetSubmitBatch {
      thps::native_renderer::RenderSession& session;
      bool on;
      InsetSubmitBatch(thps::native_renderer::RenderSession& s, bool enabled) : session(s), on(enabled) { if (on) session.begin_submit_batch(); }
      ~InsetSubmitBatch() {
        if (!on) return;
        try { session.end_submit_batch(); } catch (...) {}   // a failed submit marks the session failed; it recovers as for the chain's batch
      }
    } inset_batch(session, REXCVAR_GET(native_inset_batch_submit));
    for (const auto& group : groups) {
      if (identity && group.target == *identity) continue;
      std::vector<DrawPacket> group_packets;
      std::vector<std::size_t> group_indices;   // each packet's index in the scene (resolve markers count scene packets)
      std::size_t scene_index = 0;
      for (const auto& source : scene) {
        const std::size_t source_index = scene_index++;
        if (IsDepthScenePacket(source) || !source.attachment_target || !(*source.attachment_target == group.target) || source.chain_op) continue;
        DrawPacket copy = source;   // a copy: the scene itself is retained and recomposed, so it must come back unchanged
        thps::native_scene_draw::UndoConvertStretch(copy);   // stretched for the view a frame ago (native_convert_stretch): this pass is not it
        copy.frame_id = 1;
        copy.resource_generation = 1;
        copy.draw_id = next_id++;
        copy.initial_clear_order = 0;
        if (!group_packets.empty()) {
          copy.initial_clear.reset();
          copy.initial_color.clear();
          copy.initial_depth.clear();
        }
        group_packets.push_back(std::move(copy));
        group_indices.push_back(source_index);
      }
      if (group_packets.empty()) continue;
      if (!group_packets.front().initial_clear) {
        static std::atomic<std::uint32_t> unclear{0};
        const std::uint32_t n = unclear.fetch_add(1, std::memory_order_relaxed);
        if (n < 3u || (n % 3600u) == 0u)
          REXLOG_INFO("native inset pass: the first draw into {:08X} ({}x{}) carries no clear ({} times){}", group.target.surface,
                      group_packets.front().width, group_packets.front().height, n + 1u,
                      REXCVAR_GET(native_inset_pass_clear) ? ": cleared (native_inset_pass_clear)" : "");
        if (REXCVAR_GET(native_inset_pass_clear)) {
          auto& first = group_packets.front();
          first.initial_clear = DrawPacket::AttachmentClear{};
          first.initial_color.clear();
          first.initial_depth.clear();
        }
      }
      // The retained handoff (render_pass_for_postfx) is a multisample resolve: a single-sample group has no resolve targets, the ledger refused its
      // output ("Unknown execution attachment output", resolved_depth id 0) and the session recovered every frame. The centre's 260x146 group did that
      // ~7 times a second, and each recovery dropped every resident texture (1.5 M re-creates in 150 s, perf-center-nodes.json). Such a group is left
      // to the title's own path, as it was in effect before (its pass never completed).
      if (group_packets.front().samples <= 1u) {
        // native_offscreen_pass: drawn at the frame's sample count and resolved where the title resolves it, when a scene draw samples that.
        if (REXCVAR_GET(native_offscreen_pass) && resolves != nullptr && RenderOffscreenPass(session, group_packets, group_indices, *resolves, frame_template, next_id))
          continue;
        static std::atomic<std::uint32_t> single_logged{0};
        if (single_logged.fetch_add(1, std::memory_order_relaxed) < 4u)
          REXLOG_INFO("native inset pass: single-sample colour group {}x{} (surface {:08X}) not rendered natively: the retained handoff needs a resolve",
                      group_packets.front().width, group_packets.front().height, group.target.surface);
        continue;
      }
      // The pass is rendered and *retained* (not read back): the title resolves it into a texture next, and that resolve is performed natively from this
      // retained target, so the sampling packet gets the pass's pixels without a CPU copy and without a substituted payload.
      const std::uint64_t pass_key = ResolvePassKey(group.target);
      try {
        // native_inset_fog_depth: the split at the inset's depth fog (as the frame's pass splits at its own).
        std::size_t fog_split = 0;
        if (REXCVAR_GET(native_inset_fog_depth))
          for (std::size_t i = 1; i < group_packets.size(); ++i)
            if (group_packets[i].vertex_shader.source_hash == 0xD29F793A3627368Full &&
                group_packets[i].pixel_shader.source_hash == 0x871053C761F556B8ull) {
              fog_split = i;
              break;
            }
        thps::native_renderer::Image image;
        if (fog_split != 0) {
          session.set_fog_depth_aside();
          try {
            session.render_pass_for_fog(std::span(group_packets.data(), fog_split), group_packets[fog_split].draw_id);
            image = session.render_pass_for_postfx(std::span(group_packets.data() + fog_split, group_packets.size() - fog_split), pass_key,
                                                   REXCVAR_GET(native_inset_pass_dump), true);
          } catch (...) {
            session.release_fog_depth();
            throw;
          }
          session.release_fog_depth();
          static std::atomic<std::uint32_t> split_logged{0};
          if (split_logged.fetch_add(1, std::memory_order_relaxed) < 3u)
            REXLOG_INFO("native inset pass: split at the depth fog (index {} of {}), the fog samples the inset's own depth (native_inset_fog_depth)",
                        fog_split, group_packets.size());
        } else {
          image = session.render_pass_for_postfx(std::span(group_packets.data(), group_packets.size()), pass_key,
                                                 REXCVAR_GET(native_inset_pass_dump));
        }
        if (!image.rgba.empty() && image.width != 0 && image.height != 0 && REXCVAR_GET(native_inset_pass_dump)) {
          // What the pass itself drew, written once: a black rectangle on screen is either a black pass or a quad that never received it.
          static std::atomic<std::uint32_t> dumped{0};
          if (dumped.fetch_add(1, std::memory_order_relaxed) < 3u)
            thps::png::WritePngRgba(MarkDirectory() + "/pass-" + std::to_string(group.target.surface) + "-" + std::to_string(g_presents) + ".png",
                                    image.rgba.data(), image.width, image.height);
        }
        // And now the resolves the title performs from this target: each destination address gets the pass's region blitted into the native texture
        // registered for it, in this frame's order, before the pass that samples it.
        std::uint32_t resolved_into = 0;
        for (const auto& target : thps::native_scene_draw::ResolvedTargets()) {
          if (target.width != group_packets.front().width || target.height != group_packets.front().height) continue;
          if (!session.resolve_region(target.base, target.width, target.height, {-1, -1, -1, -1}, pass_key)) continue;
          ++resolved_into;
          // native_inset_alpha_census: the resolved texture's alpha, read back every Nth inset frame.
          if (const std::uint32_t every = REXCVAR_GET(native_inset_alpha_census); every != 0u) {
            static std::atomic<std::uint32_t> frames{0}, written{0};
            if (frames.fetch_add(1, std::memory_order_relaxed) % every == 0u) {
              const auto resolved = session.read_resolve_target(target.base);
              std::uint64_t low = 0, zero = 0;
              std::uint32_t x0 = resolved.width, y0 = resolved.height, x1 = 0, y1 = 0;
              for (std::uint32_t y = 0; y < resolved.height; ++y)
                for (std::uint32_t x = 0; x < resolved.width; ++x) {
                  const std::size_t i = (std::size_t(y) * resolved.width + x) * 4u + 3u;
                  if (i >= resolved.rgba.size()) continue;
                  const std::uint8_t a = resolved.rgba[i];
                  if (a == 0u) ++zero;
                  if (a < 128u) {
                    ++low;
                    x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
                  }
                }
              REXLOG_INFO("native inset alpha census: present={} destination={:08X} {}x{} texels alpha<128: {} (alpha 0: {}) box=({},{})-({},{})",
                          g_presents, target.base, resolved.width, resolved.height, low, zero, low ? x0 : 0u, low ? y0 : 0u, x1, y1);
              if (low != 0u && !resolved.rgba.empty() && written.fetch_add(1, std::memory_order_relaxed) < 8u)
                thps::png::WritePngRgba(MarkDirectory() + "/inset-alpha-" + std::to_string(g_presents) + ".png", resolved.rgba.data(),
                                        resolved.width, resolved.height);
            }
          }
          // What the resolve wrote, once (native_inset_pass_dump): the texture the UI quad samples, read back to host.
          if (REXCVAR_GET(native_inset_pass_dump)) {
            static std::atomic<std::uint32_t> dumped{0};
            if (dumped.fetch_add(1, std::memory_order_relaxed) < 3u) {
              const auto resolved = session.read_resolve_target(target.base);
              if (!resolved.rgba.empty())
                thps::png::WritePngRgba(MarkDirectory() + "/resolved-" + std::to_string(target.base) + "-" + std::to_string(g_presents) + ".png",
                                        resolved.rgba.data(), resolved.width, resolved.height);
            }
          }
        }
        static std::atomic<std::uint32_t> reported{0};
        if (reported.fetch_add(1, std::memory_order_relaxed) < 6)
          REXLOG_INFO("native scene: rendered and resolved the frame's other colour pass {:08X} ({}x{}, {} draws) into {} native textures", group.target.surface,
                      group_packets.front().width, group_packets.front().height, group_packets.size(), resolved_into);
      } catch (const std::exception& error) {
        static std::atomic<std::uint32_t> refused{0};
        if (refused.fetch_add(1, std::memory_order_relaxed) < 6)
          REXLOG_WARN("native scene: the frame's other colour pass {:08X} was refused: {}", group.target.surface, error.what());
        RecoverFailedSession(session, error.what());
      }
    }
  }
  // The shadow passes: runs of depth packets of one target, in the title's order. Each is its own pass with its own clear (the first
  // packet's) and a draw identity below the main pass, so the main pass's reads of the cascades have completed producers.
  // The passes name the scene's own packets in pass order (PacketRefs) and the composer adjusts them in place: the scene is retained and
  // recomposed, and what it held after a composition was these same adjusted packets (they were moved into the passes and back, ~1.2 KB
  // each, three moves a frame with ConvertFrame's).
  std::vector<std::vector<DrawPacket*>> shadow_passes;
  std::vector<DrawPacket*> first;
  if (REXCVAR_GET(native_shadow_passes)) {
    for (std::size_t scene_index = 0; scene_index < scene.size(); ++scene_index) {
      auto& packet = scene[scene_index];
      if (!IsDepthScenePacket(packet) || !packet.attachment_target) continue;
      const bool new_pass = shadow_passes.empty() || !(*shadow_passes.back().front()->attachment_target == *packet.attachment_target) ||
                            shadow_passes.back().front()->width != packet.width || shadow_passes.back().front()->height != packet.height;
      if (new_pass) shadow_passes.emplace_back();
      packet.frame_id = 1;
      packet.resource_generation = 1;
      packet.draw_id = next_id++;
      packet.initial_clear_order = 0;
      if (!new_pass) {
        packet.initial_clear.reset();
        packet.initial_color.clear();
        packet.initial_depth.clear();
      }
      shadow_passes.back().push_back(&packet);
    }
    // A new frame for the session: its shadow cascades and ledger record are this frame's, not accumulated from earlier presents. Whether or not
    // this frame has shadow passes: a frame with none must not see the last frame's cascades.
    {
      try {
        session.retire_frame();
        g_submissions_since_retire = 0;
      } catch (const std::exception& error) {
        // The session has no completed submission yet (the first frame), or is mid-chain: nothing to retire. Said once, because a
        // retirement that never succeeds leaves last frame's cascades in the session (the scene then sees four, not two).
        static std::atomic<std::uint32_t> retire_refusals{0};
        if (retire_refusals.fetch_add(1, std::memory_order_relaxed) < 4)
          REXLOG_WARN("native scene: frame retirement before the shadow passes refused: {}", error.what());
      }
    }
  }
  // Issue 20: a cascade the title drew no casters into (the pause menu's camera 35-55 units up, the NPC dialogue and map cameras) leaves no
  // depth packet, so no pass, and the backend then skips every draw that samples the cascades: the ground, the terrain and most buildings
  // went, and the clear colour showed through. On the console the title still clears and resolves that cascade, and its receivers read
  // "nothing in front": lit. native_shadow_empty_cascades stands in an empty pass for each missing cascade: the first packet of that
  // cascade's last real pass (its target, size and the title's clear), reduced to one degenerate triangle, so only the clear lands.
  std::vector<DrawPacket> empty_cascades;
  if (REXCVAR_GET(native_shadow_passes) && REXCVAR_GET(native_shadow_empty_cascades)) {
    static std::vector<DrawPacket> s_templates;   // one per cascade, in pass order: the last frame with both
    const auto same_shape = [](const DrawPacket& a, const DrawPacket& b) {
      return a.attachment_target && b.attachment_target && *a.attachment_target == *b.attachment_target && a.width == b.width &&
             a.height == b.height && a.samples == b.samples;
    };
    if (shadow_passes.size() == 2u) {
      if (s_templates.size() != 2u || !same_shape(s_templates[0], *shadow_passes[0].front()) ||
          !same_shape(s_templates[1], *shadow_passes[1].front()) || g_presents % 600u == 0u) {
        s_templates.clear();
        for (const auto& group : shadow_passes) {
          DrawPacket copy = *group.front();   // a copy owns no heap block: it binds its own bytes (LeanHeapBlock)
          copy.execution_ticket.reset();
          copy.indices.assign(3u, 0u);        // one degenerate triangle on vertex 0: nothing rasterises, the pass's clear stays
          copy.indices_view = nullptr;
          copy.indices_view_count = 0;
          copy.indices_heap_view = nullptr;
          copy.indices_heap_offset = 0;
          copy.indices_heap_generation = 0;
          copy.highest_index_known = true;
          copy.highest_index = 0;
          s_templates.push_back(std::move(copy));
        }
      }
    } else if (shadow_passes.size() < 2u && s_templates.size() == 2u) {
      bool receivers = false;
      for (std::size_t i = 0; i < scene.size() && !receivers; ++i) {
        const auto& packet = scene[i];
        if (IsDepthScenePacket(packet)) continue;
        for (const auto& texture : packet.textures)
          if (texture.format == thps::native_renderer::TexturePacket::Format::d24fs8_bits && texture.rgba.size() == 4u) {
            receivers = true;
            break;
          }
      }
      // The passes present must be the templates' cascades, in order; anything else is left as it was.
      std::vector<int> plan;   // per template: the index of the frame's pass for that cascade, or -1 for an empty one
      std::size_t next = 0;
      for (const auto& t : s_templates)
        plan.push_back(next < shadow_passes.size() && same_shape(t, *shadow_passes[next].front()) ? int(next++) : -1);
      if (receivers && next == shadow_passes.size()) {
        std::vector<std::vector<DrawPacket*>> filled;
        empty_cascades.reserve(2u);   // no reallocation: the passes hold pointers into it
        for (std::size_t i = 0; i < plan.size(); ++i) {
          if (plan[i] >= 0) {
            filled.push_back(std::move(shadow_passes[std::size_t(plan[i])]));
          } else {
            empty_cascades.push_back(s_templates[i]);
            filled.push_back({&empty_cascades.back()});
          }
        }
        for (auto& group : filled)   // draw identities in the new pass order, still below the main pass's
          for (DrawPacket* packet : group) {
            packet->frame_id = 1;
            packet->resource_generation = 1;
            packet->draw_id = next_id++;
          }
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 12u)
          REXLOG_INFO("native scene: {} of the frame's 2 shadow cascades had no casters; drawn as empty (cleared) passes", empty_cascades.size());
        shadow_passes = std::move(filled);
      }
    }
  }
  if (shadow_passes.size() != 2) {
    // The scene's materials sample two cascades; any other count and the renderer skips the draws that need them. Say what was found.
    static std::atomic<std::uint32_t> odd{0};
    if (odd.fetch_add(1, std::memory_order_relaxed) < 12) {
      std::string dims;
      for (const auto& group : shadow_passes)
        dims += std::to_string(group.front()->width) + "x" + std::to_string(group.front()->height) + "/" + std::to_string(group.size()) + " ";
      REXLOG_INFO("native scene: {} shadow passes (the scene samples two): [{}]", shadow_passes.size(), dims);
    }
  }
  for (auto& group : shadow_passes) {
    static std::atomic<std::uint32_t> shadows{0}, failures{0};
    if (shadows.fetch_add(1, std::memory_order_relaxed) < 6)
      REXLOG_INFO("native scene: shadow pass {}x{} samples={} draws={}", group.front()->width, group.front()->height, group.front()->samples,
                  group.size());
    try {
      session.render_pass(Refs(group, 0, group.size()));
    } catch (const std::exception& error) {
      // The main pass then skips the draws that need both cascades; the frame is still composed.
      if (failures.fetch_add(1, std::memory_order_relaxed) < 8)
        REXLOG_WARN("native scene: shadow pass {}x{} refused: {}", group.front()->width, group.front()->height, error.what());
      RecoverFailedSession(session, error.what());
      break;
    }
  }
  first.reserve(scene.size() + 1);
  DrawPacket clear = frame_template;
  clear.frame_id = 1;
  clear.draw_id = next_id++;
  clear.resource_generation = 1;
  clear.attachment_target = identity;
  if (clear.initial_clear) clear.initial_clear->color[3] = 255;  // the window's frame is opaque: no scene leaves it transparent
  first.push_back(&clear);
  // Scene-path packets the title drew inside its UI walk (DrawPacket::ui_position: the Bink movie quad) are composed among the UI packets below, not
  // with the scene: the title draws them over some of its UI and under the rest (an opaque black panel just before the movie, the menu text after it).
  std::vector<DrawPacket> ui_layer;
  std::vector<std::size_t> chain_at;   // the scene positions of the postfx chain's ops (native_chain_ordered), composed after the scene
  // native_chain_late_scene: the scene draws after the chain's last op, drawn over the chain's result with the UI.
  std::size_t last_chain_op = SIZE_MAX;
  if (REXCVAR_GET(native_chain_late_scene) && thps::native_scene_draw::ChainOrdered())
    for (std::size_t i = scene.size(); i-- > 0;)
      if (scene[i].chain_op) {
        last_chain_op = i;
        break;
      }
  std::vector<DrawPacket> late;   // copies: the UI pass rewrites them, and a retained scene is composed again later
  std::vector<std::int32_t> late_positions;   // native_late_retained_ui_order: the positions this present gave its late draws
  std::size_t late_in_ui = 0;
  std::uint32_t chainless_late_count = 0;   // native_late_scene_chainless
  std::int32_t last_late_position = -1;   // native_late_ui_monotonic     // native_chain_late_scene_ui_order: late scene draws placed among the UI packets
  // native_offscreen_movie: a Bink strip the title drew into a target of its own, resolved into a texture, and composited through a scene quad that
  // samples that texture (Skater Selection: the skatepark movie into 40060EA0, resolved to E656B000, sampled by the backdrop quad
  // DE49B674/15941A9C after the sky: a world-space quad through c224-c227 that writes depth and is alpha-tested). Our path never rendered that target,
  // so the quad sampled zeros and the strip went to the UI layer, over the whole frame - the lineup was drawn and then covered. The strip is rendered
  // into a target of its own here, as the title does, and resolved where the title resolves it; the converter points the quad's fetch at that native
  // resolve (native_scene_draw: MoviePage), so the quad draws it with its own geometry, depth, blend and alpha test.
  std::vector<std::size_t> movie_strips;
  if (REXCVAR_GET(native_offscreen_movie) && resolves != nullptr) {
    static std::uint64_t next_movie_key = 1ull << 50;
    const auto page = [](std::uint32_t address) { return (address & 0x1FFFFFFFu) & ~0xFFFu; };
    const auto destination = [](const thps::native_scene_draw::ResolveMarker& m) { return m.fetch_base ? m.fetch_base : m.atlas_base; };
    for (std::size_t p = 0; p < scene.size(); ++p) {
      const auto& strip = scene[p];
      if (strip.ui_position < 0 || strip.chain_op || strip.chain_target == 0u) continue;
      // Where the title resolved the strip's target, less any destination another target also resolves into: the strip's target is also resolved
      // into the frame's shared depth copy (E77FE000, which RT0's depth resolve writes too and the fog samples).
      std::vector<thps::native_scene_draw::ResolveMarker> markers;
      for (const auto& marker : *resolves) {
        if (marker.source != strip.chain_target || destination(marker) == 0u) continue;
        // Only a page the capture saw resolved out of a target the scene does not draw into: the main menu's movie is drawn into RT0 itself
        // (host run host-on: without this its strip left the UI layer and RT0's own resolves were taken for the movie's).
        if (!thps::native_scene_draw::OffscreenMoviePage(page(destination(marker)), strip.chain_target)) continue;
        const bool shared = std::any_of(resolves->begin(), resolves->end(), [&](const auto& other) {
          return other.source != strip.chain_target && destination(other) != 0u && page(destination(other)) == page(destination(marker));
        });
        if (!shared && std::none_of(markers.begin(), markers.end(), [&](const auto& m) { return page(destination(m)) == page(destination(marker)); }))
          markers.push_back(marker);
      }
      if (markers.empty()) continue;
      DrawPacket copy = strip;
      copy.ui_position = -1;
      copy.frame_id = 1;
      copy.resource_generation = 1;
      copy.draw_id = next_id++;
      copy.initial_clear = DrawPacket::AttachmentClear{};
      copy.initial_color.clear();
      copy.initial_depth.clear();
      copy.initial_clear_order = 0;
      const std::uint64_t key = next_movie_key += 4;
      try {
        session.render_pass_for_postfx(std::span(&copy, 1), key, false);
        std::size_t resolved = 0;
        for (const auto& m : markers) {
          // A full-size destination (RT0's 1040x584) is kept at the frame's size, as the ordered chain keeps its own (one size per address).
          const bool full_size = m.width == 1040u && m.height == 584u;
          if (session.resolve_region(destination(m), full_size ? frame_template.width : m.width, full_size ? frame_template.height : m.height, m.rect, key,
                                     full_size))
            ++resolved;
        }
        movie_strips.push_back(p);
        {   // every new target a strip is taken off the UI layer for (the capped line below shows only the first four strips of the run)
          static std::mutex targets_mutex;
          static std::vector<std::uint32_t> targets;
          std::lock_guard lock(targets_mutex);
          if (targets.size() < 16u && std::find(targets.begin(), targets.end(), strip.chain_target) == targets.end()) {
            targets.push_back(strip.chain_target);
            REXLOG_INFO("native offscreen movie: a strip in {:08X} leaves the UI layer (resolved into {:08X})", strip.chain_target,
                        destination(markers.front()));
          }
        }
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 4u)
          REXLOG_INFO("native offscreen movie: strip {:016X}/{:016X} rendered into its own target {:08X} and resolved into {} of {} destinations ({:08X})",
                      strip.vertex_shader.source_hash, strip.pixel_shader.source_hash, strip.chain_target, resolved, markers.size(),
                      destination(markers.front()));
      } catch (const std::exception& error) {
        static std::atomic<std::uint32_t> refused{0};
        if (refused.fetch_add(1, std::memory_order_relaxed) < 6u) REXLOG_WARN("native offscreen movie: strip pass refused: {}", error.what());
        RecoverFailedSession(session, error.what());
      }
    }
  }
  for (std::size_t scene_index = 0; scene_index < scene.size(); ++scene_index) {
    if (!movie_strips.empty() && std::find(movie_strips.begin(), movie_strips.end(), scene_index) != movie_strips.end()) continue;   // rendered above
    auto& packet = scene[scene_index];
    if (packet.chain_op) {
      chain_at.push_back(scene_index);
      continue;
    }
    if (packet.ui_position >= 0) {
      {
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 6u)
          REXLOG_INFO("native ui layer: scene packet vs={:016X} at ui position {} target {:08X}/{:08X}/{:08X} (view {:08X}/{:08X}/{:08X}), {}x{}",
                      packet.vertex_shader.source_hash, packet.ui_position, packet.attachment_target ? packet.attachment_target->surface : 0u,
                      packet.attachment_target ? packet.attachment_target->color : 0u, packet.attachment_target ? packet.attachment_target->depth : 0u,
                      identity ? identity->surface : 0u, identity ? identity->color : 0u, identity ? identity->depth : 0u, packet.width, packet.height);
      }
      if (!packet.attachment_target || !(*packet.attachment_target == *identity)) continue;
      DrawPacket layered = packet;
      if (layered.width != frame_template.width || layered.height != frame_template.height)
        StretchRt0ToFrame(layered, frame_template.width, frame_template.height);
      ui_layer.push_back(std::move(layered));
      continue;
    }
    if (!REXCVAR_GET(native_depth_bias)) packet.depth_bias_constant_factor = packet.depth_bias_slope_factor = 0.f;
    if (!REXCVAR_GET(native_cull)) packet.cull_front = packet.cull_back = false;
    if (packet.cull_front && packet.cull_back) continue;   // both faces culled: the title draws nothing
    if (IsDepthScenePacket(packet)) continue;
    if (!packet.attachment_target || !(*packet.attachment_target == *identity)) continue;
    // The stretch is applied once: a packet that already has the frame's size has been through this (a recomposed scene).
    const bool from_target = packet.width != frame_template.width || packet.height != frame_template.height;
    // native_convert_stretch: a packet the converter stretched for this size skips the presenter's stretch (and its first touch of the system
    // block, the viewport and scissor lines); one stretched for another size (a resize in flight) is put back first. A recomposed scene's packet
    // keeps what the first composition left, as it always has.
    const std::uint32_t frame_shape = (frame_template.width << 16) | frame_template.height;
    if (packet.convert_stretch.frame != 0u && packet.convert_stretch.frame != frame_shape) {
      thps::native_scene_draw::UndoConvertStretch(packet);
      ++g_convert_stretch.restored;
    }
    const bool converted = from_target && packet.convert_stretch.frame == frame_shape;
    packet.width = frame_template.width;
    packet.height = frame_template.height;
    packet.samples = frame_template.samples;
    packet.frame_id = 1;
    packet.resource_generation = 1;
    packet.draw_id = next_id++;
    if (converted) {
      ++g_convert_stretch.converted;
      if (REXCVAR_GET(native_convert_stretch) >= 2u) {
        ++g_convert_stretch.checked;
        if (!ConvertStretchMatches(packet, frame_template.width, frame_template.height)) ++g_convert_stretch.differ;
      }
    } else if (from_target) {
      StretchRt0ToFrame(packet, frame_template.width, frame_template.height);
      ++g_convert_stretch.presenter;
    }
    // Only the pass's first packet may initialise attachments; the scene draws load what the clear wrote.
    packet.initial_clear.reset();
    packet.initial_color.clear();
    packet.initial_depth.clear();
    packet.initial_clear_order = 0;
    // native_late_scene_chainless: with no chain op in the frame, a draw recorded after UI batches is late as well.
    const bool chainless_late = last_chain_op == SIZE_MAX && packet.ui_batches > 0 && packet.ui_position < 0 && new_scene &&
                                REXCVAR_GET(native_chain_late_scene_ui_order) && REXCVAR_GET(native_late_scene_chainless);
    if (chainless_late) ++chainless_late_count;
    if ((last_chain_op != SIZE_MAX && scene_index > last_chain_op) || chainless_late) {
      // native_chain_late_scene_ui_order: among the UI packets, at the title's place for it (a copy: a retained scene is composed again later).
      // Only in a present with a new scene: a retained scene composed again under a later present's UI (the loading thread's frames, which
      // carry the loading screen's text alone) has positions counted in another frame's UI list (the backdrop at 0 or 12 of the
      // same 12-packet layout from present to present, the tip text hidden in some), and goes under the whole UI as before.
      if (packet.ui_batches >= 0 && new_scene && REXCVAR_GET(native_chain_late_scene_ui_order)) {
        DrawPacket layered = packet;
        layered.ui_position = packet.ui_batches;
        // native_late_ui_monotonic: the late draws keep their draw order. CaptureInputs takes the UI list, then the scene; a late draw recorded
        // between the two belongs to this present's scene but counted against the next list (0 or so), and the sort put it under the draws
        // before it - the loading tip (a 1024x256 texture drawn last) under its own backdrop for a frame (the tip texture's hash the same
        // on every present), the wheel likewise.
        if (REXCVAR_GET(native_late_ui_monotonic)) {
          layered.ui_position = std::max(layered.ui_position, last_late_position);
          last_late_position = layered.ui_position;
        }
        late_positions.push_back(layered.ui_position);
        ui_layer.push_back(std::move(layered));
        ++late_in_ui;
        continue;
      }
      late.push_back(packet);
      continue;
    }
    first.push_back(&packet);
  }
  if (chainless_late_count != 0u) {
    static std::atomic<std::uint32_t> logged{0};
    const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 32u || (n & (n - 1u)) == 0u)
      REXLOG_INFO("native late scene chainless: present {} has no postfx chain; {} scene draws recorded after UI batches placed among the UI (#{})", g_presents,
                  chainless_late_count, n);
  }
  if (late_in_ui != 0u && !late_positions.empty()) {
    // native_late_retained_ui_order: where the late draws sat in the list this present composed.
    g_late_placed_list = g_ui_retained_present;
    g_late_placed_first = late_positions.front();
  }
  if (late_in_ui != 0u) {
    // place_layered walks ui_layer in ui_position order; the late draws joined it after the UI-walk packets of the scene before them.
    std::stable_sort(ui_layer.begin(), ui_layer.end(), [](const DrawPacket& a, const DrawPacket& b) { return a.ui_position < b.ui_position; });
    static std::atomic<std::uint32_t> logged{0};
    // Logged when the frame's layout changes (the late draws' positions and pairs, the UI packets), up to 24 times.
    std::string signature;
    for (const auto& p : ui_layer) signature += std::format("{}:{:08X} ", p.ui_position, std::uint32_t(p.vertex_shader.source_hash >> 32));
    signature += std::to_string(pass.size());
    static std::string last_signature;
    static std::mutex signature_mutex;
    bool changed = false;
    {
      std::lock_guard lock(signature_mutex);
      changed = signature != last_signature;
      if (changed) last_signature = signature;
    }
    static std::atomic<std::uint32_t> layout_lines{0};
    const bool every = REXCVAR_GET(native_late_ui_layout_log) != 0u &&
                       layout_lines.fetch_add(1, std::memory_order_relaxed) < REXCVAR_GET(native_late_ui_layout_log);
    if (every) {
      std::string ui;
      for (std::size_t i = 1; i < pass.size(); ++i)
      {
        // Each packet's screen bounds and the range of its vertices' alpha (ARGB at +16): a faded batch is drawn with alpha 0.
        const auto& v = pass[i].vertices;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        std::uint32_t a0 = 255u, a1 = 0u;
        for (std::size_t o = 0; o + 28u <= v.size(); o += 28u) {
          float px = 0.f, py = 0.f;
          std::uint32_t c = 0;
          std::memcpy(&px, v.data() + o, 4);
          std::memcpy(&py, v.data() + o + 4, 4);
          std::memcpy(&c, v.data() + o + 16, 4);
          x0 = std::min(x0, px); x1 = std::max(x1, px); y0 = std::min(y0, py); y1 = std::max(y1, py);
          a0 = std::min(a0, c >> 24); a1 = std::max(a1, c >> 24);
        }
        ui += std::format(" {}:{}v@{:08X}[{:.0f},{:.0f}..{:.0f},{:.0f} a{}-{} b{:08X}]", pass[i].ui_position, v.size(),
                          pass[i].textures.empty() ? 0u : pass[i].textures.front().guest_address, x0, y0, x1, y1, a0, a1,
                          std::uint32_t(pass[i].color_blend.source) << 8 | std::uint32_t(pass[i].color_blend.destination));
      }
      std::string late_targets;
      for (const auto& p : ui_layer) {
        if (p.attachment_target) late_targets += std::format(" {:08X}", p.attachment_target->surface);
        // The late draw's first texture: its shape, non-zero pixels and a content hash (the loading tip is a 1024x256 texture of its own).
        if (!p.textures.empty()) {
          const auto bytes = p.textures.front().bytes();
          std::uint64_t hash = 1469598103934665603ull, nonzero = 0;
          for (const std::uint8_t byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
          for (std::size_t i = 0; i + 3u < bytes.size(); i += 4u) nonzero += bytes[i] != 0u || bytes[i + 1u] != 0u || bytes[i + 2u] != 0u;
          late_targets += std::format("/{}x{}:nz{}:{:016X}", p.textures.front().width, p.textures.front().height, nonzero, hash);
        }
      }
      REXLOG_INFO("native late ui layout: present {} new_scene {} late {} [{}] targets{} ui{}", g_presents, new_scene ? 1 : 0, late_in_ui, signature,
                  late_targets, ui);
    }
    if (changed && logged.fetch_add(1, std::memory_order_relaxed) < 24u) {
      std::string positions;
      for (const auto& p : ui_layer)
        positions += std::format("{}={:016X}/{:016X}/{}v ", p.ui_position, p.vertex_shader.source_hash, p.pixel_shader.source_hash, p.vertices.size());
      // The frame's UI packets (position, vertices, first texture's guest address and size), to tell which UI the late draws go over.
      std::string ui;
      for (std::size_t i = 1; i < pass.size(); ++i)
        ui += std::format(" {}:{}v@{:08X}/{}x{}", pass[i].ui_position, pass[i].vertices.size(),
                          pass[i].textures.empty() ? 0u : pass[i].textures.front().guest_address,
                          pass[i].textures.empty() ? 0u : pass[i].textures.front().width,
                          pass[i].textures.empty() ? 0u : pass[i].textures.front().height);
      positions += "| ui" + ui;
      REXLOG_INFO("native chain late scene: {} scene draws after the chain's last op placed among {} UI packets (ui positions {})", late_in_ui,
                  pass.size() > 0 ? pass.size() - 1 : 0, positions);
    }
  }
  if (!late.empty()) {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8u)
      REXLOG_INFO("native chain late scene: {} scene draws after the chain's last op (first {:016X}/{:016X}) drawn over the chain with the UI",
                  late.size(), late.front().vertex_shader.source_hash, late.front().pixel_shader.source_hash);
  }
  if (thps::native_scene_draw::ConvertStretchSetting() && ++g_convert_stretch.frames % 600u == 0u) {
    // Evidence that the converters' stretch engaged: `converted` carries the view's packets, `presenter` stays near 0 outside a
    // resize or a view change, and with native_convert_stretch=2 `differ` must be 0.
    REXLOG_INFO("native convert stretch: frames={} converted={} presenter={} restored={} checked={} differ={} (last 600 frames)", g_convert_stretch.frames,
                g_convert_stretch.converted, g_convert_stretch.presenter, g_convert_stretch.restored, g_convert_stretch.checked, g_convert_stretch.differ);
    g_convert_stretch = ConvertStretchCounts{g_convert_stretch.frames};
  }
  std::vector<DrawPacket> rest;
  std::size_t next_layered = 0;
  const auto place_layered = [&](std::int32_t before) {
    // The UI-walk scene packets drawn before the UI batch `before` (all that remain when it is INT32_MAX), in their own order.
    for (; next_layered < ui_layer.size() && ui_layer[next_layered].ui_position <= before; ++next_layered) {
      DrawPacket packet = std::move(ui_layer[next_layered]);
      packet.width = frame_template.width;
      packet.height = frame_template.height;
      packet.samples = frame_template.samples;
      packet.frame_id = 1;
      packet.resource_generation = 1;
      packet.attachment_target = identity;
      packet.draw_id = next_id++;
      packet.initial_clear.reset();
      packet.initial_color.clear();
      packet.initial_depth.clear();
      packet.initial_clear_order = 0;
      rest.push_back(std::move(packet));
    }
  };
  // native_chain_late_scene_ui_order: the packets after the frame's last UI batch (the presenter's own overlays: the pack notice) stay on top
  // of the late scene draws placed at the end of the UI.
  std::size_t last_batch = 0;
  if (late_in_ui != 0u)
    for (std::size_t i = 1; i < pass.size(); ++i)
      if (pass[i].ui_position >= 0) last_batch = i;
  for (std::size_t i = 1; i < pass.size(); ++i) {
    if (pass[i].ui_position >= 0) place_layered(pass[i].ui_position);
    else if (late_in_ui != 0u && last_batch != 0u && i > last_batch) place_layered(INT32_MAX);
    DrawPacket packet = pass[i];
    packet.width = frame_template.width;
    packet.height = frame_template.height;
    packet.samples = frame_template.samples;
    packet.frame_id = 1;
    packet.resource_generation = 1;
    packet.attachment_target = identity;
    packet.draw_id = next_id++;
    // A texture the title resolved a natively rendered pass into carries its content on the GPU (RenderSession::resolve_region); with no native texture for
    // that address yet, the packet would sample nothing, so it is dropped rather than refusing the whole pass.
    bool unresolved = false;
    for (const auto& texture : packet.textures)
      if (texture.guest_address != 0u && texture.bytes().empty() && !session.has_resolve_target(texture.guest_address)) unresolved = true;
    if (unresolved) {
      static std::atomic<std::uint32_t> dropped{0};
      if (dropped.fetch_add(1, std::memory_order_relaxed) < 8)
        REXLOG_INFO("native scene: UI packet draw {} samples a resolve destination with no fresh native texture (never written, or not written for several "
                    "passes), dropped",
                    packet.draw_id);
      continue;
    }
    rest.push_back(std::move(packet));
  }
  place_layered(INT32_MAX);
  // One pass: the clear, the scene, then the UI. A second, continuing pass is not needed, and its readback was the path the
  // captures could not trust (a scene present captured black with its UI missing).
  const std::size_t rest_count = rest.size() + late.size();
  for (auto& packet : late) first.push_back(&packet);   // native_chain_late_scene: over the chain's result, under the UI
  for (auto& packet : rest) first.push_back(&packet);   // the UI's packets are this composition's own copies
  TraceScenePairs(first, 1, first.size() - rest_count);
  try {
    const std::uint64_t skipped_before = session.performance().draws_skipped_shadow;
    // A draw that samples the frame's own depth (a translated fog: DrawPacket::native_depth_texture) needs the depth as it stood before it. The pass is
    // split there, as the replay tool does: everything before it renders with render_pass_for_fog, which snapshots the resolved depth, and the rest
    // continues the same attachments. Without the split that draw read the guest's never-written copy (zeros), and the fog covered the frame, the
    // sky with it, in a flat dark tone.
    // The split is at the depth fog (D29F793A3627368F/871053C761F556B8) when the frame has one, not at the first draw that samples depth:
    // CF63C4DAC689BAE8/1E237FE2F03436E4 samples it too and draws early (position 15 of 1032) when it is on screen, so the fog read a
    // snapshot of the first 14 draws and fogged everything nearer than them - the blue that took the frame at some camera rotations.
    // A sampler before the split has no snapshot and the backend skips it (logged); one after it shares the fog's.
    std::size_t depth_split = 0;
    for (std::size_t i = 1; i < first.size() - rest_count; ++i) {
      if (first[i]->native_depth_texture < 0) continue;
      if (depth_split == 0) depth_split = i;
      if (first[i]->vertex_shader.source_hash == 0xD29F793A3627368Full && first[i]->pixel_shader.source_hash == 0x871053C761F556B8ull) {
        depth_split = i;
        break;
      }
    }
    thps::native_renderer::Image image;
    if (!chain_at.empty() && resolves != nullptr && rest_count != 0 && thps::native_scene_draw::ChainOrdered()) {
      image = ComposeOrderedChain(session, scene, chain_at, *resolves, first, rest_count, depth_split, frame_template, *identity, readback);
      // Diagnostic (native_resolve_peek): the native texture a guest resolve address holds, read back every 60th chain frame (a stall), first
      // pixel logged - the native counterpart of native_peek_guest on the emulated path (the exposure history: 06084000).
      {
        static std::atomic<std::uint32_t> reached{0};
        if (reached.fetch_add(1, std::memory_order_relaxed) < 2u)
          REXLOG_INFO("native resolve peek: ordered chain composed (peek cvar {})", REXCVAR_GET(native_resolve_peek));
      }
      if (const std::uint32_t peek = REXCVAR_GET(native_resolve_peek); peek != 0u) {
        static std::uint64_t chain_frames = 0;
        if (chain_frames < 2u) REXLOG_INFO("native resolve peek: armed for {:08X}", peek);
        if (++chain_frames % 60u == 0u) {
          try {
            auto resolved = session.read_resolve_target(peek);
            if (resolved.rgba.empty()) resolved = session.read_exposure_history();
            if (resolved.rgba.size() < 4u) REXLOG_INFO("native resolve peek: frame={} {:08X} nothing to read", chain_frames, peek);
            if (resolved.rgba.size() >= 4u)
              REXLOG_INFO("native resolve peek: frame={} {:08X} {}x{} first pixel = {:02X}{:02X}{:02X}{:02X}", chain_frames, peek, resolved.width,
                          resolved.height, resolved.rgba[0], resolved.rgba[1], resolved.rgba[2], resolved.rgba[3]);
          } catch (const std::exception& error) {
            REXLOG_INFO("native resolve peek: frame={} {:08X} unavailable: {}", chain_frames, peek, error.what());
          }
        }
      }
    } else if (depth_split != 0) {
      // Measurement (native_fog_depth_probe): the prefix's own depth, read back once, so the depth the fog samples is a number.
      // Every 240th gameplay-sized split frame (over 200 packets), eight times: the loading frames' small scenes do not count.
      static std::atomic<std::uint32_t> split_frames{0};
      const std::uint32_t split_frame = first.size() > 200u ? split_frames.fetch_add(1, std::memory_order_relaxed) : 1u;
      const bool probe = REXCVAR_GET(native_fog_depth_probe) && split_frame % 240u == 0u && split_frame / 240u < 8u;
      const auto before = session.render_pass_for_fog(Refs(first, 0, depth_split), first[depth_split]->draw_id, 0, probe);
      if (probe) {
        double sum = 0;
        float lo = 1e9f, hi = -1e9f;
        std::size_t below = 0, unfogged = 0;
        for (const float d : before.depth) {
          sum += d;
          lo = std::min(lo, d);
          hi = std::max(hi, d);
          below += d < 0.999f;
          unfogged += d < 0.99976f;  // the fog's alpha saturates above this depth (0.6 / (10 - 9.9996 d) / 250 >= 1)
        }
        REXLOG_INFO("native fog depth probe: frame {} split at index {} (draw {}) of {}, {} depth samples, min={:.6f} max={:.6f} mean={:.6f}, below 0.999: {}, "
                    "below fog saturation: {}",
                    split_frame, depth_split, first[depth_split]->draw_id, first.size(), before.depth.size(), lo, hi,
                    before.depth.empty() ? 0.0 : sum / double(before.depth.size()), below, unfogged);
      }
      const auto tail = Refs(first, depth_split, first.size() - depth_split);
      image = readback ? session.render_pass(tail, true) : session.render_pass_gpu_only(tail, true);
    } else {
      image = readback ? session.render_pass(Refs(first, 0, first.size())) : session.render_pass_gpu_only(Refs(first, 0, first.size()));
    }
    TraceSceneStructure(session, shadow_passes, first.size() - 1 - rest_count, skipped_before);
    static std::atomic<std::uint32_t> composed{0};
    if (composed.fetch_add(1, std::memory_order_relaxed) < 4)
      REXLOG_INFO("native scene: composed RT0 with {} scene draws and {} UI packets over it", first.size() - 1 - rest_count, rest_count);
    return image;
  } catch (const std::exception& error) {
    if (thps::native_renderer::DeviceLost()) {
      // The pass that hung is this one: name it once and let the caller stop presenting.
      NoteDeviceLost(error, first);
      throw;
    }
    static std::atomic<std::uint32_t> refused{0};
    if (refused.fetch_add(1, std::memory_order_relaxed) < 8)
      REXLOG_WARN("native scene: frame refused, presenting the UI-only composition: {}", error.what());
    RecoverFailedSession(session, error.what());
    return readback ? session.render_pass(std::span(pass.data(), pass.size())) : session.render_pass_gpu_only(std::span(pass.data(), pass.size()));
  }
}

// The ordered postfx chain (native_chain_ordered). The scene renders
// without the UI and is retained; the chain's ops then run in the title's order, interleaved with the frame's resolves: a run of ops into one
// target is one pass (into RT0: over the frame as it stands, render_pass_loaded; into the chain's own targets: a cleared pass at their guest
// size), and each resolve copies its source into the native texture of its destination address (out of RT0: the full-resolution frame,
// stretched over a frame-sized texture). The UI is the last pass, over the frame the chain left.
thps::native_renderer::Image ComposeOrderedChain(thps::native_renderer::RenderSession& session, const thps::native_scene_draw::SceneFrame& scene,
                                                 const std::vector<std::size_t>& chain_at,
                                                 const std::vector<thps::native_scene_draw::ResolveMarker>& resolves,
                                                 std::vector<thps::native_renderer::DrawPacket*>& first, std::size_t rest_count, std::size_t depth_split,
                                                 const thps::native_renderer::DrawPacket& frame_template,
                                                 const thps::native_renderer::DrawPacket::AttachmentTarget& identity, bool readback) {
  using thps::native_renderer::DrawPacket;
  static std::uint64_t next_key = 1ull << 48;
  const auto new_key = [] { return next_key += 4; };   // +1 is the depth render_pass_for_postfx retains beside the colour
  const std::size_t scene_end = first.size() - rest_count;
  // Draw identities continue the frame's: the execution ledger names every output by its draw, so the chain's passes follow the scene's.
  std::uint64_t next_id = 1;
  for (const auto* packet : first) next_id = std::max(next_id, packet->draw_id + 1);
  std::uint64_t rt0_key = new_key();
  std::size_t passes = 0, resolved = 0, skipped = 0;
  const auto step = [&](const char* what, std::uint32_t surface, std::size_t count, const auto& run) {
    // Which step refused, once each: the frame's refusal names only the backend's reason.
    try {
      run();
    } catch (const std::exception& error) {
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 12u)
        REXLOG_WARN("native chain: ordered {} into {:08X} ({} packets, pass {}) refused: {}", what, surface, count, passes, error.what());
      session.drop_queued_resolves();   // a refused pass must not leave its resolves for the next pass to record
      throw;
    }
  };
  struct SubmitBatch {
    thps::native_renderer::RenderSession& session;
    bool on;
    SubmitBatch(thps::native_renderer::RenderSession& s, bool enabled) : session(s), on(enabled) { if (on) session.begin_submit_batch(); }
    ~SubmitBatch() {
      if (!on) return;
      try { session.end_submit_batch(); } catch (...) {}   // a failed submit marks the session failed; the frame's own error is the one reported
    }
  } submit_batch(session, REXCVAR_GET(native_chain_batch_submit));
  // The chain's brightpass samples the scene's depth (the fog's snapshot mechanism): a frame with no fog split takes the snapshot before its last
  // scene packet, so the chain has one.
  if (depth_split == 0 && scene_end >= 3) depth_split = scene_end - 1;
  step("scene pass", identity.surface, scene_end, [&] {
    if (depth_split != 0 && depth_split < scene_end) {
      session.render_pass_for_fog(Refs(first, 0, depth_split), first[depth_split]->draw_id, 0, false);
      session.render_pass_for_postfx(Refs(first, depth_split, scene_end - depth_split), rt0_key, false, true);
    } else {
      session.render_pass_for_postfx(Refs(first, 0, scene_end), rt0_key, false);
    }
  });
  std::map<std::uint32_t, std::uint64_t> target_key;   // the last pass into each chain target, by its render target object
  std::vector<DrawPacket> segment;
  std::uint32_t segment_object = 0;
  bool segment_rt0 = false;
  // RT0's object, as the resolves name it: the target of a chain op that draws into the frame's own view.
  // native_chain_rt0_aliases: every object an op draws into RT0 through (the title binds a second surface object over RT0's EDRAM for its
  // depth blend in the frontend and tutorial chains); off, the last one only, as before.
  std::uint32_t rt0_object = 0;
  std::vector<std::uint32_t> rt0_aliases;
  for (const std::size_t at : chain_at)
    if (scene[at].attachment_target && *scene[at].attachment_target == identity) {
      rt0_object = scene[at].chain_target;
      if (std::find(rt0_aliases.begin(), rt0_aliases.end(), rt0_object) == rt0_aliases.end()) rt0_aliases.push_back(rt0_object);
    }
  if (!REXCVAR_GET(native_chain_rt0_aliases)) rt0_aliases.assign(rt0_object != 0u ? 1u : 0u, rt0_object);
  const auto from_rt0 = [&](std::uint32_t source) {
    return source != 0u && std::find(rt0_aliases.begin(), rt0_aliases.end(), source) != rt0_aliases.end();
  };
  {
    static std::atomic<std::uint32_t> logged{0};
    if (rt0_aliases.size() > 1u && logged.fetch_add(1, std::memory_order_relaxed) < 4u)
      REXLOG_INFO("native chain: {} objects draw into RT0 ({:08X} and {:08X}); resolves out of either read RT0 (native_chain_rt0_aliases)",
                  rt0_aliases.size(), rt0_aliases[0], rt0_aliases[1]);
  }
  const auto flush = [&] {
    if (segment.empty()) return;
    step(segment_rt0 ? "RT0 pass" : "target pass", segment_object, segment.size(), [&] {
    if (segment_rt0) {
      const std::uint64_t key = new_key();
      session.render_pass_loaded(std::span(segment.data(), segment.size()), rt0_key, false, key);
      rt0_key = key;
    } else {
      segment.front().initial_clear = DrawPacket::AttachmentClear{};
      const std::uint64_t key = new_key();
      session.render_pass_for_postfx(std::span(segment.data(), segment.size()), key, false);
      target_key[segment_object] = key;
    }
    });
    ++passes;
    segment.clear();
  };
  std::vector<std::uint64_t> skip_pixel;
  {
    const std::string list = REXCVAR_GET(native_chain_skip_pixel);
    for (std::size_t at = 0; at < list.size();) {
      const std::size_t end = std::min(list.find(',', at), list.size());
      if (end > at) skip_pixel.push_back(std::strtoull(list.substr(at, end - at).c_str(), nullptr, 16));
      at = end + 1;
    }
  }
  const auto add_op = [&](const DrawPacket& source) {
    if (std::find(skip_pixel.begin(), skip_pixel.end(), source.pixel_shader.source_hash) != skip_pixel.end()) return;
    const bool rt0 = source.attachment_target && *source.attachment_target == identity;
    if (!segment.empty() && source.chain_target != segment_object) flush();
    segment_object = source.chain_target;
    segment_rt0 = rt0;
    DrawPacket packet = source;
    if (rt0) {
      if (packet.width != frame_template.width || packet.height != frame_template.height)
        StretchRt0ToFrame(packet, frame_template.width, frame_template.height);
      packet.width = frame_template.width;
      packet.height = frame_template.height;
    }
    // Single-sampled: the pass is loaded from the retained (resolved) frame, and full-screen postfx draws have no edges to antialias. Its target is that
    // copy, not the guest's (multisampled) surface, whose word would contradict the sample count.
    if (rt0) {
      packet.samples = 1;
      packet.attachment_target.reset();
    }
    packet.frame_id = 1;
    packet.resource_generation = 1;
    packet.draw_id = next_id++;
    packet.initial_clear.reset();
    packet.initial_color.clear();
    packet.initial_depth.clear();
    packet.initial_clear_order = 0;
    segment.push_back(std::move(packet));
  };
  const auto resolve = [&](const thps::native_scene_draw::ResolveMarker& marker) {
    flush();
    if (from_rt0(marker.source)) {
      // Out of RT0: the frame is at the output's resolution, the title's rectangle in RT0's 1040x584.
      const float sx = float(frame_template.width) / 1040.f, sy = float(frame_template.height) / 584.f;
      std::array<std::int32_t, 4> rect = marker.rect;
      if (rect[0] >= 0 && rect[2] > rect[0])
        rect = {std::int32_t(std::lround(rect[0] * sx)), std::int32_t(std::lround(rect[1] * sy)), std::int32_t(std::lround(rect[2] * sx)),
                std::int32_t(std::lround(rect[3] * sy))};
      if (session.resolve_region(marker.fetch_base ? marker.fetch_base : marker.atlas_base, frame_template.width, frame_template.height, rect,
                                 rt0_key, true))
        ++resolved;
      return;
    }
    const auto found = target_key.find(marker.source);
    {
      // Diagnostic: every resolve marker of a few chain frames (late in the run: past the menus) - whether the chain performs the exposure pass's.
      static std::atomic<std::uint32_t> logged{0}, seen{0};
      if (seen.fetch_add(1, std::memory_order_relaxed) > 20000u && logged.fetch_add(1, std::memory_order_relaxed) < 120u)
        REXLOG_INFO("native chain resolve marker: index={} source={:08X} drawn={} {}x{} fetch_base={:08X} atlas_base={:08X} rect={},{},{},{}", marker.index, marker.source,
                    found != target_key.end(), marker.width, marker.height, marker.fetch_base, marker.atlas_base, marker.rect[0], marker.rect[1],
                    marker.rect[2], marker.rect[3]);
    }
    if (found == target_key.end() || marker.width == 0u || marker.height == 0u) {
      ++skipped;   // a resolve out of a target the chain did not draw (the inset's, a shadow cascade's)
      return;
    }
    // A full-size destination (1040x584, RT0's size) is also resolved out of RT0 at the frame's resolution: it keeps that one size, scaled into,
    // rather than being recreated at each resolve (two sizes a frame destroyed an image a pass in flight still sampled).
    const bool full_size = marker.width == 1040u && marker.height == 584u;
    if (session.resolve_region(marker.fetch_base ? marker.fetch_base : marker.atlas_base, full_size ? frame_template.width : marker.width,
                               full_size ? frame_template.height : marker.height, marker.rect, found->second, full_size))
      ++resolved;
  };
  // The destination size and the source rectangle a marker resolves with (out of RT0: the frame's resolution; a full-size destination:
  // frame-sized, scaled into).
  const auto resolve_shape = [&](const thps::native_scene_draw::ResolveMarker& marker, bool from_rt0, std::uint32_t* w, std::uint32_t* h,
                                 std::array<std::int32_t, 4>* rect, bool* scale) {
    *rect = marker.rect;
    if (from_rt0) {
      const float sx = float(frame_template.width) / 1040.f, sy = float(frame_template.height) / 584.f;
      if (rect->at(0) >= 0 && rect->at(2) > rect->at(0))
        *rect = {std::int32_t(std::lround((*rect)[0] * sx)), std::int32_t(std::lround((*rect)[1] * sy)), std::int32_t(std::lround((*rect)[2] * sx)),
                 std::int32_t(std::lround((*rect)[3] * sy))};
      *w = frame_template.width;
      *h = frame_template.height;
      *scale = true;
      return;
    }
    const bool full_size = marker.width == 1040u && marker.height == 584u;
    *w = full_size ? frame_template.width : marker.width;
    *h = full_size ? frame_template.height : marker.height;
    *scale = full_size;
  };
  std::size_t next_marker = 0, queued = 0;
  // The resolves that read the segment about to be rendered are recorded in that pass (queue_resolve): every marker from here up to the next
  // op whose source is the pending segment's target, then the pass. Any other resolve (out of a pass already submitted) goes on its own.
  const auto resolves_up_to = [&](std::size_t limit) {
    while (next_marker < resolves.size() && resolves[next_marker].index <= limit) {
      const auto& marker = resolves[next_marker];
      const bool from_pending = !segment.empty() && marker.source == segment_object;
      if (!from_pending) {
        resolve(marker);
        ++next_marker;
        continue;
      }
      for (; next_marker < resolves.size() && resolves[next_marker].index <= limit && resolves[next_marker].source == segment_object; ++next_marker) {
        const auto& m = resolves[next_marker];
        std::uint32_t w = 0, h = 0;
        std::array<std::int32_t, 4> rect{};
        bool scale = false;
        resolve_shape(m, segment_rt0, &w, &h, &rect, &scale);
        if (w <= 2u && h <= 2u) {
          // Diagnostic: the exposure pass's queued resolves (its 1x1 history and 2x2 downsample), for a while past the menus.
          static std::atomic<std::uint32_t> seen{0}, logged{0};
          if (seen.fetch_add(1, std::memory_order_relaxed) > 3000u && logged.fetch_add(1, std::memory_order_relaxed) < 40u)
            REXLOG_INFO("native chain small queued resolve: {:08X} {}x{} from {:08X} rect={},{},{},{}", m.fetch_base ? m.fetch_base : m.atlas_base, w, h,
                        m.source, rect[0], rect[1], rect[2], rect[3]);
        }
        session.queue_resolve(m.fetch_base ? m.fetch_base : m.atlas_base, w, h, rect, scale);
        ++queued;
        ++resolved;
      }
      flush();
    }
  };
  session.drop_queued_resolves();
  for (const std::size_t at : chain_at) {
    resolves_up_to(at);
    add_op(scene[at]);
  }
  resolves_up_to(std::numeric_limits<std::size_t>::max());
  flush();
  // The UI over the frame the chain left.
  std::vector<DrawPacket*> ui(first.begin() + std::ptrdiff_t(scene_end), first.end());
  first.resize(scene_end);
  for (auto* entry : ui) {
    auto& packet = *entry;
    packet.draw_id = next_id++;
    packet.samples = 1;   // over the loaded single-sampled frame, as the chain's RT0 passes
    packet.attachment_target.reset();
  }
  thps::native_renderer::Image image;
  step("UI pass", identity.surface, ui.size(), [&] { image = session.render_pass_loaded(Refs(ui, 0, ui.size()), rt0_key, readback, 0); });
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 6u)
    REXLOG_INFO("native chain: ordered - {} ops in {} passes, {} resolves copied ({} inside their pass), {} skipped, {} UI packets", chain_at.size(),
                passes, resolved, queued, skipped, ui.size());
  return image;
}

// The scene is retained the way the UI is (native_ui_retain_presents). The title draws its RT0 scene on some presents only, so
// composing only those presents made the window flicker between the scene and the UI over black. A present with no new scene
// composes the last one again, with the current UI. A scene older than native_scene_retain_presents presents is dropped.
REXCVAR_DEFINE_UINT32(native_scene_retain_presents, 300, "Native",
                      "Presents for which a scene is recomposed when the title draws no new RT0 scene (the window must not flicker).");
REXCVAR_DEFINE_UINT64(native_mark_capture_from, 0, "Native",
                      "First present a native_mark_capture_scene capture may use (skips the boot frames).");
REXCVAR_DEFINE_UINT32(native_mark_capture_every, 0, "Native",
                      "Capture every Nth present from native_mark_capture_from, up to native_mark_capture_max files. 0 is off.");
REXCVAR_DEFINE_UINT32(native_mark_capture_max, 8, "Native",
                      "Most files native_mark_capture_every writes in a run.");
REXCVAR_DEFINE_BOOL(native_mark_capture_scene, false, "Native",
                    "Capture a present with a new RT0 scene and live UI, and the present after it (two consecutive frames).");
REXCVAR_DEFINE_UINT32(native_mark_capture_at, 0, "Native",
                      "Capture presents N and N+1 (two consecutive frames), for checking that consecutive presents match. 0 is off.");
thps::native_scene_draw::SceneFrame g_scene_retained;
std::uint64_t g_scene_retained_present = 0;
std::vector<thps::native_scene_draw::ResolveMarker> g_scene_retained_resolves;
// The scene to compose is `scene` itself: a new one is the caller's, and the retained one is moved out of the store for a present that has no new
// scene. The caller moves it back after composing (the composition leaves it intact and composable again), so a scene is never copied.
// The retention windows count the presents the guest asked for, dropped ones included: they are about how long ago the title last drew something, and a dropped
// present is one more the title went without drawing it. Counting only the presents the presenter ran would stretch them when it is busy.
std::uint64_t RetentionClock() { return g_presents + g_light_presents_dropped.load(std::memory_order_relaxed); }

// Frees a finished scene's packets on a thread of its own. The presenter's `retain` phase was the previous scene's destruction - some
// 1,600 packets of vectors and shared payloads on a heavy view. Nothing reads them after this. Bounded: with
// two scenes already waiting, the presenter frees this one itself rather than let memory pile up.
void DiscardSceneOffThread(thps::native_scene_draw::SceneFrame&& packets) {
  if (packets.empty()) return;
  struct Discarder {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<thps::native_scene_draw::SceneFrame> pending;
    Discarder() {
      std::thread([this] {
        pthread_setname_np(pthread_self(), "thps-discard"); thps::native_runtime::AvoidWalkCore(); thps::native_runtime::BackgroundThread();
        for (;;) {
          thps::native_scene_draw::SceneFrame next;
          {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return !pending.empty(); });
            next = std::move(pending.front());
            pending.pop_front();
          }
          if (thps::native_renderer::packet_vector_recycle_setting()) thps::native_renderer::recycle_packet_vectors(next.owned());
        }
      }).detach();
    }
  };
  static Discarder* discarder = new Discarder();   // never destroyed: its thread outlives static destruction
  {
    std::lock_guard lock(discarder->mutex);
    if (discarder->pending.size() < 2) {
      discarder->pending.push_back(std::move(packets));
      discarder->ready.notify_one();
      return;
    }
  }
  thps::native_scene_draw::SceneFrame inline_discard = std::move(packets);
}

void RetainScene(thps::native_scene_draw::SceneFrame& scene, std::vector<thps::native_scene_draw::ResolveMarker>& resolves) {
  if (!scene.empty()) {
    DiscardSceneOffThread(std::move(g_scene_retained));
    g_scene_retained.clear();
    g_scene_retained_resolves = resolves;
    g_scene_retained_present = RetentionClock();
    thps::native_scene_draw::NoteFrame(true);
    return;
  }
  thps::native_scene_draw::NoteFrame(false);
  if (!g_scene_retained.empty() && RetentionClock() - g_scene_retained_present <= REXCVAR_GET(native_scene_retain_presents)) {
    scene = std::move(g_scene_retained);
    g_scene_retained.clear();
    resolves = g_scene_retained_resolves;
  } else {
    DiscardSceneOffThread(std::move(g_scene_retained));
    g_scene_retained.clear();
    g_scene_retained_resolves.clear();
  }
}

bool IsRootPlaceholder(const thps::native_renderer::TexturePacket& texture) {
  return texture.width == OutputWidth() && texture.height == OutputHeight() && texture.rgba.empty() && !texture.shared_rgba;
}
// The scene index of the last root resolve (how many scene packets were queued before it), or npos when the frame has none.
std::size_t RootCut(const std::vector<thps::native_scene_draw::ResolveMarker>& resolves, std::size_t scene_size) {
  std::size_t cut = std::string::npos;
  for (const auto& marker : resolves)
    if (marker.atlas_base == kRootSheetBase) cut = std::min(marker.index, scene_size);
  return cut;
}
// Removes the UI packets that sample the root, for a frame that has no root resolve to fill them from.
void DropRootPlaceholders(std::vector<thps::native_renderer::DrawPacket>& pass) {
  pass.erase(std::remove_if(pass.begin(), pass.end(),
                            [](const thps::native_renderer::DrawPacket& packet) {
                              for (const auto& texture : packet.textures)
                                if (IsRootPlaceholder(texture)) return true;
                              return false;
                            }),
             pass.end());
}
// The frame in two passes, split at the last root resolve. The scene before it is read back as the chain root the panels sample;
// then the rest of the scene and the UI continue onto the same target, so the frame is the title's composition up to that point,
// with the panels over it.
thps::native_renderer::Image ComposeRootSnapshotFrame(thps::native_renderer::RenderSession& session,
                                                       const thps::native_scene_draw::SceneFrame& scene, std::size_t cut,
                                                       std::vector<thps::native_renderer::DrawPacket> pass,
                                                       const thps::native_renderer::DrawPacket& frame_template, bool readback) {
  using thps::native_renderer::DrawPacket;
  const auto identity = scene.front().attachment_target;
  std::uint64_t next_id = 2;
  const auto place_scene = [&](std::size_t begin, std::size_t end, std::vector<DrawPacket>& out) {
    for (std::size_t i = begin; i < end; ++i) {
      DrawPacket packet = scene[i];
      if (!packet.attachment_target || !(*packet.attachment_target == *identity)) continue;
      thps::native_scene_draw::UndoConvertStretch(packet);   // this path stretches every packet itself (native_convert_stretch)
      packet.width = frame_template.width;
      packet.height = frame_template.height;
      packet.samples = frame_template.samples;
      packet.frame_id = 1;
      packet.resource_generation = 1;
      packet.draw_id = next_id++;
      constexpr float kRt0Width = 1040.f, kRt0Height = 584.f;
      const float scale_x = float(frame_template.width) / kRt0Width, scale_y = float(frame_template.height) / kRt0Height;
      packet.viewport[0] *= scale_x;
      packet.viewport[1] *= scale_y;
      packet.viewport[2] *= scale_x;
      packet.viewport[3] *= scale_y;
      packet.scissor = {int32_t(std::lround(packet.scissor[0] * scale_x)), int32_t(std::lround(packet.scissor[1] * scale_y)),
                        int32_t(std::lround(packet.scissor[2] * scale_x)), int32_t(std::lround(packet.scissor[3] * scale_y))};
      packet.initial_clear.reset();
      packet.initial_color.clear();
      packet.initial_depth.clear();
      packet.initial_clear_order = 0;
      out.push_back(std::move(packet));
    }
  };
  try {
    DrawPacket clear = frame_template;
    clear.frame_id = 1;
    clear.draw_id = 1;
    clear.resource_generation = 1;
    clear.attachment_target = identity;
    if (clear.initial_clear) clear.initial_clear->color[3] = 255;
    std::vector<DrawPacket> first;
    first.push_back(clear);
    place_scene(0, cut, first);
    // The UI packets, placed as the single-pass composition places them.
    std::vector<DrawPacket> rest;
    for (std::size_t i = 1; i < pass.size(); ++i) {
      DrawPacket packet = pass[i];
      packet.width = frame_template.width;
      packet.height = frame_template.height;
      packet.samples = frame_template.samples;
      packet.frame_id = 1;
      packet.resource_generation = 1;
      packet.attachment_target = identity;
      rest.push_back(std::move(packet));
    }
    // Pass one: the scene up to the root resolve, read back as the root. Pass two is the whole frame in one pass, as the single-pass
    // composition builds it, so no target has to continue from a readback (a continuation loaded nothing: intro frames went black).
    const thps::native_renderer::Image snapshot = session.render_pass(std::span(first.data(), first.size()));
    {
      // Measurement: how much of the root snapshot is non-zero, and one PNG of it per run in the marks directory.
      static std::atomic<std::uint32_t> dumped{0};
      std::size_t nonzero = 0;
      for (const std::uint8_t byte : snapshot.rgba) nonzero += byte != 0;
      if (dumped.fetch_add(1, std::memory_order_relaxed) < 3) {
        REXLOG_INFO("native root snapshot: {}x{} bytes={} nonzero={} prefix={} of {} packets", snapshot.width, snapshot.height,
                    snapshot.rgba.size(), nonzero, cut, scene.size());
        const std::string dir = REXCVAR_GET(native_mark_capture_dir);
        if (!dir.empty() && snapshot.rgba.size() == std::size_t(OutputWidth()) * OutputHeight() * 4u)
          thps::png::WritePngRgba(dir + "/root-snapshot-" + std::to_string(dumped.load()) + ".png", snapshot.rgba.data(),
                                  snapshot.width, snapshot.height);
      }
    }
    for (auto& packet : rest)
      for (auto& texture : packet.textures)
        if (IsRootPlaceholder(texture) && snapshot.rgba.size() == std::size_t(OutputWidth()) * OutputHeight() * 4u) {
          texture.rgba = snapshot.rgba;
          texture.mips.clear();
        }
    DropRootPlaceholders(rest);
    std::vector<DrawPacket> second;
    next_id = 2;
    second.push_back(clear);
    place_scene(0, scene.size(), second);
    for (auto& packet : rest) {
      packet.draw_id = next_id++;
      second.push_back(std::move(packet));
    }
    static std::atomic<std::uint32_t> composed{0};
    if (composed.fetch_add(1, std::memory_order_relaxed) < 4)
      REXLOG_INFO("native root snapshot: scene split at {} of {} packets, {} UI packets over it", cut, scene.size(), rest.size());
    return readback ? session.render_pass(std::span(second.data(), second.size()))
                    : session.render_pass_gpu_only(std::span(second.data(), second.size()));
  } catch (const std::exception& error) {
    static std::atomic<std::uint32_t> refused{0};
    if (refused.fetch_add(1, std::memory_order_relaxed) < 8)
      REXLOG_WARN("native root snapshot: frame refused, presenting the UI-only composition: {}", error.what());
    DropRootPlaceholders(pass);
    return readback ? session.render_pass(std::span(pass.data(), pass.size())) : session.render_pass_gpu_only(std::span(pass.data(), pass.size()));
  }
}

// The frame template (the bringup pair, the guest's clear colour) as a packet. False when the shaders are not beside the binary.
bool BuildBringupPacket(thps::native_renderer::DrawPacket& bootstrap) {
  using thps::native_renderer::DrawPacket;
  const auto vertex = LoadBringupShader("bringup.vert.spv");
  const auto pixel = LoadBringupShader("bringup.frag.spv");
  if (vertex.empty() || pixel.empty()) {
    REXLOG_ERROR("native presenter: bringup shaders not found beside the executable "
                 "(bringup.vert.spv / bringup.frag.spv) - run the thps_p8_native_bringup_shaders "
                 "target and ship the pair with the binary");
    return false;
  }
  bootstrap = DrawPacket{};
  bootstrap.abi = DrawPacket::Abi::scene_color_v1;
  bootstrap.frame_id = 1;
  bootstrap.draw_id = 1;
  bootstrap.resource_generation = 1;
  // The session takes its target size from the packets, so the bringup frame states one: the host output size (OutputWidth/Height - the
  // presentation surface once a swapchain exists, the title's 720p mode before); the presenter reads the target's real size back from the
  // completed frame, so a later frame at the surface's size needs nothing here to stay in step.
  const uint32_t kBringupWidth = OutputWidth(), kBringupHeight = OutputHeight();
  bootstrap.width = kBringupWidth;
  bootstrap.height = kBringupHeight;
  // `scene_color_v1` is rejected with "Unsupported color scene packet" unless samples == 2,
  // stride is 28 or 32, and there are no textures, constants, alpha test or blend - the backend
  // accepts exactly the shape the replay tool's bringup frame uses.
  bootstrap.samples = 2;
  bootstrap.stride = 28;
  bootstrap.viewport = {0.f, 0.f, float(kBringupWidth), float(kBringupHeight), 0.f, 1.f};
  bootstrap.scissor = {0, 0, int32_t(kBringupWidth), int32_t(kBringupHeight)};
  bootstrap.vertex_shader.spirv = vertex;
  bootstrap.pixel_shader.spirv = pixel;
  // The same covering triangle the replay tool's bringup uses, in the same layout (position, then a
  // constant colour that makes the frame visibly not-black).
  const float vertices[] = {2.f, 2.f, .5f, 1.f, 0.f, 0.f, 0.f, 3.f, 2.f, .5f, 1.f, 0.f, 0.f, 0.f,
                            2.f, 3.f, .5f, 1.f, 0.f, 0.f, 0.f};
  bootstrap.vertices.resize(sizeof(vertices));
  std::memcpy(bootstrap.vertices.data(), vertices, sizeof(vertices));
  // A clear, not a snapshot: `validate_packet` wants the per-pixel initial buffers *empty* when a
  // packet clears, and rejects a partial pair with "Incomplete initial attachments". The clear is what
  // makes this a frame the native path owns from the first pixel.
  bootstrap.initial_clear = DrawPacket::AttachmentClear{{12, 24, 40, 255}, 1.f, 0};
  bootstrap.indices = {0, 1, 2};
  // Step 2 slice 1: when the title-state bridge has recovered the guest's own clear, present *that* instead of the
  // covering triangle. The packet keeps its shaders because a pass validates its shader pair, but carries no geometry:
  // `validate_packet` imposes no non-empty-geometry rule, so a clear-only packet is a legitimate pass. If the backend
  // rejects it, the error is logged and the caller counts a skipped present rather than silently drawing a triangle.
  if (thps::guest_clear::HasColor()) {
    const std::uint32_t rgba = thps::guest_clear::Current();
    bootstrap.initial_clear = DrawPacket::AttachmentClear{
        {std::uint8_t(rgba >> 24), std::uint8_t(rgba >> 16), std::uint8_t(rgba >> 8), std::uint8_t(rgba)}, 1.f, 0};
    // A clear-only packet is rejected: `validate_packet` requires a valid vertex byte range, and an empty buffer fails
    // with "Invalid vertex byte range" - so the frame would never present. The fallback is a degenerate draw: one
    // vertex and three indices all pointing at it, which is a zero-area triangle. It satisfies the vertex and index
    // range checks and rasterises nothing, so the presented frame is the clear alone.
    bootstrap.vertices.resize(28);  // one vertex, the packet's stride
    bootstrap.indices = {0, 0, 0};
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
      REXLOG_INFO("native presenter: presenting the guest's own clear colour r={} g={} b={} a={}",
                  std::uint8_t(rgba >> 24), std::uint8_t(rgba >> 16), std::uint8_t(rgba >> 8),
                  std::uint8_t(rgba));
    }
  }
  return true;
}

// Per-present timing (native_present_timings, off by default): one CSV row a present, written by the presenter thread, so the frame drops seen while skating can be read as p50/p95/p99,
// as the worst spikes with their times, and by the phase that ate the time. The phases are the session's own counters (profile only, so this turns the profile on) taken as the delta
// across the present; "new" content is counted against what this process has composed before, which is how a spike is tied to what came into view (a pair seen for the first time, textures
// created, pipelines built). A 20-minute roam is thousands of presents; the file is the report's input, not the log.
REXCVAR_DEFINE_BOOL(native_texture_create_trace, false, "Native",
                    "Measurement: log each distinct texture the backend creates (shape, row bytes, format, payload bytes, shared snapshot) with a running count, so a texture that is re-created "
                    "every scene instead of reused is named rather than guessed at.");
REXCVAR_DEFINE_BOOL(native_pair_textures, false, "Native",
                    "Measurement: for each shader pair, the first time it is drawn, the hashes of the texture payloads it binds, so a family can be found by the texture it samples. Off by "
                    "default because hashing a payload is megabytes a bind; on, it runs once per pair (hashing every bind of every draw cost the Deck a second a present).");
REXCVAR_DEFINE_UINT32(native_capture_inset_frames, 0, "Native",
                       "Measurement: write the composed frame as a PNG on the first N presents whose scene carries a small render pass (a viewport far smaller than the frame - the pedestrian "
                       "inset). The written file is what the black area's rectangle is read from, not guessed from the draw list.");

REXCVAR_DEFINE_BOOL(native_draw_order_trace, false, "Native",
                    "Measurement: one compressed line a present with the frame's draw ORDER - runs of equal rectangles in the order the title drew them - marking every packet that carries an "
                    "attachment clear (C), writes depth (D) or tests depth (T). A clear inside the frame, or a full-frame rect after the inset's, is what a blacked-out main view is made of.");

REXCVAR_DEFINE_UINT32(native_record_dump, 0, "Native",
                      "Measurement (record sizing): write up to N heavy presents' converted records, one fixed 192-byte row a draw (state, texture, index, vertex "
                      "and constant hashes, sizes, flags), to native_record_dump_file, for offline analysis: how many draws could merge, carry over or be culled, and each "
                      "record's working set. Presents of at least native_record_dump_min_draws draws, in bursts of native_record_dump_burst consecutive ones every "
                      "native_record_dump_every such presents. Hashes contents (once a buffer a present), so a dumped present is slow. 0 = off.");
REXCVAR_DEFINE_UINT32(native_record_dump_min_draws, 2000, "Native", "native_record_dump: the fewest draws a dumped present has.");
REXCVAR_DEFINE_UINT32(native_record_dump_burst, 4, "Native", "native_record_dump: consecutive qualifying presents dumped per burst.");
REXCVAR_DEFINE_UINT32(native_record_dump_every, 120, "Native", "native_record_dump: a burst starts every N qualifying presents.");
REXCVAR_DEFINE_STRING(native_record_dump_file, "", "Native", "Where native_record_dump writes (empty: record-dump.bin beside the log).");

REXCVAR_DEFINE_BOOL(native_draw_rect_census, false, "Native",
                    "Measurement: count the scene's draws by the rectangle they are drawn with - viewport and scissor - and by their camera constants (ndc scale/offset and the first vertex "
                    "constant rows), every 240 presents. This is what tells a second view (a small top-left viewport over the same RT0) from a whole-frame view: a black main view with the inset "
                    "drawn means the draws carry the inset's rectangle.");

REXCVAR_DEFINE_UINT32(native_vblank_display_lock, 0, "Native",
                      "Slew the guest's vblank grid (the DPC thread) so the window step starts this many microseconds before the display flip "
                      "that shows it: window stalls are FIFO back-pressure when a present lands within a refresh "
                      "of the previous one, and the DPC's phase against the display is otherwise whatever the run started with. Needs "
                      "VK_KHR_present_wait (present ids and a waiter thread time each present's display). At most 20 us a tick (1.2 ms/s); "
                      "frames and their order are unchanged. 0 off; 8000 is mid-refresh");
REXCVAR_DEFINE_BOOL(native_clothing_vertex_dump, false, "Native",
                    "With native_clothing_draw_log: write each clothing receiver draw's vertex bytes during a report-pack burst into the pack's "
                    "clothing-vb/ folder (vb-<present>-<n>-idx<indices>.bin).");
REXCVAR_DEFINE_BOOL(native_clothing_draw_log, false, "Native",
                    "Measurement (skater clothing flicker): one line per clothing receiver draw (pixel 737360ED) as a pass records it - hashes "
                    "of its vertex bytes, constants, fetch words and textures and the frame's cascades - and, for each report-pack burst present, "
                    "the title frame it composed.");
REXCVAR_DEFINE_BOOL(native_clothing_bind_log, false, "Native",
                    "Measurement (skater clothing flicker): during a report-pack burst, one line per clothing receiver draw (pixel 737360ED) with "
                    "the descriptor set it binds, what that set holds and the images it meant to bind, and after each burst present a check of "
                    "the ring bytes and every bound image's GPU bytes against the packet's (mismatching images go into the pack's frames/).");
REXCVAR_DEFINE_UINT32(native_renderdoc_frames, 0, "Native",
                      "Measurement: when the process runs under RenderDoc's capture layer (a user-local release: ENABLE_VULKAN_RENDERDOC_CAPTURE=1 "
                      "with its implicit layer on the loader path), each report pack also triggers a RenderDoc capture of the next N frames, "
                      "written into the pack's folder (rdoc_capture...). 0 = off; without the layer loaded it only logs that it is absent.");
REXCVAR_DEFINE_BOOL(native_present_ready_per_image, true, "Native",
                    "The window present's blit signals, and the present waits on, a semaphore of the acquired swapchain image's own (one per "
                    "image, reused when that image is acquired again) instead of a pair from a ring of the last four presents, which "
                    "Khronos validation reports as signalling a semaphore whose earlier present is still pending "
                    "(VUID-vkQueueSubmit-pSignalSemaphores-00067). No added wait or queued frame.");
REXCVAR_DEFINE_BOOL(native_present_shown_log, false, "Native",
                    "Measurement (needs VK_KHR_present_wait): write shown.csv beside native_present_timings_file - per timed present, the "
                    "window step's start and when vkWaitForPresentKHR reported it shown (epoch ms), for a displayed-frame count");
REXCVAR_DEFINE_BOOL(native_window_timing, false, "Native",
                    "Measurement (needs native_present_timings): present.csv also splits window_ms into xsync_ms (the XSync before the "
                    "acquire), acquire_ms (vkAcquireNextImageKHR), blit_submit_ms (the blit's recording and vkQueueSubmit) and queue_present_ms "
                    "(vkQueuePresentKHR).");
REXCVAR_DEFINE_BOOL(native_present_timings, false, "Native",
                    "Write one CSV row per present with the frame's total time, its take/compose/window split, the pass's phase timers, and how many pairs/textures/pipelines were new that "
                    "frame (native_present_timings_file). Turns the session profile on.");
REXCVAR_DEFINE_BOOL(native_ab_alternate, false, "Native",
                    "With native_present_timings: the session's experiment (RenderSession::set_experiment) alternates on/off in blocks of 64 presents, "
                    "and the CSV's ab column says which, so one run compares both at the same views.");
REXCVAR_DEFINE_STRING(native_present_timings_file, "", "Native", "Where native_present_timings writes its CSV (empty: native_present_timings-<pid>.csv beside the log).");

struct PresentTimings {
  bool on = false;
  std::chrono::steady_clock::time_point started{};
  std::uint64_t take0 = 0, compose0 = 0, window0 = 0;
  thps::native_renderer::WindowPresentSplit split0{};   // native_window_timing
  std::uint64_t epoch_ms = 0;
  thps::native_renderer::RenderPerformance perf0{};
  std::uint64_t scene_draws = 0, pairs_total = 0, pairs_new = 0, textures_new = 0, pipelines_new = 0, misses = 0;
  std::string new_pairs;
  std::uint64_t present = 0;
  int ab = -1;   // native_ab_alternate: 1 when this present ran with the experiment on, 0 off, -1 not alternating
  // The presenter thread's minor page faults across the present (a heavy present faulting more than ~50-100 times is fresh pages under
  // its per-pass tables, which native_pass_scratch_reuse removes). The pass helpers' faults are their own.
  long minflt0 = 0;
  static long ThreadMinorFaults() {
    rusage usage{};
    return ::getrusage(RUSAGE_THREAD, &usage) == 0 ? usage.ru_minflt : 0;
  }

  // The present being timed, while RunPresent runs on the presenter thread (the scene is converted inside SubmitBringupPass, which this reaches through it).
  static inline PresentTimings* current = nullptr;

  PresentTimings() {
    on = REXCVAR_GET(native_present_timings);
    if (!on) return;
    current = this;
    started = std::chrono::steady_clock::now();
    epoch_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    take0 = g_t_take_ns;
    compose0 = g_t_compose_ns;
    window0 = g_t_window_ns;
    split0 = thps::native_renderer::window_present_split();
    present = g_presents;
    // native_ab_alternate: the experiment alternates in blocks of 64 presents, so one run compares both at the same views. Not per present:
    // consecutive presents alternate in cost by themselves.
    if (g_session && REXCVAR_GET(native_ab_alternate)) {
      ab = int((present >> 6) & 1u);
      g_session->set_experiment(ab == 1);
    }
    if (g_session) perf0 = g_session->performance();
    minflt0 = ThreadMinorFaults();
  }
  // The scene this present composed: its pair set, against every pair this process has composed before.
  void NoteScene(const thps::native_scene_draw::SceneFrame& scene) {
    if (!on) return;
    static std::unordered_set<std::uint64_t> seen;
    scene_draws = scene.size();
    for (const auto& packet : scene) {
      const std::uint64_t v = packet.vertex_shader.source_hash, p = packet.pixel_shader.source_hash;
      const std::uint64_t key = v * 0x100000001B3ull ^ p;
      if (seen.insert(key).second) {
        ++pairs_new;
        if (pairs_new <= 3) new_pairs += (new_pairs.empty() ? "" : " ") + std::format("{:016X}/{:016X}", v, p);
      }
    }
    pairs_total = scene.size();
  }
  void Write() {
    const auto ms = [](std::uint64_t ns) { return double(ns) / 1.0e6; };
    thps::native_renderer::RenderPerformance now{};
    if (g_session) now = g_session->performance();
    const auto total = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count();
    textures_new = now.textures_created - perf0.textures_created;
    pipelines_new = now.pipeline_creations - perf0.pipeline_creations;
    misses = now.pipeline_cache_misses - perf0.pipeline_cache_misses;
    static std::FILE* file = nullptr;
    if (file == nullptr) {
      std::string path = REXCVAR_GET(native_present_timings_file);
      if (path.empty()) path = "native_present_timings-" + std::to_string(::getpid()) + ".csv";
      file = thps::async_io::OpenForWrite(path.c_str(), REXCVAR_GET(native_async_measure_io));
      if (file == nullptr) return;
      // One header line: the window split's and the descriptor trace's columns (a second header line would break DictReader) are
      // appended before it is written (an async stream cannot seek back over the line's end).
      std::string header =
          "present,epoch_ms,total_ms,take_ms,compose_ms,window_ms,scene_draws,pairs_new,textures_new,pipelines_new,pipeline_misses,"
          "fence_ms,validate_ms,targets_ms,tex_create_ms,tex_upload_ms,descriptors_ms,pipeline_ms,setup_ms,copy_ms,readback_ms,teardown_ms,"
          "buffers_ms,record_ms,submit_ms,ab,new_pairs,vertex_kb,block_kb,classify_ms,declared_ms,arena_copy_ms,lean_ms,minflt,"
          "tail_wait_ms,tail_arrive_ms,tail_done_ms,tail_assemble_ms,tail_helped,tail_held,tail_held_conv_ms,tail_last8_conv_ms,"
          "tail_last_after_ms";
      if (REXCVAR_GET(native_window_timing)) header += ",xsync_ms,acquire_ms,blit_submit_ms,queue_present_ms";
      if (REXCVAR_GET(native_descriptor_trace))
        header += ",ds_pool_ms,ds_alloc_ms,ds_update_ms,ds_view_ms,ds_image_ms,ds_block_ms,ds_pool_flt,ds_alloc_flt,ds_update_flt,ds_view_flt,"
                  "ds_image_flt,ds_block_flt,ds_pool_n,ds_alloc_n,ds_update_n,ds_view_n,ds_image_n,ds_block_n";
      header += '\n';
      std::fputs(header.c_str(), file);
    }
    std::fprintf(file,
                 "%llu,%llu,%.3f,%.3f,%.3f,%.3f,%llu,%llu,%llu,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%s,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%ld",
                 (unsigned long long)present, (unsigned long long)epoch_ms, ms(std::uint64_t(total)),
                 ms(g_t_take_ns - take0), ms(g_t_compose_ns - compose0), ms(g_t_window_ns - window0),
                 (unsigned long long)scene_draws, (unsigned long long)pairs_new, (unsigned long long)textures_new,
                 (unsigned long long)pipelines_new, (unsigned long long)misses,
                 ms(now.fence_wait_ns - perf0.fence_wait_ns), ms(now.t_validate - perf0.t_validate), ms(now.t_targets - perf0.t_targets),
                 ms(now.t_texture_create - perf0.t_texture_create), ms(now.t_texture_upload - perf0.t_texture_upload),
                 ms(now.t_descriptors - perf0.t_descriptors), ms(now.t_pipeline - perf0.t_pipeline), ms(now.t_setup - perf0.t_setup),
                 ms(now.t_copy_cmds - perf0.t_copy_cmds), ms(now.t_readback - perf0.t_readback), ms(now.t_teardown - perf0.t_teardown),
                 ms(now.t_buffers - perf0.t_buffers), ms(now.t_record - perf0.t_record), ms(now.t_submit - perf0.t_submit), ab,
                 new_pairs.c_str(), (unsigned long long)((now.vertex_bytes - perf0.vertex_bytes) >> 10),
                 (unsigned long long)((now.block_bytes - perf0.block_bytes) >> 10), ms(now.t_classify - perf0.t_classify),
                 ms(now.t_declared - perf0.t_declared), ms(now.t_arena_copy - perf0.t_arena_copy), ms(now.t_lean - perf0.t_lean),
                 ThreadMinorFaults() - minflt0);
    // native_stream_tail_async=1: the tail of the frame this present converted (zeros without one; tail_assemble_ms is written for every frame).
    const thps::native_scene_draw::TailFrameTiming tail = thps::native_scene_draw::TakeTailFrameTiming();
    std::fprintf(file, ",%.3f,%.3f,%.3f,%.3f,%u,%u,%.3f,%.3f,%.3f", tail.wait_ms, tail.arrive_ms, tail.done_ms, tail.assemble_ms, tail.helped,
                 tail.held, tail.held_conv_ms, tail.last8_conv_ms, tail.last_after_ms);
    if (REXCVAR_GET(native_window_timing)) {
      const auto split = thps::native_renderer::window_present_split();
      std::fprintf(file, ",%.3f,%.3f,%.3f,%.3f", ms(split.xsync_ns - split0.xsync_ns), ms(split.acquire_ns - split0.acquire_ns),
                   ms(split.build_ns - split0.build_ns), ms(split.present_ns - split0.present_ns));
    }
    if (REXCVAR_GET(native_descriptor_trace)) {
      auto& trace = thps::native_renderer::descriptor_trace();
      static std::uint64_t last[3][thps::native_renderer::DescriptorTrace::parts] = {};
      std::uint64_t now_v[3][thps::native_renderer::DescriptorTrace::parts];
      for (int k = 0; k < thps::native_renderer::DescriptorTrace::parts; ++k) {
        now_v[0][k] = trace.ns[k].load(std::memory_order_relaxed);
        now_v[1][k] = trace.faults[k].load(std::memory_order_relaxed);
        now_v[2][k] = trace.calls[k].load(std::memory_order_relaxed);
      }
      for (int k = 0; k < thps::native_renderer::DescriptorTrace::parts; ++k) std::fprintf(file, ",%.3f", ms(now_v[0][k] - last[0][k]));
      for (int j = 1; j < 3; ++j)
        for (int k = 0; k < thps::native_renderer::DescriptorTrace::parts; ++k) std::fprintf(file, ",%llu", (unsigned long long)(now_v[j][k] - last[j][k]));
      std::memcpy(last, now_v, sizeof last);
    }
    std::fputc('\n', file);
    if (present % 32u == 0u) std::fflush(file);
  }
  ~PresentTimings() {
    if (current == this) current = nullptr;
    if (on) Write();
  }
};

// Everything a present takes from the guest, captured on the guest's own thread at the present. The UI packets are built from guest memory (the font sheet and the
// menu art), the scene batch prepares the draws' textures from guest memory, and the flags read guest-side state; after this the presenter needs nothing live from the
// guest, so the rest of the present can run on another thread while the guest starts its next frame (native_async_present).
struct PresentInputs {
  thps::native_renderer::DrawPacket bootstrap;
  bool bootstrap_ok = false;
  std::vector<thps::native_renderer::DrawPacket> ui_packets;
  thps::native_scene_draw::SceneBatchPtr batch;
  std::vector<thps::native_renderer::DrawPacket> chain;
  bool scene_queued = false;
  bool has_clear = false;
  std::uint32_t clear_state = 0;
};

PresentInputs CaptureInputs() {
  PresentInputs inputs;
  inputs.bootstrap_ok = BuildBringupPacket(inputs.bootstrap);
  if (!inputs.bootstrap_ok) return inputs;
  inputs.has_clear = thps::guest_clear::HasColor();
  inputs.clear_state = inputs.has_clear ? thps::guest_clear::Current() : 0u;
  // Build this frame's packets *first*. Computing want_pixels from a flag set by the previous frame meant the UI pass was
  // skipped on the very frames the gate selected, so no "one pass" line was ever logged and the capture wrote a
  // bootstrap-only target with no clear - eight fully transparent PNGs.
  const auto ui_started = std::chrono::steady_clock::now();
  if (REXCVAR_GET(native_ui_pass)) {
    auto* build_runtime = rex::Runtime::instance();
    auto* build_memory = build_runtime != nullptr ? build_runtime->memory() : nullptr;
    if (build_memory != nullptr) {
      // The menu art first, so it sits behind the text; then the title's UI batches. Draw ids are renumbered over the whole list.
      inputs.ui_packets = BuildMenuArtPackets(build_memory, inputs.bootstrap);
      auto text = BuildUiPackets(build_memory, inputs.bootstrap);
      for (auto& packet : text) inputs.ui_packets.push_back(std::move(packet));
      for (std::size_t i = 0; i < inputs.ui_packets.size(); ++i) inputs.ui_packets[i].draw_id = 2 + i;
    }
  }
  const auto ui_ended = std::chrono::steady_clock::now();
  thps::tail_timing::g_ui_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(ui_ended - ui_started).count()),
                                       std::memory_order_relaxed);
  inputs.scene_queued = thps::native_scene_draw::SceneQueued();
  inputs.batch = thps::native_scene_draw::BeginFrame();
  thps::tail_timing::g_begin_ns.fetch_add(
      std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - ui_ended).count()), std::memory_order_relaxed);
  if (REXCVAR_GET(native_scene_path)) {
    const auto chain_started = std::chrono::steady_clock::now();
    inputs.chain = thps::native_scene_draw::TakeChain();
    thps::tail_timing::g_chain_ns.fetch_add(
        std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - chain_started).count()),
        std::memory_order_relaxed);
  }
  return inputs;
}

// UI packets the backend refused at arrival (DropRefusedUiPackets), for the run.
std::atomic<std::uint64_t> g_ui_packets_refused{0};

REXCVAR_DEFINE_BOOL(native_frame_trace_on_inset, false, "Native",
                    "Measurement: trace the first frame after a small colour pass appears (the pedestrian inset), so the inset's own draws and the view's quad are read from the title's calls instead "
                    "of guessed from the composed image.");

REXCVAR_DEFINE_BOOL(native_inset_quad_census, false, "Native",
                    "Measurement: log the draws of the frame's view that sample a small target - the quad the title composites its picture-in-picture inset with - with the rectangle it is drawn at and its "
                    "first vertices, so a misplaced or mirrored inset is read from the draw rather than guessed at.");

// The inset quad census (native_inset_quad_census): every view draw that samples a small target, said once per distinct shape.
void LogInsetQuads(const thps::native_scene_draw::SceneFrame& scene) {
  static std::mutex mutex;
  static std::map<std::string, std::uint64_t> seen;
  std::lock_guard lock(mutex);
  for (const auto& packet : scene) {
    if (IsDepthScenePacket(packet)) continue;
    for (std::size_t i = 0; i < packet.textures.size(); ++i) {
      const auto& texture = packet.textures[i];
      if (texture.width < 256u || texture.width > 768u || texture.height < 128u || texture.height > 512u) continue;
      // The first three vertices' first four words as big-endian floats: what the guest's vertex program reads, before any transform.
      const auto word_be = [&](std::size_t vertex, std::size_t channel) {
        const std::size_t at = vertex * packet.stride + channel * 4u;
        if (at + 4u > packet.vertices.size()) return 0.f;
        const std::uint32_t bits = (std::uint32_t(packet.vertices[at]) << 24) | (std::uint32_t(packet.vertices[at + 1]) << 16) |
                                   (std::uint32_t(packet.vertices[at + 2]) << 8) | packet.vertices[at + 3];
        float value = 0.f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
      };
      char key[400];
      std::snprintf(key, sizeof key,
                    "vp=(%.0f,%.0f %.0fx%.0f) sc=(%d,%d..%d,%d) %ux%u tex=%ux%u slot=%zu stride=%u vertices=%zu abi=%u clip=%s "
                    "v0=(%.1f,%.1f,%.1f,%.1f) v1=(%.1f,%.1f,%.1f,%.1f) v2=(%.1f,%.1f,%.1f,%.1f)",
                    packet.viewport[0], packet.viewport[1], packet.viewport[2], packet.viewport[3], packet.scissor[0], packet.scissor[1],
                    packet.scissor[2], packet.scissor[3], packet.width, packet.height, texture.width, texture.height, i, packet.stride,
                    packet.vertices.size() / std::max<uint32_t>(packet.stride, 1u), static_cast<unsigned>(packet.abi),
                    packet.vertices.empty() ? "unknown" : (packet.vertices.size() >= 20u && packet.vertices[19] < 0x40 ? "no" : "yes"),
                    word_be(0, 0), word_be(0, 1), word_be(0, 2), word_be(0, 3), word_be(1, 0), word_be(1, 1), word_be(1, 2), word_be(1, 3),
                    word_be(2, 0), word_be(2, 1), word_be(2, 2), word_be(2, 3));
      if (seen.try_emplace(key, g_presents).second)
        REXLOG_INFO("native inset quad: present={} {}", g_presents, key);
    }
  }
}

// Per-rectangle draw census (native_draw_rect_census): which rectangles the frame's draws use, and with which camera constants, every 240 presents.
void LogDrawRectCensus(const thps::native_scene_draw::SceneFrame& scene) {
  struct Row {
    std::uint64_t draws = 0, first_present = 0, last_present = 0;
    std::string rect;
  };
  static std::mutex mutex;
  static std::map<std::string, Row> rows;
  static std::uint64_t present_mark = 0;
  std::lock_guard lock(mutex);
  for (const auto& packet : scene) {
    char key[256];
    const auto& v = packet.viewport;
    const auto& s = packet.scissor;
    const auto target = packet.attachment_target.value_or(thps::native_renderer::DrawPacket::AttachmentTarget{});
    std::snprintf(key, sizeof key, "vp=(%.0f,%.0f %.0fx%.0f) sc=(%d,%d..%d,%d) w=%ux%u t=(%08X/%08X/%08X)%s", v[0], v[1], v[2], v[3], s[0], s[1], s[2], s[3],
                  packet.width, packet.height, target.surface, target.color, target.depth, IsDepthScenePacket(packet) ? " depth" : "");
    Row& row = rows[std::string(key)];
    if (row.draws == 0) row.first_present = g_presents;
    row.draws++;
    row.last_present = g_presents;
  }
  if (++present_mark % 240u != 0u) return;
  REXLOG_INFO("native draw rect census: present={} distinct rectangles={}", g_presents, rows.size());
  std::vector<std::pair<std::uint64_t, std::string>> top;
  for (const auto& [key, row] : rows) top.emplace_back(row.draws, key + "  draws=" + std::to_string(row.draws) + " presents=" + std::to_string(row.first_present) + ".." +
                                                                              std::to_string(row.last_present));
  std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (std::size_t i = 0; i < top.size() && i < 8; ++i) REXLOG_INFO("native draw rect: {}", top[i].second);
  rows.clear();
}

// Record dump (native_record_dump): one fixed row a converted draw, for offline sizing of structural cuts. Hashes are XXH3 of the
// field's bytes; buffers reached through a pointer (vertex parts, index views, texture payloads, fetch blocks) are hashed once a present per pointer.
// Layout (little endian): file header "THP8RDMP" u32 version u32 row_bytes u32 sizeof(DrawPacket) u32 sizeof(TexturePacket);
// per present "PRES" u32 present u32 draws u64 steady_ns, then `draws` rows of RecordDumpRow.
struct RecordDumpRow {
  std::uint64_t vs, ps, pass, state, tex, tex_ptr, idx, idx_ptr, vtx, vtx_ptr, vconst, pconst, sys, fetch, ctrl, rect;   // 16 x 8 = 128
  std::uint32_t ordinal, abi, index_count, vertex_bytes;
  std::uint32_t n_vconst, n_pconst, n_sys, n_tex;
  std::uint32_t tex_bytes, lean_blocks, highest_index, flags;
  std::uint32_t indices_owned, fetch_words, vertices_owned, lean_decline;   // 16 x 4 = 64
};
static_assert(sizeof(RecordDumpRow) == 192);
void DumpRecords(const thps::native_scene_draw::SceneFrame& scene) {
  static std::uint64_t qualifying = 0;
  static std::uint32_t written = 0;
  static std::FILE* file = nullptr;
  static std::FILE* fetch_file = nullptr;   // record-dump-fetch.bin: "THP8RDFB", then (u64 fetch hash, u32 words, words) once per hash
  static std::unordered_set<std::uint64_t> fetch_seen;
  if (written >= REXCVAR_GET(native_record_dump) || scene.size() < REXCVAR_GET(native_record_dump_min_draws)) return;
  const std::uint32_t every = std::max<std::uint32_t>(1u, REXCVAR_GET(native_record_dump_every));
  const std::uint64_t q = qualifying++;
  if (q % every >= REXCVAR_GET(native_record_dump_burst)) return;
  using Packet = thps::native_renderer::DrawPacket;
  if (file == nullptr) {
    std::string path = REXCVAR_GET(native_record_dump_file);
    if (path.empty()) {
      const std::string log = REXCVAR_QUERY(std::string, log_file);
      const auto slash = log.find_last_of('/');
      path = (slash == std::string::npos ? std::string() : log.substr(0, slash + 1)) + "record-dump.bin";
    }
    file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
      REXLOG_WARN("native record dump: cannot open {}", path);
      written = UINT32_MAX;
      return;
    }
    const std::uint32_t header[4] = {1u, std::uint32_t(sizeof(RecordDumpRow)), std::uint32_t(sizeof(Packet)), std::uint32_t(sizeof(thps::native_renderer::TexturePacket))};
    std::fwrite("THP8RDMP", 1, 8, file);
    std::fwrite(header, sizeof header, 1, file);
    const auto dot = path.find_last_of('.');
    const std::string fetch_path = (dot == std::string::npos ? path : path.substr(0, dot)) + "-fetch.bin";
    fetch_file = std::fopen(fetch_path.c_str(), "wb");
    if (fetch_file != nullptr) std::fwrite("THP8RDFB", 1, 8, fetch_file);
    REXLOG_INFO("native record dump: {} (DrawPacket {} bytes, TexturePacket {})", path, sizeof(Packet), sizeof(thps::native_renderer::TexturePacket));
  }
  const auto started = std::chrono::steady_clock::now();
  std::unordered_map<const void*, std::uint64_t> memo;
  const auto bytes_hash = [](const void* data, std::size_t bytes) -> std::uint64_t { return bytes ? XXH3_64bits(data, bytes) : 0x5EEDull; };
  const auto memo_hash = [&](const void* data, std::size_t bytes) -> std::uint64_t {
    if (!data || !bytes) return 0x5EEDull;
    auto [it, fresh] = memo.try_emplace(data, 0);
    if (fresh) it->second = XXH3_64bits(data, bytes) ^ (std::uint64_t(bytes) * 0x9E3779B97F4A7C15ull);
    return it->second;
  };
  const auto mix = [](std::uint64_t h, std::uint64_t v) {
    h = (h ^ v) * 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 32);
  };
  std::vector<RecordDumpRow> rows;
  rows.reserve(scene.size());
  std::uint32_t ordinal = 0;
  for (const auto& p : scene) {
    RecordDumpRow r{};
    r.ordinal = ordinal++;
    r.abi = std::uint32_t(p.abi);
    r.vs = p.vertex_shader.source_hash;
    r.ps = p.pixel_shader.source_hash;
    {
      const auto t = p.attachment_target.value_or(Packet::AttachmentTarget{});
      std::uint64_t h = mix(mix(mix(0x1234ull, t.surface), t.color), t.depth);
      h = mix(mix(mix(h, p.width), p.height), p.samples);
      h = mix(h, (p.depth_only ? 1u : 0u) | (p.attachment_target ? 2u : 0u) | (p.chain_op ? 4u : 0u));
      r.pass = h;
    }
    {
      std::uint64_t h = 0x5151ull;
      for (const std::uint64_t v : {std::uint64_t(p.depth_test), std::uint64_t(p.depth_write), std::uint64_t(p.alpha_test), std::uint64_t(p.blend),
                                    std::uint64_t(p.cull_front), std::uint64_t(p.cull_back), std::uint64_t(p.front_face_clockwise), std::uint64_t(p.depth_clamp),
                                    std::uint64_t(std::bit_cast<std::uint32_t>(p.depth_bias_constant_factor)), std::uint64_t(std::bit_cast<std::uint32_t>(p.depth_bias_slope_factor)),
                                    std::uint64_t(std::int64_t(p.native_depth_texture)), std::uint64_t(p.stride), std::uint64_t(p.color_write_mask),
                                    std::uint64_t(p.depth_compare), std::uint64_t(p.alpha_compare), std::uint64_t(std::bit_cast<std::uint32_t>(p.alpha_reference)),
                                    std::uint64_t(p.stencil.enabled), std::uint64_t(p.stencil.reference), std::uint64_t(p.stencil.read_mask), std::uint64_t(p.stencil.write_mask),
                                    std::uint64_t(p.stencil.front.compare) | (std::uint64_t(p.stencil.front.fail) << 8) | (std::uint64_t(p.stencil.front.depth_fail) << 16) | (std::uint64_t(p.stencil.front.pass) << 24),
                                    std::uint64_t(p.stencil.back.compare) | (std::uint64_t(p.stencil.back.fail) << 8) | (std::uint64_t(p.stencil.back.depth_fail) << 16) | (std::uint64_t(p.stencil.back.pass) << 24),
                                    std::uint64_t(p.stencil_equal.value_or(0xFFu)) | (std::uint64_t(p.stencil_equal.has_value()) << 8),
                                    std::uint64_t(p.color_blend.source) | (std::uint64_t(p.color_blend.destination) << 8) | (std::uint64_t(p.color_blend.operation) << 16),
                                    std::uint64_t(p.alpha_blend.source) | (std::uint64_t(p.alpha_blend.destination) << 8) | (std::uint64_t(p.alpha_blend.operation) << 16),
                                    std::uint64_t(p.native_texture_mask), std::uint64_t(p.lean_pipeline_id)})
        h = mix(h, v);
      r.state = h;
    }
    {
      std::uint64_t content = 0x7E7ull, pointers = 0x7E7ull;
      std::uint32_t inline_bytes = 0;
      for (const auto& t : p.textures) {
        std::uint64_t shape = 0x3ull;
        for (const std::uint64_t v : {std::uint64_t(t.width), std::uint64_t(t.height), std::uint64_t(t.row_bytes), std::uint64_t(t.guest_address), std::uint64_t(t.format),
                                      std::uint64_t(t.dimension), std::uint64_t(t.min_filter), std::uint64_t(t.mag_filter), std::uint64_t(t.mip_filter),
                                      std::uint64_t(t.max_anisotropy), std::uint64_t(t.address_u), std::uint64_t(t.address_v), std::uint64_t(t.mips.size())})
          shape = mix(shape, v);
        const auto bytes = t.bytes();
        if (!t.shared_rgba) inline_bytes += std::uint32_t(bytes.size());
        content = mix(mix(content, shape), t.shared_rgba ? memo_hash(bytes.data(), bytes.size()) : bytes_hash(bytes.data(), bytes.size()));
        pointers = mix(mix(pointers, shape), std::uint64_t(reinterpret_cast<std::uintptr_t>(t.shared_rgba ? static_cast<const void*>(t.shared_rgba.get()) : nullptr)));
      }
      const std::uint64_t bindings = bytes_hash(p.texture_bindings.data(), p.texture_bindings.size() * 4);
      r.tex = mix(content, bindings);
      r.tex_ptr = mix(mix(pointers, bindings), p.lean_binding_id);
      r.n_tex = std::uint32_t(p.textures.size());
      r.tex_bytes = inline_bytes;
    }
    {
      const std::size_t count = p.indices_size();
      r.index_count = std::uint32_t(count);
      r.indices_owned = std::uint32_t(p.indices.size());
      r.highest_index = p.highest_index;
      r.idx = mix(p.indices_view ? memo_hash(p.indices_view, count * 4) : bytes_hash(p.indices.data(), p.indices.size() * 4), count);
      r.idx_ptr = mix(mix(p.indices_identity, std::uint64_t(reinterpret_cast<std::uintptr_t>(p.indices_view))), count);
    }
    {
      r.vertex_bytes = std::uint32_t(thps::native_renderer::vertex_bytes(p));
      r.vertices_owned = std::uint32_t(p.vertices.size());
      std::uint64_t content = mix(mix(mix(0x77ull, r.vertex_bytes), p.guest_base), p.guest_vertices);
      std::uint64_t pointers = mix(content, p.vertices_identity);
      if (p.deferred_vertices) {
        for (const auto& part : p.vertices_parts) {
          if (!part.data) break;
          content = mix(mix(content, part.offset), memo_hash(part.data, part.bytes));
          pointers = mix(mix(pointers, part.offset), std::uint64_t(reinterpret_cast<std::uintptr_t>(part.data)));
        }
      } else {
        content = mix(content, memo_hash(p.vertices.data(), p.vertices.size()));
        pointers = mix(pointers, std::uint64_t(reinterpret_cast<std::uintptr_t>(p.vertices.data())));
      }
      r.vtx = content;
      r.vtx_ptr = pointers;
    }
    r.vconst = bytes_hash(p.vertex_constants.data(), p.vertex_constants.size() * 16);
    r.pconst = bytes_hash(p.pixel_constants.data(), p.pixel_constants.size() * 16);
    r.sys = bytes_hash(p.system_constants.data(), p.system_constants.size() * 4);
    r.n_vconst = std::uint32_t(p.vertex_constants.size());
    r.n_pconst = std::uint32_t(p.pixel_constants.size());
    r.n_sys = std::uint32_t(p.system_constants.size());
    r.fetch_words = std::uint32_t(p.fetch_size());
    r.fetch = p.fetch_block ? memo_hash(p.fetch_block->words.data(), p.fetch_block->words.size() * 4) : bytes_hash(p.fetch_constants.data(), p.fetch_constants.size() * 4);
    // The fetch words themselves, once per distinct hash, into record-dump-fetch.bin: an offline reader diffs a carried draw's
    // changed block against its pair's read set (the .abi beside the binary) - is the word that changes every present read at all?
    if (fetch_file != nullptr && p.fetch_size() != 0 && fetch_seen.insert(r.fetch).second) {
      const std::uint32_t n = std::uint32_t(p.fetch_size());
      std::fwrite(&r.fetch, 8, 1, fetch_file);
      std::fwrite(&n, 4, 1, fetch_file);
      std::fwrite(p.fetch_data(), 4, n, fetch_file);
    }
    {
      std::uint64_t h = p.shader_controls ? bytes_hash(p.shader_controls->data(), p.shader_controls->size() * 4) : 0x0Cull;
      h = mix(h, bytes_hash(p.ndc_scale.data(), sizeof p.ndc_scale));
      h = mix(h, bytes_hash(p.ndc_offset.data(), sizeof p.ndc_offset));
      h = mix(mix(h, std::int64_t(p.param_gen_scale_offset_x)), std::int64_t(p.param_gen_scale_offset_y));
      h = mix(h, std::int64_t(p.texture_swizzles_offset));
      r.ctrl = h;
    }
    r.rect = mix(bytes_hash(p.viewport.data(), sizeof p.viewport), bytes_hash(p.scissor.data(), sizeof p.scissor));
    r.lean_blocks = std::uint32_t(p.lean_blocks.size());
    r.lean_decline = std::uint32_t(p.lean_decline) | (std::uint32_t(p.lean_checked) << 8) | (std::uint32_t(p.lean_textured) << 9);
    const bool clear = p.initial_clear.has_value() || !p.initial_color.empty() || !p.initial_depth.empty();
    const bool vp_empty = !(p.viewport[2] > 0.f) || !(p.viewport[3] > 0.f);
    const bool sc_empty = p.scissor[2] <= p.scissor[0] || p.scissor[3] <= p.scissor[1];
    const bool writes_nothing = p.color_write_mask == 0 && !p.depth_write && !(p.stencil.enabled && p.stencil.write_mask != 0);
    r.flags = (p.depth_test ? 1u : 0u) | (p.depth_write ? 2u : 0u) | (p.blend ? 4u : 0u) | (p.alpha_test ? 8u : 0u) | ((p.color_write_mask & 15u) << 4) |
              (clear ? 0x100u : 0u) | (p.depth_only ? 0x200u : 0u) | (p.stencil.enabled ? 0x400u : 0u) | (vp_empty ? 0x800u : 0u) | (sc_empty ? 0x1000u : 0u) |
              (writes_nothing ? 0x2000u : 0u) | (p.fetch_block ? 0x4000u : 0u) | (p.deferred_vertices ? 0x8000u : 0u) | (IsDepthScenePacket(p) ? 0x10000u : 0u) |
              (p.chain_op ? 0x20000u : 0u) | (p.indices_view ? 0x40000u : 0u);
    rows.push_back(r);
  }
  const std::uint64_t ns = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(started.time_since_epoch()).count());
  const std::uint32_t present = std::uint32_t(g_presents), draws = std::uint32_t(rows.size());
  std::fwrite("PRES", 1, 4, file);
  std::fwrite(&present, 4, 1, file);
  std::fwrite(&draws, 4, 1, file);
  std::fwrite(&ns, 8, 1, file);
  std::fwrite(rows.data(), sizeof(RecordDumpRow), rows.size(), file);
  std::fflush(file);
  if (fetch_file != nullptr) std::fflush(fetch_file);
  ++written;
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  REXLOG_INFO("native record dump: present={} draws={} dumped={} hashed buffers={} {:.1f} ms", present, draws, written, memo.size(), ms);
}

// A small render pass in the frame: a viewport far smaller than the frame, and not one of the title's depth (shadow) passes. The pedestrian inset is one.
bool InsetPassPresent(const thps::native_scene_draw::SceneFrame& scene) {
  for (const auto& packet : scene) {
    if (IsDepthScenePacket(packet)) continue;
    if (packet.width >= 256u && packet.width <= 768u && packet.height >= 128u && packet.height <= 512u) return true;
  }
  return false;
}

// Draw order per present (native_draw_order_trace): runs of equal rectangles, in the title's order, with clear/depth markers. Logged when the signature changes and every 240 presents, so an
// inset frame is one line and an ordinary frame another.
void LogDrawOrder(const thps::native_scene_draw::SceneFrame& scene) {
  std::string signature;
  std::size_t run = 0;
  std::string last;
  std::uint32_t clears = 0, depth_writes = 0;
  const auto flush = [&] {
    if (!last.empty() && run != 0) signature += (signature.empty() ? "" : " -> ") + last + " x" + std::to_string(run);
    run = 0;
  };
  for (const auto& packet : scene) {
    const bool clear = packet.initial_clear.has_value() || !packet.initial_color.empty();
    if (clear) ++clears;
    if (packet.depth_write) ++depth_writes;
    char rect[96];
    std::snprintf(rect, sizeof rect, "%.0fx%.0f@%.0f,%.0f%s%s", packet.viewport[2], packet.viewport[3], packet.viewport[0], packet.viewport[1],
                  clear ? "C" : "", packet.depth_write ? "D" : "");
    if (std::string(rect) != last) {
      flush();
      last = rect;
      run = 1;
    } else {
      ++run;
    }
  }
  flush();
  static std::string previous;
  static std::uint64_t calls = 0;
  ++calls;
  if (signature == previous && calls % 240u != 0u) return;
  previous = signature;
  REXLOG_INFO("native draw order: present={} draws={} clears={} depth_writes={} order=[{}]", g_presents, scene.size(), clears, depth_writes, signature);
}

// A mark's frame as the pairs composed into it: vertex hash / pixel hash : draws, indices, textures. A defect seen in the mark is attributed by the pairs that only the defective
// marks share (the roam's noise patches were not traceable to a draw by eye). One line a mark, so a roam can mark every ten seconds without a log flood.
void LogMarkPairs(const std::string& label, const thps::native_scene_draw::SceneFrame& scene) {
  struct Row {
    std::uint64_t draws = 0, indices = 0, textures = 0;
  };
  std::map<std::pair<std::uint64_t, std::uint64_t>, Row> rows;
  for (const auto& packet : scene) {
    Row& row = rows[{packet.vertex_shader.source_hash, packet.pixel_shader.source_hash}];
    ++row.draws;
    row.indices += packet.indices_size();
    row.textures = packet.textures.size();
  }
  std::string list;
  for (const auto& [key, row] : rows)
    list += " " + std::format("{:016X}/{:016X}:{},{},{}", key.first, key.second, row.draws, row.indices, row.textures);
  REXLOG_INFO("native mark pairs: {} present={} draws={} pairs={}{}", label, g_presents, scene.size(), rows.size(), list);
}

// A UI packet the backend would refuse must not refuse the frame. The text builder passes each batch's vertices through as the title drew them, and one batch
// whose clip W is not 1 (BuildMenuArtPackets already skips such quads) made every pass for the rest of a run refuse: the window froze while the guest ran on
// (the trick HUD). The admission the scene's records go through (RenderSession::admits, a static check) is applied when the list arrives, on the
// presenter's thread, and what fails is dropped and named: the first few with their vertices, so the draw can be identified.
void DropRefusedUiPackets(std::vector<thps::native_renderer::DrawPacket>& packets) {
  std::size_t kept = 0;
  for (std::size_t i = 0; i < packets.size(); ++i) {
    std::string why;
    // A continuation of the pass (the clear and the scene come first): it must not carry attachment initialisation.
    if (thps::native_renderer::RenderSession::admits(packets[i], &why, /*first_draw=*/false)) {
      if (kept != i) packets[kept] = std::move(packets[i]);
      ++kept;
      continue;
    }
    const std::uint64_t count = g_ui_packets_refused.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count <= 24) {
      const auto& packet = packets[i];
      float v[2][4] = {};
      for (std::size_t k = 0; k < 2 && (k + 1) * 28u <= packet.vertices.size(); ++k) std::memcpy(v[k], packet.vertices.data() + k * 28u, 16);
      REXLOG_WARN("native ui: packet dropped, the backend refuses it ({}): {} vertices, first ({:.3f},{:.3f},{:.3f},{:.3f}) and ({:.3f},{:.3f},{:.3f},{:.3f}), sheet {}x{}", why,
                  packet.vertices.size() / 28u, v[0][0], v[0][1], v[0][2], v[0][3], v[1][0], v[1][1], v[1][2], v[1][3],
                  packet.textures.empty() ? 0u : packet.textures.front().width, packet.textures.empty() ? 0u : packet.textures.front().height);
    }
  }
  packets.resize(kept);
}

// native_ui_stale_cover_skip: a UI batch (stride 28/36, positions mapped as the UI vertex program does: x * c154.z - 1, (y * c154.w - 1) *
// c255.y; report_pack.cpp reads them the same way) whose rectangle covers the whole frame and whose every vertex alpha (byte 19) is 0xFF.
bool UiPacketCoversFrameOpaque(const thps::native_renderer::DrawPacket& packet) {
  if ((packet.stride != 28 && packet.stride != 36) || packet.vertex_constants.size() <= 255u || packet.vertices.size() < packet.stride) return false;
  const float scale_x = std::bit_cast<float>(packet.vertex_constants[154][2]), scale_y = std::bit_cast<float>(packet.vertex_constants[154][3]);
  const float sign_y = std::bit_cast<float>(packet.vertex_constants[255][1]);
  float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
  for (std::size_t v = 0; v + packet.stride <= packet.vertices.size(); v += packet.stride) {
    if (packet.vertices[v + 19] != 0xFFu) return false;
    float px = 0.f, py = 0.f;
    std::memcpy(&px, packet.vertices.data() + v, sizeof(px));
    std::memcpy(&py, packet.vertices.data() + v + 4, sizeof(py));
    const float nx = px * scale_x - 1.f, ny = (py * scale_y - 1.f) * sign_y;
    x0 = std::min(x0, nx); x1 = std::max(x1, nx); y0 = std::min(y0, ny); y1 = std::max(y1, ny);
  }
  constexpr float kEdge = 0.999f;
  return x0 <= -kEdge && x1 >= kEdge && y0 <= -kEdge && y1 >= kEdge;
}

bool SubmitBringupPass(thps::native_renderer::RenderSession& session, PresentInputs& inputs) {
  using thps::native_renderer::DrawPacket;
  if (!inputs.bootstrap_ok) return false;
  // native_flicker_capture: whether this present is in a capture window (the boot window from the cvar, later ones from flicker_capture N).
  if (!g_flicker.boot_armed) {
    g_flicker.boot_armed = true;
    g_flicker.left = REXCVAR_GET(native_flicker_capture);
    if (g_flicker.left != 0u) REXLOG_INFO("flicker capture: window 1 opens at present {} for {} presents", g_presents, g_flicker.left);
    if (g_flicker.left != 0u) g_flicker.window = 1;
  }
  if (const std::uint32_t n = ::g_flicker_request.exchange(0u, std::memory_order_acq_rel); n != 0u) {
    g_flicker.left = n;
    ++g_flicker.window;
    REXLOG_INFO("flicker capture: window {} opens at present {} for {} presents", g_flicker.window, g_presents, n);
  }
  const bool flk_on = g_flicker.left != 0u && !REXCVAR_GET(native_flicker_capture_dir).empty();
  // The window side (WindowPresenter::present, right after this): what the blit shows, shrunk on the GPU, without a wait.
  thps::native_renderer::request_present_capture(flk_on ? std::clamp<std::uint32_t>(REXCVAR_GET(native_flicker_capture_scale), 1u, 8u) : 0u);
  FlickerNote fnote;
  fnote.has_clear = inputs.has_clear;
  fnote.clear = inputs.clear_state;
  DrawPacket bootstrap = std::move(inputs.bootstrap);
  std::vector<DrawPacket> ui_packets = std::move(inputs.ui_packets);
  // Present without a CPU readback; only a capture asks for pixels. `render_pass` resolves RGBA8 to the CPU on every
  // call - a GPU-to-CPU copy and a stall per frame - which is what took a 180 s run from ~15,800 frames to ~3,020 when
  // the pass started being submitted per present.
  // Capture only once the title has actually drawn a UI batch: the first presents happen during boot, long before any text
  // exists, and capturing there produced eight empty frames while the snapshot filled in afterwards.
  // Capture a *busy* frame. Selecting by present cadence caught the boot frames, which carry one or two strings; the menu
  // frame carries dozens, and that is the one worth looking at.
  // Capture a frame that actually contains text, by content rather than by batch count: a batch with an opaque vertex colour
  // and sub-rectangle UVs. Counting batches caught panels.
  // The title's UI, retained. It draws in batches that come and go between presents (a menu redraws in bursts and sits still in
  // between), so the last batch list is kept while it is fresh and composed over the clear on every present. A list older than
  // native_ui_retain_presents presents is dropped, so leaving a menu clears it.
  const bool ui_arrived = !ui_packets.empty();
  if (ui_arrived) {
    DropRefusedUiPackets(ui_packets);
    g_ui_retained = std::move(ui_packets);
    g_ui_retained_present = RetentionClock();
    ui_packets.clear();
    static std::atomic<std::uint32_t> arrivals_logged{0};
    if (arrivals_logged.fetch_add(1, std::memory_order_relaxed) < 400) {
      THPS_HOT_LOG("native ui: batches arrive at present={} packets={}", g_presents, g_ui_retained.size());
    }
  }
  // Census (always on, one line every 3600 presents): presents by whether they carry a new scene and whether they carry UI. A scene with no UI is
  // what native_ui_drop_on_bare_scene acts on; on a path where the title spreads a frame's scene and UI over two presents this count would be
  // high in plain gameplay, and the cvar would flicker the HUD.
  const bool new_scene = inputs.scene_queued || !thps::native_scene_draw::BatchIsEmpty(inputs.batch);
  {
    static std::uint64_t scene_ui = 0, scene_bare = 0, scene_bare_retained = 0, ui_only = 0, neither = 0;
    if (new_scene && ui_arrived) ++scene_ui;
    else if (new_scene) { ++scene_bare; if (!g_ui_retained.empty()) ++scene_bare_retained; }
    else if (ui_arrived) ++ui_only;
    else ++neither;
    if (g_presents % 3600u == 0u)
      REXLOG_INFO("native ui census: presents with scene+ui {} scene only {} (with a retained list {}) ui only {} neither {}", scene_ui, scene_bare,
                  scene_bare_retained, ui_only, neither);
  }
  // Consecutive presents with a new scene and no UI; the run's length is logged when UI returns (first 96), to size the cvar.
  static std::uint32_t bare_run = 0, movie_run = 0;
  static std::uint64_t movie_quads_seen = 0;
  const std::uint64_t movie_quads = thps::native_scene_draw::MovieQuadsDrawn();
  const bool movie_frame = movie_quads != movie_quads_seen;
  movie_quads_seen = movie_quads;
  if (ui_arrived || !movie_frame) {
    static std::atomic<std::uint32_t> movie_runs_logged{0};
    if (movie_run != 0u && movie_runs_logged.fetch_add(1, std::memory_order_relaxed) < 96u)
      REXLOG_INFO("native ui: {} movie frames without UI ended at present {}", movie_run, g_presents);
    movie_run = 0;
  } else if (new_scene) {
    ++movie_run;
  }
  if (ui_arrived) {
    static std::atomic<std::uint32_t> runs_logged{0};
    if (bare_run != 0u && runs_logged.fetch_add(1, std::memory_order_relaxed) < 96u)
      REXLOG_INFO("native ui: {} scene presents without UI ended at present {}", bare_run, g_presents);
    bare_run = 0;
  } else if (new_scene) {
    ++bare_run;
  }
  const std::uint32_t drop_after = REXCVAR_GET(native_ui_drop_on_bare_scene);
  const bool bare_scene_drop = drop_after != 0u && !ui_arrived && new_scene && movie_run >= drop_after && !g_ui_retained.empty();
  if (bare_scene_drop) {
    static std::atomic<std::uint32_t> drops_logged{0};
    const std::uint32_t n = drops_logged.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 16u || (n & (n - 1u)) == 0u)
      REXLOG_INFO("native ui: list from present {} dropped at present {}: the title drew movie frames without UI (#{})", g_ui_retained_present,
                  RetentionClock(), n);
  }
  const bool ui_expired = !g_ui_retained.empty() &&
                          (bare_scene_drop || RetentionClock() - g_ui_retained_present > REXCVAR_GET(native_ui_retain_presents));
  if (ui_expired) {
    static std::atomic<std::uint32_t> expiries_logged{0};
    if (expiries_logged.fetch_add(1, std::memory_order_relaxed) < 200) {
      REXLOG_INFO("native ui: list from present {} expired at present {}", g_ui_retained_present, RetentionClock());
    }
    g_ui_retained.clear();
  }
  const bool ui_live = !g_ui_retained.empty();
  // native_ui_retained_needs_chain: whether the retained list arrived with a chained frame; a new chainless scene without UI does not compose it.
  // The scene this present shows is its new one, or the retained one when it brings none.
  static bool ui_list_chained = false, scene_chainless = false;
  const std::uint32_t chain_draws = thps::native_scene_draw::BatchChainDraws(inputs.batch);
  if (!thps::native_scene_draw::BatchIsEmpty(inputs.batch)) scene_chainless = chain_draws == 0u;
  if (ui_arrived) ui_list_chained = chain_draws != 0u;
  const bool ui_unchained_skip = ui_live && !ui_arrived && scene_chainless && ui_list_chained && REXCVAR_GET(native_ui_retained_needs_chain);
  if (ui_unchained_skip) {
    static std::atomic<std::uint32_t> logged{0};
    const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 32u || (n & (n - 1u)) == 0u)
      REXLOG_INFO("native ui: present {} has a scene without chain draws or UI; the list from present {} ({} packets, a chained frame's) is not "
                  "composed (#{})", g_presents, g_ui_retained_present, g_ui_retained.size(), n);
  }
  fnote.chain_draws = chain_draws;
  fnote.ui_unchained_skip = ui_unchained_skip;
  fnote.new_scene = new_scene;
  fnote.ui_arrived = ui_arrived;
  fnote.ui_expired = ui_expired;
  fnote.ui_list = g_ui_retained_present;
  fnote.ui_list_size = g_ui_retained.size();
  fnote.ui_age = RetentionClock() - g_ui_retained_present;
  fnote.bare_run = bare_run;
  fnote.movie_run = movie_run;
  fnote.movie_frame = movie_frame;
  fnote.movie_quads = movie_quads;
  fnote.late_first = g_late_placed_list == g_ui_retained_present ? g_late_placed_first : -1;
  if (const std::uint32_t every = REXCVAR_GET(native_ui_trace_every); every != 0 && g_presents % every == 0) {
    REXLOG_INFO("native ui trace: present={} arrived={} live={} packets={} age={} expired={}", g_presents, ui_arrived ? 1 : 0,
                ui_live ? 1 : 0, g_ui_retained.size(), RetentionClock() - g_ui_retained_present, ui_expired ? 1 : 0);
  }
  thps::native_scene_draw::FlushFrameTrace(g_presents);
  if (g_presents % 240u == 0u) {
    thps::native_scene_draw::LogRefusalCensus();
    thps::native_scene_draw::LogCensus();
  }
  if (REXCVAR_GET(native_session_profile) && g_presents % 240u == 0u && g_session) {
    // The session's cumulative profile, as the change since the last report: where a composed frame's time goes.
    static thps::native_renderer::RenderPerformance last{};
    const auto now = g_session->performance();
    const auto ms = [](std::uint64_t ns) { return double(ns) / 1.0e6; };
    REXLOG_INFO("native session: present={} passes={} draws={} pass_ms={:.1f} fence_waits={} fence_ms={:.1f} "
                "shader_creations={} pipeline_creations={} pipeline_create_ms={:.1f} cache_hits={} cache_misses={} bypasses={} "
                "skipped_no_shadow={} (by cascades none/one/3+: {}/{}/{})",
                g_presents, now.passes - last.passes, now.draws - last.draws, ms(now.pass_ns - last.pass_ns),
                now.fence_waits - last.fence_waits, ms(now.fence_wait_ns - last.fence_wait_ns),
                now.shader_creations - last.shader_creations, now.pipeline_creations - last.pipeline_creations,
                ms(now.pipeline_creation_ns - last.pipeline_creation_ns), now.pipeline_cache_hits - last.pipeline_cache_hits,
                now.pipeline_cache_misses - last.pipeline_cache_misses, now.pipeline_cache_bypasses - last.pipeline_cache_bypasses,
                now.draws_skipped_shadow - last.draws_skipped_shadow, now.skipped_by_cascades[0] - last.skipped_by_cascades[0],
                now.skipped_by_cascades[1] - last.skipped_by_cascades[1], now.skipped_by_cascades[2] - last.skipped_by_cascades[2]);
    {
      // Per present (the report covers 240 of them): where the frame's time goes, in milliseconds. The scene numbers divide by the presents that
      // composed a scene; the pass phases by all presents (a UI-only present has a pass too).
      const double presents = 240.0, scenes = g_t_scene_presents ? double(g_t_scene_presents) : 1.0;
      const auto per = [&](std::uint64_t ns, double n) { return double(ns) / 1.0e6 / n; };
      REXLOG_INFO("native frame phases (ms per present): frame={:.2f} take(convert)={:.2f} retain(copy)={:.2f} compose={:.2f} window={:.2f} | scene presents={}",
                  per(g_t_frame_ns, presents), per(g_t_take_ns, presents), per(g_t_retain_ns, presents), per(g_t_compose_ns, presents),
                  per(g_t_window_ns, presents), g_t_scene_presents);
      REXLOG_INFO("native pass phases (ms per present): pass={:.2f} validate={:.2f} targets={:.2f} buffers={:.2f} tex_create={:.2f} tex_upload={:.2f} descriptors={:.2f} pipeline={:.2f} "
                  "setup={:.2f} copy_cmds={:.2f} record={:.2f} submit={:.2f} fence={:.2f} readback={:.2f} teardown={:.2f} | per scene present: textures "
                  "created={:.0f} resident_hits={:.0f} texture_MB={:.1f} vertex_MB={:.1f} bindings={:.0f} draws={:.0f} translated_sets hit/miss={:.0f}/{:.0f}",
                  per(now.pass_ns - last.pass_ns, presents), per(now.t_validate - last.t_validate, presents), per(now.t_targets - last.t_targets, presents),
                  per(now.t_buffers - last.t_buffers, presents),
                  per(now.t_texture_create - last.t_texture_create, presents), per(now.t_texture_upload - last.t_texture_upload, presents),
                  per(now.t_descriptors - last.t_descriptors, presents), per(now.t_pipeline - last.t_pipeline, presents),
                  per(now.t_setup - last.t_setup, presents), per(now.t_copy_cmds - last.t_copy_cmds, presents),
                  per(now.t_record - last.t_record, presents), per(now.t_submit - last.t_submit, presents),
                  per(now.fence_wait_ns - last.fence_wait_ns, presents), per(now.t_readback - last.t_readback, presents),
                  per(now.t_teardown - last.t_teardown, presents), double(now.textures_created - last.textures_created) / scenes,
                  double(now.texture_resident_hits - last.texture_resident_hits) / scenes, double(now.texture_bytes - last.texture_bytes) / 1.0e6 / scenes, double(now.vertex_bytes - last.vertex_bytes) / 1.0e6 / scenes, double(now.texture_bindings - last.texture_bindings) / scenes, double(now.draws - last.draws) / scenes,
                  double(now.translated_set_hits - last.translated_set_hits) / scenes, double(now.translated_set_misses - last.translated_set_misses) / scenes);
      g_t_take_ns = g_t_retain_ns = g_t_compose_ns = g_t_window_ns = g_t_frame_ns = 0;
      g_t_scene_presents = 0;
      thps::native_scene_draw::LogConversionTimings();
    }
    last = now;
  }
  if (REXCVAR_GET(native_rt_census) && g_presents % 240u == 0u) {
    auto& interval = thps::native_rt_census::Current();
    std::string destinations;
    {
      std::lock_guard<std::mutex> guard(thps::native_rt_census::DestinationMutex());
      auto& list = thps::native_rt_census::Destinations();
      for (const auto& entry : list) {
        char text[32];
        std::snprintf(text, sizeof text, "%08X:%llu ", entry.first, static_cast<unsigned long long>(entry.second));
        destinations += text;
      }
      list.clear();
    }
    REXLOG_INFO("native rt census: present={} binds={} indexed_rt0={} indexed_all={} resolves_rt0={} clears={} destinations=[{}]",
                g_presents, interval.binds.exchange(0), interval.indexed.exchange(0), interval.indexed_all.exchange(0),
                interval.resolves.exchange(0), interval.resolves_clear.exchange(0), destinations);
  }
  if (g_presents % 240u == 0u) {
    // The draw shapes the title issued in the last 240 presents, most-called first (menu_draw_census.h). Each report covers only
    // that interval, so the menu's own shapes are not swamped by boot-time draws.
    for (const auto& row : thps::menu_census::Snapshot(160)) {
      REXLOG_INFO("menu census: present={} kind={} prim={} count={} base={} tex={:08X} tex_fmt={:08X} tex_w={} tex_h={} "
                  "vs={:08X} ps={:08X} calls={}",
                  g_presents, unsigned(row.kind), row.primitive, row.count, row.base, row.texture, row.texture_format,
                  row.texture_width, row.texture_height, row.vertex_shader, row.pixel_shader, row.calls);
    }
    thps::menu_census::Clear();
  }
  if (ui_live && g_presents % 120u == 0u) {
    // What the window is composing, every 120 presents: the packet count, the strongest vertex alpha among them, and how many
    // sample the 4096x963 sheet. A black window with alpha 0 here is the title faded out, not a presentation fault.
    std::uint32_t max_alpha = 0, sheet_packets = 0;
    for (const auto& packet : g_ui_retained) {
      if (packet.vertices.size() >= 20) max_alpha = std::max<std::uint32_t>(max_alpha, packet.vertices[19]);
      if (!packet.textures.empty() && packet.textures.front().width == 4096u && packet.textures.front().height == 963u) ++sheet_packets;
    }
    THPS_HOT_LOG("native ui composition: present={} packets={} max_alpha={:02X} sheet4096x963={}", g_presents,
                g_ui_retained.size(), max_alpha, sheet_packets);
  }
  // Capture a settled menu frame: the first nine frames from present 1500 that carry at least three text-like batches. A text batch
  // is one with its vertex alpha up and several glyph cells (classified in BuildUiPackets), so the capture is a frame that shows
  // text, not a fade or a backdrop. A fixed present window was tried first and measured wrong: the title's UI is faded out at the
  // presents it redraws in that window (every text batch carried vertex alpha 0x00), so the captures held a black backdrop only.
  // A script mark's capture (RequestMarkCapture): the next frame composed, written under the mark's label once it has been read back.
  const std::string mark_label = PopMarkRequest();
  const bool want_pixels = [&] {
    if (!mark_label.empty()) return true;
    if (REXCVAR_GET(native_mark_capture_dir).empty()) return false;
    if (REXCVAR_GET(native_mark_capture_scene)) {
      // A present that carries a new scene with the UI live, and the present right after it: consecutive, one with a new scene and
      // one that recomposes the retained scene.
      const std::uint32_t captured = g_capture_count.load(std::memory_order_relaxed);
      if (captured == 0)
        return inputs.scene_queued && (ui_live || !REXCVAR_GET(native_ui_pass)) &&
               g_presents >= REXCVAR_GET(native_mark_capture_from);
      return captured == 1;
    }
    if (const std::uint32_t at = REXCVAR_GET(native_mark_capture_at); at != 0u)
      return (g_presents == at || g_presents == at + 1u) && g_capture_count.load(std::memory_order_relaxed) < 2;
    if (const std::uint32_t every = REXCVAR_GET(native_mark_capture_every); every != 0u)
      return g_presents >= REXCVAR_GET(native_mark_capture_from) && g_presents % every == 0u &&
             g_capture_count.load(std::memory_order_relaxed) < REXCVAR_GET(native_mark_capture_max);
    if (g_presents < 1500u) return false;
    if (REXCVAR_GET(native_mark_capture_unconditional)) {
      return g_presents % 500u == 0u && g_capture_count.load(std::memory_order_relaxed) < 9;
    }
    if (g_frame_text_emitted.load(std::memory_order_relaxed) < 3u) return false;
    if (g_capture_count.load(std::memory_order_relaxed) >= 9) return false;
    return true;
  }();
  // The frame is the guest's clear with the title's live UI composed over it. With native_ui_every_present (the default) it is
  // submitted on every present, so the window always shows the current UI; with the cvar off it is submitted only when the clear
  // changes, when UI arrives or expires, or for a capture. The window and a capture submit the same composition. Only a capture
  // reads it back: readback is for marks, not for the frame.
  static std::uint32_t last_submitted_state = 0xFFFFFFFFu;
  static std::atomic<std::uint32_t> submissions{0};
  const std::uint32_t state_now = inputs.clear_state;
  const bool ui_changed = ui_arrived || ui_expired;
  // A present with nothing new (no scene queued, no UI arrived or expired, the clear unchanged, no capture) would compose exactly the frame the last
  // present composed: the retained scene and the retained UI are the same. It shows that frame again instead. The title draws a new scene about every
  // third present (a 3-pass frame: two shadow passes and the main pass), and the other two recomposed the whole scene for about 15 ms each.
  const bool nothing_new = !want_pixels && state_now == last_submitted_state && submissions.load() != 0 && !ui_changed && !g_force_submit &&
                           !inputs.scene_queued;
  // The report-pack hotkey (SELECT+LB held): polled here, on the presenter's thread, so the frame that answers it is the one just captured. A capture
  // needs the frame's pixels, so it forces the readback for this present only - the same path a mark uses, not a second composition. It also forces the
  // submit: the request is consumed here, and a retained present that skipped the submit would drop the capture without a pack (a scripted
  // `report_capture` landed on exactly that present every time).
  const bool report_capture = thps::report_pack::PollAndTakeRequest();
  if (report_capture) {
    REXLOG_INFO("report pack: SELECT+LB held, capturing present {}", g_presents);
    thps::native_scene_draw::RequestPackFrameTrace(g_presents + 1);
  }
  // native_movie_open_hold / native_movie_gap_hold: a frame whose movie is an undecoded open, or the gap between two movies, shows the last
  // frame again (no submit). Counted on the batch where the title recorded the quads; a capture still composes.
  bool movie_hold = false;
  {
    static bool prev_decoded = false;   // the last batch with draws had a drawn Bink quad
    static std::uint32_t held_run = 0;
    if (!thps::native_scene_draw::BatchIsEmpty(inputs.batch)) {
      const auto movie = thps::native_scene_draw::BatchMovieDraws(inputs.batch);
      const bool open_only = movie.open_skips != 0u && movie.open_skips == movie.quads;
      const bool gap = movie.quads == 0u && prev_decoded;
      const bool want = (open_only && REXCVAR_GET(native_movie_open_hold)) || (gap && REXCVAR_GET(native_movie_gap_hold));
      movie_hold = want && submissions.load() != 0 && held_run < REXCVAR_GET(native_movie_hold_max) && !want_pixels && !report_capture;
      held_run = movie_hold ? held_run + 1u : 0u;
      prev_decoded = movie.quads > movie.open_skips;
      if (movie_hold) {
        static std::atomic<std::uint32_t> logged{0};
        const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 32u || (n & (n - 1u)) == 0u)
          REXLOG_INFO("native movie hold: present {} shows the last frame again ({}; quads {}, undrawn opens {}) (#{})", g_presents,
                      open_only ? "the movie's open" : "the gap between movies", movie.quads, movie.open_skips, n);
      }
    }
  }
  fnote.movie_hold = movie_hold;
  const bool needs_submit = report_capture || (!movie_hold && !(nothing_new && REXCVAR_GET(native_skip_unchanged_presents)) &&
                            (want_pixels || state_now != last_submitted_state || submissions.load() == 0 || ui_changed ||
                             REXCVAR_GET(native_ui_every_present) || g_force_submit));
  thps::native_renderer::Image frame{};
  // Read the frame back when a mark or a bounded inset dump asks for it; the scene below decides the dump, so the flag is set here and raised inside.
  bool frame_pixels = want_pixels || report_capture;
  // Only native_capture_inset_frames writes marks/inset-<present>.png. A pack or a pack's burst also reads the frame back (frame_pixels), and
  // writing those as inset frames too put a 4 MB PNG per burst frame into marks/ (gigabytes over a long session).
  bool inset_capture = false;
  fnote.submitted = needs_submit;
  if (needs_submit) {
    last_submitted_state = state_now;
    submissions.fetch_add(1, std::memory_order_relaxed);
    ++g_submissions_since_retire;
    g_force_submit = false;
    std::vector<thps::native_scene_draw::ResolveMarker> resolves;
    const auto take_started = std::chrono::steady_clock::now();
    thps::native_scene_draw::SceneFrame scene = thps::native_scene_draw::ConvertFrame(std::move(inputs.batch), &resolves);
    // A capture without a mark: the first presents of a small pass (the pedestrian inset) are read back and written, so the black area is measured rather
    // than argued about. Bounded by the cvar, and only while the pass is in the frame.
    // Spaced dumps, not the first N frames: the inset's first frames render correctly and the picture-in-picture quad only appears some frames into it, so the frames are
    // sampled across the inset's life (every 45 presents while the small pass is there) rather than taken from its first ticks.
    if (!frame_pixels && REXCVAR_GET(native_capture_inset_frames) != 0u && InsetPassPresent(scene) && g_presents % 45u == 0u &&
        g_inset_dumps.load(std::memory_order_relaxed) < REXCVAR_GET(native_capture_inset_frames))
      frame_pixels = inset_capture = true;
    if (!frame_pixels && g_pack_burst_left > 0 && !scene.empty()) frame_pixels = true;
    // native_flicker_capture reads every present back; the readback's other consumers (the packet list, the capture log) keep their own reason.
    const bool frame_pixels_own = frame_pixels;
    if (flk_on && REXCVAR_GET(native_flicker_capture_readback)) frame_pixels = true;
    fnote.scene_new = scene.size();
    if (PresentTimings::current != nullptr) PresentTimings::current->NoteScene(scene);
    if (REXCVAR_GET(native_draw_rect_census)) LogDrawRectCensus(scene);
    if (REXCVAR_GET(native_draw_order_trace)) LogDrawOrder(scene);
    if (REXCVAR_GET(native_record_dump) != 0u) DumpRecords(scene);
    if (REXCVAR_GET(native_inset_quad_census)) LogInsetQuads(scene);
    // The inset's own frame trace: asked for here, because only the presenter sees that a small pass is in the frame.
    if (REXCVAR_GET(native_frame_trace_on_inset) && InsetPassPresent(scene)) thps::native_scene_draw::RequestFrameTrace(g_presents + 2);
    {
      const std::uint64_t take_ns =
          std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - take_started).count());
      g_t_take_ns += take_ns;
      thps::native_scene_draw::NoteFirstViewTake(take_ns, scene.size());   // native_first_view_seed: the entry's conversion wait
    }
    // The chain path (native_scene_path) takes the scene and the chain of this present, and keeps its own retained output; the scene
    // retention below is the path it replaces.
    const bool native_chain = REXCVAR_GET(native_scene_path);
    if (native_chain) thps::native_scene_draw::PreloadChainArtifacts();   // idempotent; the draw path never loads files
    std::vector<thps::native_renderer::DrawPacket> chain;
    if (native_chain) chain = std::move(inputs.chain);
    // A present with no new scene recomposes the last scene under the UI, on both paths (RetainScene counts the frame). The chain path
    // needs it as well: until the chain composes, it is the only scene a present without a new one can show.
    const bool has_new_scene = !scene.empty();
    if (native_chain) {
        // Diagnostic: the scene and chain ordinals of the first three presents that carry a chain (each op's output and sources).
        static std::atomic<std::uint32_t> windows_logged{0};
        if (!chain.empty() && windows_logged.fetch_add(1, std::memory_order_relaxed) < 3u) {
            std::string ids;
            for (const auto& op : chain) {
                ids += std::to_string(op.draw_id);
                if (op.postfx_graph) {
                    ids += ":" + std::to_string(op.postfx_graph->target.surface) + "/" + std::to_string(op.postfx_graph->target.color) + "/" +
                           std::to_string(op.postfx_graph->target.depth);
                    for (const auto& src : op.postfx_graph->sources)
                        if (src) ids += " <" + std::to_string(src->target.surface) + "@" + std::to_string(src->order);
                }
                ids += "  ";
            }
            std::string scene_ids;
            for (const auto& s : scene) scene_ids += std::to_string(s.draw_id) + " ";
            REXLOG_INFO("native chain window: present={} scene=[{}] chain=[{}]", g_presents, scene_ids, ids);
        }
    }
    const auto retain_started = std::chrono::steady_clock::now();
    RetainScene(scene, resolves);
    fnote.scene = scene.size();
    fnote.scene_frame = scene.empty() ? 0u : scene.front().frame_id;
    fnote.chain = chain.size();
    if (!mark_label.empty()) LogMarkPairs(mark_label, scene);
    // The scene goes back into the store when this present is done with it, on every way out of the block.
    struct StoreScene {
      thps::native_scene_draw::SceneFrame& scene;
      ~StoreScene() {
        if (!scene.empty()) g_scene_retained = std::move(scene);
      }
    } store_scene{scene};
    g_t_retain_ns += std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - retain_started).count());
    std::vector<thps::native_renderer::DrawPacket> pass;
    pass.reserve(g_ui_retained.size() + 1);
    auto clear_packet = bootstrap;
    if (REXCVAR_GET(native_ui_debug_white)) {
      clear_packet.initial_clear = thps::native_renderer::DrawPacket::AttachmentClear{};
      clear_packet.initial_clear->color = {255, 255, 255, 255};
    }
    clear_packet.draw_id = 1;
    clear_packet.resource_generation = 1;
    pass.push_back(clear_packet);
    // Draw identities are ordered through the pass: the clear is 1, the list follows (2 + index, as it was built), and the RT0
    // mark, when on, is last, so the menu's own draws keep their ids and their order.
    std::uint64_t next_id = 2;
    if (ui_live && !ui_unchained_skip) {
      const bool stale_cover_skip = REXCVAR_GET(native_ui_stale_cover_skip) && new_scene && !ui_arrived;
      // native_late_retained_ui_order: the packets under the late draws' place in this same list, on a present that brings a scene and no UI.
      const bool under_late = new_scene && !ui_arrived && g_late_placed_list == g_ui_retained_present && g_late_placed_first > 0;
      std::uint32_t under_late_count = 0;
      for (const auto& packet : g_ui_retained)
        if (under_late && packet.ui_position >= 0 && packet.ui_position < g_late_placed_first) ++under_late_count;
      if (under_late_count != 0u) {
        static std::atomic<std::uint32_t> logged{0};
        const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 32u || (n & (n - 1u)) == 0u)
          REXLOG_INFO("native late retained: present {} composes the list from present {} ({} packets) over a scene without UI; {} packets were under the "
                      "late draws at {}: {} (#{})", g_presents, g_ui_retained_present, g_ui_retained.size(), under_late_count, g_late_placed_first,
                      REXCVAR_GET(native_late_retained_ui_order) ? "not composed" : "composed", n);
      }
      for (const auto& packet : g_ui_retained) {
        if (under_late_count != 0u && REXCVAR_GET(native_late_retained_ui_order) && packet.ui_position >= 0 && packet.ui_position < g_late_placed_first) {
          ++fnote.ui_skip_under;
          continue;
        }
        if (stale_cover_skip && UiPacketCoversFrameOpaque(packet)) {
          ++fnote.ui_skip_cover;
          static std::atomic<std::uint32_t> logged{0};
          const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
          if (n <= 8u || (n & (n - 1u)) == 0u)
            REXLOG_INFO("native ui: retained full-frame opaque packet not composed over a new scene without UI at present {} (#{})", g_presents, n);
          continue;
        }
        auto copy = packet;
        copy.draw_id = next_id++;
        pass.push_back(std::move(copy));
      }
    }
    if (thps::report_pack::NoticeActive()) {
      // The capture's confirmation, top-left: the presenter's colour strip and, under it, "PACK <n>" - the pack's number in this run, which is its position
      // in profile/reports/ - so the player can name a pack by what the screen said. Drawn for three seconds of wall-clock time.
      auto notice = BuildRt0DebugPacket(bootstrap, 8.f, 8.f, 188.f, 40.f);
      notice.draw_id = next_id++;
      pass.push_back(std::move(notice));
      auto text = BuildNoticeTextPacket(bootstrap, 10.f, 48.f, 4.f, "PACK " + std::to_string(thps::report_pack::NoticePackNumber()));
      text.draw_id = next_id++;
      pass.push_back(std::move(text));
    }
    if (REXCVAR_GET(native_rt0_debug) && g_rt0_resolves.load(std::memory_order_relaxed) != 0) {
      // A tile in the bottom-right corner, where the menu draws nothing, so the mark shows whatever the title draws below it.
      const float frame_w = float(bootstrap.width), frame_h = float(bootstrap.height);
      auto rt0 = BuildRt0DebugPacket(bootstrap, frame_w - 320.f, frame_h - 180.f, frame_w, frame_h);
      rt0.draw_id = next_id++;
      pass.push_back(std::move(rt0));
    }
    // The chain path: a present with a new scene and chain ops composes the chain; one without a new scene composes the UI over the
    // retained chain output. Otherwise the composition below is the one it always was.
    std::optional<thps::native_renderer::Image> chained;
    fnote.ui_composed = pass.size() - 1u;
    fnote.path = !scene.empty() ? (has_new_scene ? "scene" : "scene-retained") : "ui-only";
    if (flk_on && REXCVAR_GET(native_flicker_capture_packets)) {
      std::string& list = fnote.packets;
      list += std::format("present {} scene {} (new {}) ui {}\n", g_presents, scene.size(), has_new_scene ? 1 : 0, pass.size());
      const auto one = [&](const char* from, const DrawPacket& packet) {
        float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
        bool spanned = false;
        if (packet.stride >= 16u && packet.vertices.size() >= packet.stride)
          for (std::size_t at = 0; at + 15u < packet.vertices.size(); at += packet.stride) {
            float x = 0.f, y = 0.f;
            std::memcpy(&x, packet.vertices.data() + at, sizeof(x));
            std::memcpy(&y, packet.vertices.data() + at + 4u, sizeof(y));
            if (!spanned) { x0 = x1 = x; y0 = y1 = y; spanned = true; }
            else { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
          }
        const unsigned alpha = packet.stride >= 20u && packet.vertices.size() >= 20u ? packet.vertices[19] : 256u;
        list += std::format(" {} id={} abi={} vs={:016X} ps={:016X} tgt={:08X} {}x{} idx={} verts=({:.0f},{:.0f}..{:.0f},{:.0f}) a0={} uipos={} uib={} tex=[", from,
                            packet.draw_id, unsigned(packet.abi), packet.vertex_shader.source_hash, packet.pixel_shader.source_hash,
                            packet.attachment_target ? packet.attachment_target->surface : 0u, packet.width, packet.height, packet.indices.size(), x0, y0,
                            x1, y1, alpha, packet.ui_position, packet.ui_batches);
        for (std::size_t i = 0; i < packet.textures.size(); ++i)
          list += std::format("{}{}x{}@{:08X}", i ? "," : "", packet.textures[i].width, packet.textures[i].height, packet.textures[i].guest_address);
        list += "]\n";
      };
      // Depth-only (shadow) packets are counted, not listed: the colour passes and the UI decide what the frame shows. A level's scene (over 96
      // packets) lists only its UI-placed and late draws.
      std::size_t depth = 0, unlisted = 0;
      const bool small = scene.size() <= 96u;
      for (const auto& packet : scene) {
        if (IsDepthScenePacket(packet)) { ++depth; continue; }
        if (!small && packet.ui_position < 0 && packet.ui_batches < 0) { ++unlisted; continue; }
        one(packet.chain_op ? "chain" : "scene", packet);
      }
      if (depth != 0u || unlisted != 0u) list += std::format(" depth packets {}, other scene packets not listed {}\n", depth, unlisted);
      for (const auto& packet : pass) one("ui", packet);
    }
    if (native_chain && has_new_scene && !chain.empty()) {
      // The chain is parked (native_chain_compose=false): the records are kept and the scene composition below presents the frame.
      if (REXCVAR_GET(native_chain_compose))
        chained = ComposeChainFrame(session, scene, chain, pass, bootstrap, frame_pixels, g_presents + 1);
    } else if (native_chain && !has_new_scene) {
      chained = ComposeChainUiOnly(session, pass, frame_pixels, g_presents + 1);
    }
    if (REXCVAR_GET(native_root_snapshot) && scene.empty()) DropRootPlaceholders(pass);
    if (chained) fnote.path = has_new_scene ? "chain" : "chain-ui";
    if (chained) {
      frame = std::move(*chained);
    } else if (!scene.empty()) {
      const auto compose_started = std::chrono::steady_clock::now();
      // The chain root snapshot (opt-in) reads the scene back, so it runs on mark presents only: no per-present readback.
      const std::size_t cut = (REXCVAR_GET(native_root_snapshot) && frame_pixels) ? RootCut(resolves, scene.size()) : std::string::npos;
      if (cut != std::string::npos && scene.front().attachment_target) {
        frame = ComposeRootSnapshotFrame(session, scene, cut, pass, bootstrap, frame_pixels);
      } else {
        if (REXCVAR_GET(native_root_snapshot)) DropRootPlaceholders(pass);
        frame = ComposeSceneFrame(session, scene, pass, bootstrap, frame_pixels, &resolves, has_new_scene);
      }
      if (report_capture) {
        // native_pack_display_gamma: the pack shows what the window shows (the readback is taken before the present's ramp pass).
        std::vector<std::uint8_t> pack_rgba;
        if (REXCVAR_GET(native_pack_display_gamma) && !frame.rgba.empty()) {
          pack_rgba = frame.rgba;
          thps::native_renderer::apply_display_gamma(pack_rgba);
        }
        const auto& pack_pixels = pack_rgba.empty() ? frame.rgba : pack_rgba;
        const std::string folder =
            thps::report_pack::Capture(pack_pixels.empty() ? nullptr : pack_pixels.data(), frame.width, frame.height, g_presents, scene, pass);
        if (!folder.empty()) thps::native_scene_draw::SetPackTraceFile(folder + "/trace.txt");
        // The two shadow cascades of this frame, as the receivers see them (cascade 0 is fetch 14): what the casters actually wrote.
        if (!folder.empty())
          for (std::size_t cascade = 0; cascade < 2; ++cascade) {
            try {
              const auto image = session.read_shadow_cascade(cascade);
              if (!image.rgba.empty())
                thps::png::WritePngRgba(folder + "/cascade" + std::to_string(cascade) + ".png", image.rgba.data(), image.width, image.height, true);
              if (!image.depth.empty())   // the raw depths, the emulated packs' thp8-shadow-fetch14/15 counterpart
                std::ofstream(folder + "/cascade" + std::to_string(cascade) + "-" + std::to_string(image.width) + "x" + std::to_string(image.height) + ".r32f",
                              std::ios::binary)
                    .write(reinterpret_cast<const char*>(image.depth.data()), std::streamsize(image.depth.size() * sizeof(float)));
            } catch (const std::exception& error) {
              REXLOG_INFO("report pack: cascade {} readback failed: {}", cascade, error.what());
            }
          }
        if (!folder.empty() && REXCVAR_GET(native_cascade_burst) > 0) {
          g_cascade_burst_folder = folder + "/burst";
          g_cascade_burst_left = REXCVAR_GET(native_cascade_burst);
          std::error_code ignored;
          std::filesystem::create_directories(g_cascade_burst_folder, ignored);
        }
        if (!folder.empty() && REXCVAR_GET(native_clothing_vertex_dump)) {
          std::error_code ignored;
          std::filesystem::create_directories(folder + "/clothing-vb", ignored);
          thps::native_renderer::set_clothing_vertex_dump(folder + "/clothing-vb", true);
        }
        if (!folder.empty() && REXCVAR_GET(native_renderdoc_frames) > 0) TriggerRenderDocCapture(folder + "/rdoc", REXCVAR_GET(native_renderdoc_frames));
        if (!folder.empty() && REXCVAR_GET(native_pack_frame_burst) > 0) {
          g_pack_burst_folder = folder + "/frames";
          g_pack_burst_left = REXCVAR_GET(native_pack_frame_burst);
          g_pack_burst_frames.clear();
          g_pack_burst_frames.push_back({g_presents, frame.width, frame.height, pack_pixels});
          if (REXCVAR_GET(native_clothing_bind_log)) {
            if (REXCVAR_GET(native_clothing_vertex_dump)) {
              std::error_code ignored;
              std::filesystem::create_directories(folder + "/clothing-vb", ignored);
              thps::native_renderer::set_clothing_bind_dump(folder + "/clothing-vb");
            }
            thps::native_renderer::set_clothing_bind_window(true);
          }
        }
      }
      // The frames after a pack: one screenshot cannot show a glitch that lasts a frame. Each later present with a new
      // scene is kept; the folder is written once the burst is full, named by present so a skipped scene shows as a gap.
      if (g_pack_burst_left > 0 && !report_capture && !frame.rgba.empty()) {
        g_pack_burst_frames.push_back({g_presents, frame.width, frame.height, frame.rgba});
        if (REXCVAR_GET(native_pack_display_gamma)) thps::native_renderer::apply_display_gamma(g_pack_burst_frames.back().rgba);
        // native_clothing_draw_log: which title frame each burst present composed, for the per-draw lines (frame=...) of the backend.
        if (REXCVAR_GET(native_clothing_draw_log) && !scene.empty())
          REXLOG_INFO("clothing burst: present {} composed frame {}", g_presents, scene.front().frame_id);
        if (REXCVAR_GET(native_clothing_bind_log)) {
          std::error_code ignored;
          std::filesystem::create_directories(g_pack_burst_folder, ignored);
          try {
            session.check_clothing_binds(g_pack_burst_folder);
          } catch (const std::exception& error) {
            REXLOG_INFO("clothing bind check failed: {}", error.what());
          }
          if (g_pack_burst_left == 1) {
            thps::native_renderer::set_clothing_bind_window(false);
            thps::native_renderer::set_clothing_bind_dump({});
          }
        }
        if (--g_pack_burst_left == 0) {
          std::error_code ignored;
          std::filesystem::create_directories(g_pack_burst_folder, ignored);
          for (std::size_t index = 0; index < g_pack_burst_frames.size(); ++index) {
            const auto& kept = g_pack_burst_frames[index];
            char name[64];
            std::snprintf(name, sizeof name, "/frame%zu-present%llu.png", index, static_cast<unsigned long long>(kept.present));
            if (!kept.rgba.empty()) thps::png::WritePngRgba(g_pack_burst_folder + name, kept.rgba.data(), kept.width, kept.height, true);
          }
          REXLOG_INFO("report pack: {} burst frames written to {}", g_pack_burst_frames.size(), g_pack_burst_folder);
          if (REXCVAR_GET(native_clothing_vertex_dump)) thps::native_renderer::set_clothing_vertex_dump({}, false);
          g_pack_burst_frames.clear();
        }
      }
      // Measurement (native_cascade_burst): cascade 0 of each of the frames after a pack, to see whether the shadow map itself changes from one
      // frame to the next while the receivers flicker (the skater's clothing, his feet, far objects - all at once).
      if (g_cascade_burst_left > 0 && !report_capture) {
        // Both cascades (fetch 14 is cascade 0, fetch 15 cascade 1: the receivers sample cascade 1 first, under their predicate).
        for (std::size_t cascade = 0; cascade < 2; ++cascade) {
          try {
            const auto image = session.read_shadow_cascade(cascade);
            if (!image.depth.empty()) {
              char name[80];
              std::snprintf(name, sizeof name, "/cascade%zu-%03u-present%llu-%ux%u.r32f", cascade,
                            REXCVAR_GET(native_cascade_burst) - g_cascade_burst_left, static_cast<unsigned long long>(g_presents), image.width,
                            image.height);
              std::ofstream(g_cascade_burst_folder + name, std::ios::binary)
                  .write(reinterpret_cast<const char*>(image.depth.data()), std::streamsize(image.depth.size() * sizeof(float)));
            }
          } catch (const std::exception& error) {
            REXLOG_INFO("cascade burst: cascade {} readback failed: {}", cascade, error.what());
          }
        }
        --g_cascade_burst_left;
      }
      const auto compose_ns = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - compose_started).count());
      thps::native_scene_draw::NoteComposition(compose_ns);
      g_t_compose_ns += compose_ns;
      ++g_t_scene_presents;
      // The frame's packets, written beside the PNG: which draw drew the black rectangle (or the noisy patch) is read from this list - its rectangle and
      // the guest surface its texture was copied from - not guessed from a texture size several families share. Written for the first inset frame and for
      // every mark, because a mark is how a user points at a surface: the label names the packets of the very present the image came from.
      if (frame_pixels_own || want_pixels) {
        std::string list;
        const auto note = [&](const char* from, const thps::native_renderer::DrawPacket& packet) {
          // A UI packet's vertices are host-order floats at 0,4,8,12 with a 28-byte stride, so their span is where the packet actually draws - the viewport of every
          // packet is the whole frame, and the rectangle in the image comes from the geometry.
          float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
          bool spanned = false;
          if (packet.stride >= 16u && packet.vertices.size() >= packet.stride) {
            for (std::size_t at = 0; at + 15u < packet.vertices.size(); at += packet.stride) {
              float x = 0.f, y = 0.f;
              std::memcpy(&x, packet.vertices.data() + at, sizeof(x));
              std::memcpy(&y, packet.vertices.data() + at + 4u, sizeof(y));
              if (!spanned) { x0 = x1 = x; y0 = y1 = y; spanned = true; }
              else { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
            }
          }
          list += std::format("{} abi={} rect=({:.0f},{:.0f} {:.0f}x{:.0f}) verts=({:.0f},{:.0f}..{:.0f},{:.0f}) sc=({},{}..{},{}) {}x{} draw={} tex=[", from,
                              static_cast<unsigned>(packet.abi), packet.viewport[0], packet.viewport[1], packet.viewport[2], packet.viewport[3], x0, y0, x1, y1,
                              packet.scissor[0], packet.scissor[1], packet.scissor[2], packet.scissor[3], packet.width, packet.height, packet.draw_id);
          for (std::size_t i = 0; i < packet.textures.size(); ++i) {
            const auto& texture = packet.textures[i];
            list += std::format("{}{}x{}@{:08X}", i ? "," : "", texture.width, texture.height, texture.guest_address);
          }
          list += "]\n";
        };
        for (const auto& packet : scene) note("scene", packet);
        for (const auto& packet : pass) note("ui", packet);
        const std::string name = mark_label.empty() ? "inset-" + std::to_string(g_presents) + "-packets.txt" : mark_label + "-packets.txt";
        if (std::ofstream out(MarkDirectory() + "/" + name); out) out << list;
      }
    } else if (frame_pixels) {
      // Per-capture state, logged before the pass, so a zero image can be attributed rather than guessed at: how many packets the
      // frame built and at which present. "Nothing non-black" is only meaningful next to the packet count.
      if (frame_pixels_own)
        REXLOG_INFO("native capture: present={} capt={} packets={}", g_presents,
                    g_capture_count.load(std::memory_order_relaxed), pass.size() - 1);
      try {
        frame = session.render_pass(std::span(pass.data(), pass.size()));
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
          REXLOG_INFO("native ui: capture pass with {} packets (clear={})", pass.size(),
                      pass.front().initial_clear.has_value());
        }
      } catch (const std::exception& error) {
        REXLOG_WARN("native ui: capture pass rejected: {}", error.what());
      }
      // Once per run: the first captured frame's glyph quads, for matching each captured glyph to its sheet cell.
      if (frame_pixels_own && g_capture_count.load(std::memory_order_relaxed) == 0)
        DumpCapturePackets(pass, REXCVAR_GET(native_mark_capture_dir) + "/capture-packets.txt");
    } else {
      try {
        frame = session.render_pass_gpu_only(std::span(pass.data(), pass.size()));
      } catch (const std::exception& error) {
        // A composition the backend refuses must not stop the window: present the clear for this frame and drop the UI list.
        if (pass.size() <= 1) throw;
        static std::atomic<std::uint32_t> fallbacks{0};
        if (fallbacks.fetch_add(1, std::memory_order_relaxed) < 8) {
          REXLOG_WARN("native ui: composed frame refused, presenting the clear and dropping the UI: {}", error.what());
        }
        g_ui_retained.clear();
        pass.resize(1);
        frame = session.render_pass_gpu_only(std::span(pass.data(), pass.size()));
      }
    }
  }
  // The inset frame, written as a PNG (native_capture_inset_frames): the black area's rectangle is read from this image, not inferred from the
  // draw list. Bounded by the cvar and only while a small pass is in the frame; the readback it forces is per dump, not per present.
  if (inset_capture && !want_pixels && !frame.rgba.empty() && frame.width != 0 && frame.height != 0) {
    const std::string path = MarkDirectory() + "/inset-" + std::to_string(g_presents) + ".png";
    if (thps::png::WritePngRgba(path, frame.rgba.data(), frame.width, frame.height, true)) {
      const std::uint32_t count = g_inset_dumps.fetch_add(1, std::memory_order_relaxed) + 1;
      REXLOG_INFO("native presenter: inset frame {} ({}x{}, present {}, {} of {})", path, frame.width, frame.height, g_presents, count,
                  REXCVAR_GET(native_capture_inset_frames));
    } else {
      REXLOG_WARN("native presenter: inset frame {} could not be written ({}x{}, {} bytes)", path, frame.width, frame.height, frame.rgba.size());
    }
  }
  // Slice 2: submit the title's own text batch on top of the clear, and let a capture take *that* frame - the point of the
  // slice is a PNG with glyphs, not another clear. On failure the clear frame stands, so a bad atlas or a rejected packet
  // costs a frame rather than the process.
  if (want_pixels) {
    // The alpha distribution, logged when a capture is actually taken rather than on the first presents - the earlier
    // placement printed during boot, before any UI draw, which is why it always read zero.
    static std::atomic<std::uint32_t> reported{0};
    if (reported.fetch_add(1, std::memory_order_relaxed) < 8) {
      REXLOG_INFO("native ui: alpha buckets 0={} 1-3f={} 40-7f={} 80-bf={} c0-ff={} last_alpha=0x{:02X}",
                  thps::ui_batch::AlphaBucket(0), thps::ui_batch::AlphaBucket(1), thps::ui_batch::AlphaBucket(2),
                  thps::ui_batch::AlphaBucket(3), thps::ui_batch::AlphaBucket(4), thps::ui_batch::LastAlpha());
    }
  }
  // Mark capture: the image the presenter is about to present, written as a PNG. Off the hot path and bounded - the
  // capture directory comes from the environment, only every 300th presented frame is written, and at most eight files
  // per run - because the point is evidence per mark, not a video.
  // A cvar, not an environment variable: the title runs under `systemd-run --user --scope`, and an exported variable
  // did not reach the child (a capture-capable build produced zero files with the variable set). A cvar travels in the
  // argv the runner already constructs.
  if (want_pixels) thps::native_renderer::apply_display_gamma(frame.rgba);   // captures show what the window shows (native_display_gamma)
  if (want_pixels && !mark_label.empty()) {
    const std::string path = MarkDirectory() + "/" + mark_label + "_native.png";
    if (!frame.rgba.empty() && frame.width != 0 && frame.height != 0 && thps::png::WritePngRgba(path, frame.rgba.data(), frame.width, frame.height, true)) {
      REXLOG_INFO("native presenter: mark capture {} ({}x{}, present {})", path, frame.width, frame.height, g_presents);
    } else {
      REXLOG_WARN("native presenter: mark capture {} could not be written (frame {}x{}, {} bytes)", path, frame.width, frame.height, frame.rgba.size());
    }
  } else if (want_pixels) {
    const std::string capture_dir = REXCVAR_GET(native_mark_capture_dir);
    static std::atomic<std::uint32_t> captured{0};
    {
      const std::uint32_t index = g_capture_count.fetch_add(1, std::memory_order_relaxed);
      if (!frame.rgba.empty() && frame.width != 0 && frame.height != 0) {
        const std::string path = capture_dir + "/frame-" + std::to_string(index) + ".png";
        if (thps::png::WritePngRgba(path, frame.rgba.data(), frame.width, frame.height, true)) {
          REXLOG_INFO("native presenter: captured {} ({}x{}, present {})", path, frame.width, frame.height,
                      g_presents);
        } else {
          REXLOG_WARN("native presenter: could not write {}", path);
        }
      }
    }
  }
  if (flk_on) {
    // One row per present: the frame shrunk (box filter) into frames.raw, or the offset of an identical earlier frame (dup_of), or none for a
    // present that showed the last composed frame again (submitted=0) or whose pass gave no pixels.
    std::vector<std::uint8_t> rgb;
    std::uint32_t tw = 0, th = 0;
    double luma = -1.0, dark = -1.0;
    std::int64_t offset = -1, dup_of = -1;
    if (!frame.rgba.empty() && frame.width != 0u && frame.height != 0u && frame.rgba.size() >= std::size_t(frame.width) * frame.height * 4u) {
      const std::uint32_t s = std::clamp<std::uint32_t>(REXCVAR_GET(native_flicker_capture_scale), 1u, 8u);
      tw = frame.width / s;
      th = frame.height / s;
      std::vector<std::uint8_t> thumb(std::size_t(tw) * th * 4u, 255u);
      for (std::uint32_t y = 0; y < th; ++y)
        for (std::uint32_t x = 0; x < tw; ++x)
          for (std::uint32_t c = 0; c < 3u; ++c) {
            std::uint32_t sum = 0;
            for (std::uint32_t dy = 0; dy < s; ++dy) {
              const std::uint8_t* row = frame.rgba.data() + (std::size_t(y * s + dy) * frame.width + x * s) * 4u + c;
              for (std::uint32_t dx = 0; dx < s; ++dx) sum += row[dx * 4u];
            }
            thumb[(std::size_t(y) * tw + x) * 4u + c] = std::uint8_t(sum / (s * s));
          }
      // The window shows the frame through the display ramp; a mark's readback already went through it above.
      if (!want_pixels) thps::native_renderer::apply_display_gamma(thumb);
      rgb.resize(std::size_t(tw) * th * 3u);
      std::uint64_t hash = 1469598103934665603ull, dark_px = 0, luma_sum = 0;
      for (std::size_t i = 0, n = std::size_t(tw) * th; i < n; ++i) {
        const std::uint8_t r = thumb[i * 4u], g = thumb[i * 4u + 1u], b = thumb[i * 4u + 2u];
        rgb[i * 3u] = r;
        rgb[i * 3u + 1u] = g;
        rgb[i * 3u + 2u] = b;
        const std::uint32_t l = (54u * r + 183u * g + 19u * b) >> 8;
        luma_sum += l;
        if (l < 16u) ++dark_px;
        hash = (hash ^ (std::uint64_t(r) | std::uint64_t(g) << 8 | std::uint64_t(b) << 16)) * 1099511628211ull;
      }
      const double n = double(std::size_t(tw) * th);
      luma = double(luma_sum) / n;
      dark = double(dark_px) / n;
      if (hash == g_flicker.last_hash && tw == g_flicker.last_w && th == g_flicker.last_h && g_flicker.last_present >= 0) {
        dup_of = std::int64_t(g_flicker.last_offset);
        rgb.clear();
      } else {
        offset = std::int64_t(g_flicker.raw_offset);
        g_flicker.raw_offset += rgb.size();
        g_flicker.last_hash = hash;
        g_flicker.last_offset = std::uint64_t(offset);
        g_flicker.last_w = tw;
        g_flicker.last_h = th;
        g_flicker.last_present = std::int64_t(g_presents);
      }
    }
    const double ms = double(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000.0;
    std::string row = std::format(
        "{},{},{:.3f},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{:08X},{},{},{:.2f},{:.4f},{},{},{},{}\n", g_flicker.window,
        g_presents, ms, g_swaps_issued.load(std::memory_order_relaxed), g_light_presents_dropped.load(std::memory_order_relaxed), fnote.submitted ? 1 : 0,
        fnote.path, fnote.new_scene ? 1 : 0, fnote.scene_new, fnote.scene, fnote.scene_frame, fnote.chain, fnote.ui_arrived ? 1 : 0, fnote.ui_list,
        fnote.ui_list_size, fnote.ui_age, fnote.ui_expired ? 1 : 0, fnote.ui_composed, fnote.ui_skip_cover, fnote.ui_skip_under, fnote.late_first,
        fnote.bare_run, fnote.movie_run, fnote.movie_frame ? 1 : 0, fnote.movie_quads, fnote.movie_hold ? 1 : 0, fnote.chain_draws, fnote.ui_unchained_skip ? 1 : 0, fnote.has_clear ? 1 : 0, fnote.clear, frame.width, frame.height, luma,
        dark, offset, tw, th, dup_of);
    FlickerWriter::Get().Push(std::move(row), std::move(rgb), std::move(fnote.packets));
    if (--g_flicker.left == 0u) REXLOG_INFO("flicker capture: window {} closes at present {}", g_flicker.window, g_presents);
  }
  return true;
}
#endif

}  // namespace

void NoteRt0Resolve(std::uint32_t device, std::uint32_t texture) {
  g_rt0_device.store(device, std::memory_order_relaxed);
  g_rt0_texture.store(texture, std::memory_order_relaxed);
  g_rt0_resolves.fetch_add(1, std::memory_order_relaxed);
}

void NoteGpuPluginConfigured(bool gpu_plugin_present) {
  g_gpu_plugin_present = gpu_plugin_present;
  // The emulated reference needs the draws' command-ring packets: the native draw and binder bodies leave them out, and with them on every
  // emulated run drew a black world under its UI.
  if (gpu_plugin_present && (REXCVAR_GET(native_d3d_draw) || REXCVAR_GET(native_d3d_binder))) {
    REXCVAR_SET(native_d3d_draw, false);
    REXCVAR_SET(native_d3d_binder, false);
    REXLOG_INFO("presentation decision: the emulated GPU draws, so native_d3d_draw and native_d3d_binder are off");
  }
  // The emulated reference run has no native presenter to take report packs; the pack module polls for itself there.
  if (gpu_plugin_present) thps::report_pack::StartEmulatedCapture();
  // The presentation decision, once, with every input that can differ between machines.
  //
  // A host-green build faulted at frame 1 on the Deck, and the honest way to find out why is a diff of this line
  // rather than a theory: the plugin decision, the session's environment, the video driver and the cvars that gate
  // the retire pacing all appear here, so two machines can be compared field by field.
  const auto env = [](const char* name) -> const char* {
    const char* value = std::getenv(name);
    return value != nullptr ? value : "(unset)";
  };
  REXLOG_INFO("presentation decision: gpu_plugin_present={} native_owns_presentation={} "
              "THPS_NATIVE_PRESENTER={} SDL_VIDEODRIVER={} SDL_VIDEO_DRIVER={} WAYLAND_DISPLAY={} DISPLAY={} "
              "XDG_RUNTIME_DIR={}",
              gpu_plugin_present, !gpu_plugin_present,
#if defined(THPS_NATIVE_PRESENTER)
              1,
#else
              0,
#endif
              env("SDL_VIDEODRIVER"), env("SDL_VIDEO_DRIVER"), env("WAYLAND_DISPLAY"), env("DISPLAY"),
              env("XDG_RUNTIME_DIR"));
}

bool NativeOwnsPresentation() { return !g_gpu_plugin_present; }

#if defined(THPS_NATIVE_PRESENTER)
namespace {
// native_aspect, parsed once (a cvar fixed for the process): 0 stretch, 1 fill, 2 letterbox. An unknown value is stretch, logged.
int AspectMode() {
  static const int mode = [] {
    const std::string value = REXCVAR_GET(native_aspect);
    const int parsed = value == "fill" ? 1 : value == "letterbox" ? 2 : 0;
    if (parsed == 0 && value != "stretch") REXLOG_WARN("native_aspect={}: not stretch, fill or letterbox; using stretch", value);
    REXLOG_INFO("native aspect: {}", parsed == 1 ? "fill" : parsed == 2 ? "letterbox" : "stretch");
    return parsed;
  }();
  return mode;
}
}  // namespace
#endif

bool AspectFillActive() {
#if defined(THPS_NATIVE_PRESENTER)
  return !g_gpu_plugin_present && AspectMode() == 1;
#else
  return false;
#endif
}

double FillSurfaceAspect() {
#if defined(THPS_NATIVE_PRESENTER)
  const auto extent = native_renderer::presentation_extent().load(std::memory_order_relaxed);
  const std::uint32_t w = std::uint32_t(extent >> 32), h = std::uint32_t(extent);
  if (w == 0 || h == 0) return 0.0;
  // A pinned output size (a measurement) is the shape the frame is drawn at.
  const std::uint32_t pw = REXCVAR_GET(native_output_width), ph = REXCVAR_GET(native_output_height);
  return double(pw ? pw : w) / double(ph ? ph : h);
#else
  return 0.0;
#endif
}

void NoteAppWindow(void* native_window) {
  g_app_window.store(native_window, std::memory_order_relaxed);
  if (native_window != nullptr) REXLOG_INFO("native presenter: presenting into the application's own window ({:X})", reinterpret_cast<std::uintptr_t>(native_window));
}

void NoteAppCocoaWindow(void* ns_window, void* metal_layer) {
  g_app_metal_layer.store(metal_layer, std::memory_order_relaxed);
  g_app_window.store(ns_window, std::memory_order_release);
  if (ns_window != nullptr)
    REXLOG_INFO("native presenter: presenting into the application's own Cocoa window (NSWindow {:X}, CAMetalLayer {:X})",
                reinterpret_cast<std::uintptr_t>(ns_window), reinterpret_cast<std::uintptr_t>(metal_layer));
}

void NoteAppWaylandWindow(void* wl_display, void* wl_surface, void* sdl_window) {
  g_app_wayland_display.store(wl_display, std::memory_order_relaxed);
  g_app_sdl_window.store(sdl_window, std::memory_order_relaxed);
  g_app_wayland_surface.store(wl_surface, std::memory_order_release);
  if (wl_surface != nullptr)
    REXLOG_INFO("native presenter: presenting into the application's own Wayland window (wl_surface {:X})", reinterpret_cast<std::uintptr_t>(wl_surface));
}

#ifdef THPS_NATIVE_PRESENTER

bool Started() { return g_presenter != nullptr; }

REXCVAR_DEFINE_BOOL(native_strict_depth_words, false, "Native",
                    "Measurement: compare the title's depth/stencil word whole, against the three observed words, as the scene adapters did before the effective "
                    "state. Reproduces the frame the fix removed (every ground, sky and shadow draw refused after the water drew).");

REXCVAR_DEFINE_BOOL(native_own_window, false, "Native",
                    "Allow the presenter to open a window of its own when the application's window handle is not known at session creation. Off for every player and test run: with it off, a "
                    "missing handle is an error and the run has no picture, which the launchers' single-window check turns into a startup abort. On is for tools that present without the SDK's window.");

REXCVAR_DEFINE_UINT32(native_inject_pass_failure, 0, "Native",
                      "Fault injection: every Nth native pass throws after command recording, to exercise the session's recovery. 0 is off.");

REXCVAR_DEFINE_BOOL(native_async_present, true, "Native",
                    "Compose and present on a thread of its own: the guest captures a frame's inputs at the present (the UI packets, the scene's draws and textures: "
                    "everything that reads live guest memory) and carries on with its next frame while the presenter converts, composes and presents the previous "
                    "one. One frame in flight. Off composes on the guest's thread, as before.");

// Creates the Vulkan session, on the thread that will use it.
void CreateSession() {
  if (!NativeOwnsPresentation() || g_session) return;
  thps::native_cpu_profile::Start();   // measurement only: inert unless native_cpu_profile is set
  thps::native_renderer::strict_depth_words().store(REXCVAR_GET(native_strict_depth_words), std::memory_order_relaxed);
  thps::native_renderer::depth_unorm24().store(REXCVAR_GET(native_depth_unorm24), std::memory_order_relaxed);
  // The session only. `WindowPresenter`'s constructor *requires* a completed target - it throws
  // "Native presentation requires a completed target" when the session has not completed one - and
  // this is called at the first present, before anything has been rendered. Constructing it here threw
  // out of a call with no handler, so the port died with `terminate called after throwing an instance of
  // 'thps::native_renderer::Error'` on the first frame. The presenter is constructed lazily in
  // `PresentFrame`, after the cleared frame below has completed a target.
  thps::native_renderer::RenderSessionOptions session_options;
  session_options.profile = REXCVAR_GET(native_session_profile) || REXCVAR_GET(native_present_timings);   // the per-present CSV reads the phase timers
  session_options.inject_failure_every = REXCVAR_GET(native_inject_pass_failure);
  session_options.texture_create_trace = REXCVAR_GET(native_texture_create_trace);
  session_options.pair_texture_trace = REXCVAR_GET(native_pair_textures);
  session_options.pass_overlap = REXCVAR_GET(native_pass_overlap);
  session_options.pool_retained_targets = REXCVAR_GET(native_pool_retained_targets);
  session_options.chain_one_recording = REXCVAR_GET(native_chain_one_recording);
  thps::native_renderer::trust_admitted_packets_setting() = REXCVAR_GET(native_trust_admitted_packets);
  thps::native_renderer::lean_texture_prefetch_skip_setting() = REXCVAR_GET(native_lean_texture_prefetch_skip);
  thps::native_renderer::packet_prefetch_hot_setting() = REXCVAR_GET(native_packet_prefetch_hot);
  thps::native_renderer::ledger_prefetch_setting() = REXCVAR_GET(native_ledger_prefetch);
  thps::native_renderer::display_gamma_enabled() = REXCVAR_GET(native_display_gamma);
  session_options.translated_set_cache = REXCVAR_GET(native_translated_set_cache);
  session_options.translated_sets_persistent = REXCVAR_GET(native_translated_sets_persistent);
  session_options.translated_binding_memo = REXCVAR_GET(native_translated_binding_memo);
  session_options.translated_lean_path = REXCVAR_GET(native_translated_lean_path);
  session_options.lean_block_reuse = REXCVAR_GET(native_lean_block_reuse);
  session_options.lean_resident_memory = REXCVAR_GET(native_lean_resident_memory);
  session_options.lean_resident_indices = REXCVAR_GET(native_lean_resident_indices);
  session_options.index_resident_slot = REXCVAR_GET(native_index_resident_slot);
  session_options.fetch_resident = REXCVAR_GET(native_fetch_resident);
  session_options.resident_table = REXCVAR_GET(native_resident_table);
  session_options.block_prefetch = REXCVAR_GET(native_block_prefetch);
  session_options.lean_memo_summary = REXCVAR_GET(native_lean_memo_summary);
  session_options.lean_prefetch_fit = REXCVAR_GET(native_lean_prefetch_fit);
  session_options.lean_untextured = REXCVAR_GET(native_lean_untextured);
  session_options.memo_precise_invalidation = REXCVAR_GET(native_memo_precise_invalidation);
  session_options.persistent_cascades = REXCVAR_GET(native_persistent_cascades);
  session_options.lean_lazy_last_use = REXCVAR_GET(native_lean_lazy_last_use);
  session_options.arena_lean_reserve = REXCVAR_GET(native_arena_lean_reserve);
  session_options.target_pool = REXCVAR_GET(native_target_pool);
  session_options.texture_dormant = REXCVAR_GET(native_texture_dormant);
  session_options.texture_dormant_mb = REXCVAR_GET(native_texture_dormant_mb);
  session_options.payload_array_cache = REXCVAR_GET(native_payload_array_cache);
  session_options.texture_upload_batch = REXCVAR_GET(native_texture_upload_batch);
  session_options.texture_upload_helper = REXCVAR_GET(native_texture_upload_helper);
  session_options.memo_preclear = REXCVAR_GET(native_memo_preclear);
  session_options.texture_block_pool = REXCVAR_GET(native_texture_block_pool);
  session_options.texture_preupload = REXCVAR_GET(native_texture_preupload);
  session_options.descriptor_pool_reset = REXCVAR_GET(native_descriptor_pool_reset);
  session_options.descriptor_pool_reserve = REXCVAR_GET(native_descriptor_pool_reserve);
  session_options.translated_pool_reserve = REXCVAR_GET(native_translated_pool_reserve);
  session_options.translated_pool_reserve_sets = REXCVAR_GET(native_translated_pool_reserve_sets);
  thps::native_renderer::descriptor_trace_setting() = REXCVAR_GET(native_descriptor_trace);
  thps::native_renderer::corun_zero_draws_setting() = (REXCVAR_GET(native_corun_idle) & 4u) != 0u;   // diagnostic
  thps::native_renderer::present_mode_setting() = REXCVAR_GET(native_present_mode);
  session_options.texture_preupload_mb = REXCVAR_GET(native_texture_preupload_mb);
  session_options.texture_preupload_keep_ms = REXCVAR_GET(native_texture_preupload_keep_ms);
  session_options.sweep_candidates = REXCVAR_GET(native_sweep_candidates);
  session_options.pipeline_prewarm = REXCVAR_GET(native_pipeline_prewarm);
  session_options.parallel_record = REXCVAR_GET(native_parallel_record);
  session_options.ring_copy_async = REXCVAR_GET(native_ring_copy_async);
  session_options.ring_copy_batch = REXCVAR_GET(native_ring_copy_batch);
  session_options.lean_pre = REXCVAR_GET(native_lean_pre);
  session_options.index_heap_mb = REXCVAR_GET(native_index_heap);
  session_options.index_heap_verify = REXCVAR_GET(native_index_heap_verify);
  session_options.block_heap_mb = REXCVAR_GET(native_block_heap);
  session_options.block_heap_verify = REXCVAR_GET(native_block_heap_verify);
  thps::native_renderer::lean_heap_settings() = {REXCVAR_GET(native_block_heap_cache), REXCVAR_GET(native_block_heap_walk)};
  session_options.record_defer_join = REXCVAR_GET(native_record_defer_join);
#if defined(THPS_P8_SDK_UPSTREAM)
  // Upstream's file sink writes from its own thread (log.file_async, default true), so an info line never blocks the
  // thread that logs it on writeback; the fork-only flush policy has nothing to change.
  if (REXCVAR_GET(native_log_flush_warn))
    REXLOG_INFO("native log flush: native_log_flush_warn has no effect on the upstream SDK (log.file_async writes asynchronously)");
#else
  if (REXCVAR_GET(native_log_flush_warn)) {
    static std::once_flag log_flush_once;
    std::call_once(log_flush_once, [] {
      auto config = rex::LoggingConfig();
      config.flush_level = spdlog::level::warn;
      rex::InitLogging(config);   // re-applies flush_on to every logger, and to those made later
      spdlog::flush_every(std::chrono::seconds(1));
      REXLOG_INFO("native log flush: on warn and every 1 s (native_log_flush_warn)");
    });
  }
#endif
  thps::native_scene_draw::PrewarmRecordPool();   // native_record_pool_prewarm
  thps::native_scene_draw::StartPairPreload();   // native_pair_preload
  thps::native_scene_draw::StartTexturePreconvert();   // native_texture_preconvert
  session_options.pipeline_slow_log_us = REXCVAR_GET(native_pipeline_slow_log_us);
  session_options.vk_pipeline_cache = REXCVAR_GET(native_vk_pipeline_cache);
  if (session_options.vk_pipeline_cache) {
    session_options.vk_pipeline_cache_file = REXCVAR_GET(native_vk_pipeline_cache_file);
    if (session_options.vk_pipeline_cache_file.empty())
      if (auto* runtime = rex::Runtime::instance(); runtime != nullptr && !runtime->user_data_root().empty())
        session_options.vk_pipeline_cache_file = (runtime->user_data_root() / "native-vk-pipeline-cache-v1.bin").string();
    if (const std::string seed = thps::native_scene_draw::SeedDirectory(); !seed.empty())
      session_options.vk_pipeline_cache_seed_file = (std::filesystem::path(seed) / "native-vk-pipeline-cache.bin").string();
  }
  if (session_options.pipeline_prewarm) {
    session_options.pipeline_prewarm_file = REXCVAR_GET(native_pipeline_prewarm_file);
    if (session_options.pipeline_prewarm_file.empty())
      if (auto* runtime = rex::Runtime::instance(); runtime != nullptr && !runtime->user_data_root().empty())
        session_options.pipeline_prewarm_file = (runtime->user_data_root() / "native-pipelines-v1.bin").string();
    // A fresh player starts from the stage's seed (native_seed_dir: seed/native-pipelines-v1.bin, made by a recording run over every zone):
    // copied to the player's file when the player has none, which records from there (the same rule as the preconvert lists and the pair
    // list). Without a seed the first session only records and the second is the first to prewarm.
    if (std::error_code ec; !session_options.pipeline_prewarm_file.empty() && !std::filesystem::exists(session_options.pipeline_prewarm_file, ec))
      if (const std::string seed = thps::native_scene_draw::SeedDirectory(); !seed.empty()) {
        const auto from = std::filesystem::path(seed) / "native-pipelines-v1.bin";
        if (std::filesystem::exists(from, ec)) {
          std::filesystem::create_directories(std::filesystem::path(session_options.pipeline_prewarm_file).parent_path(), ec);
          if (std::filesystem::copy_file(from, session_options.pipeline_prewarm_file, ec))
            REXLOG_INFO("native pipeline prewarm: seeded {} from {}", session_options.pipeline_prewarm_file, from.string());
        }
      }
  }
  // native_template_presenter_state (defined with the draw templates): the presenter acts only on packets the converters gave a state index,
  // which they do only over native_template_bodies.
  session_options.template_presenter_state = REXCVAR_GET(native_template_presenter_state);
  // native_template_fetch_blocks (defined with the draw templates): the converters' template hits make the blocks, the presenter binds them.
  session_options.template_fetch = REXCVAR_GET(native_template_fetch_blocks);
  thps::native_renderer::lean_packed_blocks_setting() = REXCVAR_GET(native_lean_packed_blocks);   // read by the converters from here on
  thps::native_renderer::packet_vector_recycle_setting() = REXCVAR_GET(native_packet_vector_recycle);
  thps::native_scene_draw::ConvertStretchSetting() = REXCVAR_GET(native_convert_stretch) != 0u;   // read by the converters from here on
  thps::native_renderer::convert_quiet_setting() = REXCVAR_GET(native_convert_quiet);   // the conversion's clocks and log-once counters
  thps::native_renderer::deferred_guest_memory_setting() = REXCVAR_GET(native_deferred_guest_memory);
  thps::native_renderer::RenderSession::shadow_preplan_skip_setting() = REXCVAR_GET(native_shadow_preplan_skip);
  thps::native_renderer::RenderSession::depth_history_setting() = REXCVAR_GET(native_depth_history);
  // The converter admits (and so validates) every packet it converts; the adapter's own validation is the same check a second time.
  thps::native_renderer::translated_adapt_validates_setting() = false;
  thps::native_renderer::spirv_shared_scan_setting() = (REXCVAR_GET(native_first_sight_lean) & 1u) != 0u;   // native_first_sight_lean
  thps::native_renderer::first_sight_quiet_setting() = (REXCVAR_GET(native_first_sight_lean) & 2u) != 0u;
  thps::native_renderer::preupload_views_setting() = (REXCVAR_GET(native_first_sight_lean) & 4u) != 0u;
  thps::native_renderer::RenderSession::lean_binding_ids_setting() = REXCVAR_GET(native_lean_binding_ids);
  thps::native_renderer::RenderSession::lean_pipeline_ids_setting() = REXCVAR_GET(native_lean_pipeline_ids);
  thps::native_renderer::RenderSession::lean_records_setting() = REXCVAR_GET(native_lean_records);
  thps::native_renderer::RenderSession::lean_flags_setting() = REXCVAR_GET(native_lean_flags);
  thps::native_renderer::RenderSession::lean_intern_placeholders_setting() = REXCVAR_GET(native_lean_intern_placeholders);
  thps::native_renderer::RenderSession::intern_fast_hash_setting() = REXCVAR_GET(native_intern_fast_hash);
  thps::native_renderer::RenderSession::helpers_claim_join_setting() = REXCVAR_GET(native_helpers_claim_join);
  thps::native_renderer::RenderSession::arena_overlap_setting() = REXCVAR_GET(native_arena_overlap);
  thps::native_renderer::RenderSession::indices_by_reference_setting() = REXCVAR_GET(native_indices_by_reference);
  // native_fetch_resident binds the shared blocks, so it turns them on (without them it would be a silent no-op).
  thps::native_renderer::RenderSession::shared_fetch_block_setting() = REXCVAR_GET(native_shared_fetch_block) || REXCVAR_GET(native_fetch_resident) != 0;
  thps::native_renderer::RenderSession::intern_memo_slots_setting() = REXCVAR_GET(native_intern_memo_slots);
  thps::native_renderer::RenderSession::helper_thread_start_setting() = &thps::native_runtime::HelperThreadStart;
  thps::native_renderer::index_memo_shared_setting() = REXCVAR_GET(native_index_memo_shared);
  thps::native_renderer::index_memo_front_setting() = REXCVAR_GET(native_index_memo_front);
  session_options.parallel_lean_helpers = std::min<uint32_t>(REXCVAR_GET(native_parallel_lean), 8u);
  session_options.pass_scratch_reuse = REXCVAR_GET(native_pass_scratch_reuse);
  session_options.resident_guest_memory = REXCVAR_GET(native_resident_guest_memory);
  session_options.index16 = REXCVAR_GET(native_index16);
  session_options.arena_host_memory = REXCVAR_GET(native_arena_host_memory);
  session_options.parallel_validate_helpers = std::min<uint32_t>(REXCVAR_GET(native_parallel_validate), 8u);
  session_options.parallel_arena_helpers = std::min<uint32_t>(REXCVAR_GET(native_parallel_arena), 8u);
  session_options.gpu_draw_profile_every = REXCVAR_GET(native_gpu_draw_profile);
  session_options.gpu_draw_profile_file = REXCVAR_GET(native_gpu_draw_profile_file);
  session_options.batch_gpu_time_file = REXCVAR_GET(native_batch_gpu_time_file);
  if (session_options.gpu_draw_profile_file.empty()) {
    // Beside the log, so a run folder carries it.
    const std::string log = REXCVAR_QUERY(std::string, log_file);
    const auto slash = log.rfind('/');
    session_options.gpu_draw_profile_file = (slash == std::string::npos ? std::string() : log.substr(0, slash + 1)) + "gpu-draws.txt";
  }
  session_options.native_window = g_app_window.load(std::memory_order_acquire);
  session_options.metal_layer = g_app_metal_layer.load(std::memory_order_relaxed);
  if (void* surface = g_app_wayland_surface.load(std::memory_order_acquire); surface != nullptr) {
    session_options.native_window = nullptr;
    session_options.wayland_surface = surface;
    session_options.wayland_display = g_app_wayland_display.load(std::memory_order_relaxed);
    session_options.window_size_context = g_app_sdl_window.load(std::memory_order_relaxed);
    session_options.window_size = [](void* sdl_window, std::uint32_t* width, std::uint32_t* height) {
      int w = 0, h = 0;
      if (sdl_window != nullptr) SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(sdl_window), &w, &h);
      *width = w > 0 ? std::uint32_t(w) : 0u;
      *height = h > 0 ? std::uint32_t(h) : 0u;
    };
  }
  session_options.allow_own_window = REXCVAR_GET(native_own_window);
  // One window, said out loud. When the application's window handle is not known by the time the session is made there is nothing to present into, and the
  // presenter will not open a second window unless native_own_window asks for one: a run with two windows used to look healthy in the log.
  if (session_options.native_window == nullptr && session_options.wayland_surface == nullptr) {
    if (session_options.allow_own_window)
      REXLOG_WARN("native presenter: no application window handle at session creation; native_own_window=true, so the presenter opens a tool window of its own (not a player configuration)");
    else
      REXLOG_ERROR("native presenter: no application window handle at session creation, and native_own_window is off. There is no window to present into: the run has no picture. This is a "
                   "launcher configuration fault (video_driver must be x11 so the SDK creates its window before the first present), not a renderer fault.");
  }
  g_session = std::make_unique<thps::native_renderer::RenderSession>(session_options);
  // native_stream_tail_pass_helpers: the tail's backlog on the session's pass helpers (the presenter thread calls it from ConvertFrame).
  // Set once (the lambda reads g_session when called), before the session's first present can reach ConvertFrame.
  static const bool tail_parallel_set = [] {
    thps::native_scene_draw::SetTailParallel([](const std::function<void(std::size_t)>& body) { return g_session && g_session->run_on_pass_helpers(body); });
    return true;
  }();
  (void)tail_parallel_set;
}

// The guest's hooks call this at a present. The session is made here (on the guest's thread) when composing is, and on the presenter thread when it is not.
void EnsureStarted() {
  if (NativeOwnsPresentation())
    native_renderer::present_letterbox().store(AspectMode() == 2, std::memory_order_relaxed);
  if (REXCVAR_GET(native_async_present)) {
    if (NativeOwnsPresentation()) thps::native_cpu_profile::Start();
    return;
  }
  CreateSession();
}

// Every present that does not complete is logged with the stage that refused, its message and the present it failed on, and it is
// counted as a skip. Capped, so a failure that repeats every frame cannot flood the log. Before this, a failure was logged once and
// not counted, so a presenter that stopped presenting read as "skipped 0".
void LogPresentFailure(const char* stage, const char* message) {
  static std::atomic<std::uint32_t> failures{0};
  if (failures.fetch_add(1, std::memory_order_relaxed) < 64) {
    REXLOG_ERROR("native presenter: {} refused at present {} (skips {}): {}", stage, g_presents, g_present_skips, message);
  }
}

// A present always completes. When this frame's pass cannot be built or submitted, the window shows the last completed frame and
// the presented count still advances: retirement is released once per present, so a refused pass must not leave the guest waiting
// for a present that will not come. The refusal itself is logged and counted by LogPresentFailure.
std::atomic<std::uint64_t> g_presents_published{0};   // g_presents for the guest's threads (PresentedFrames); the composing thread owns g_presents
void CountPresent() {
  ++g_presents;
  g_presents_published.store(g_presents, std::memory_order_relaxed);
  thps::native_renderer::note_composing_present(g_presents);   // native_clothing_draw_log: the next composition's present number
}

void PresentPreviousFrame() {
  if (g_presenter) {
    try {
      g_presenter->present();
    } catch (const std::exception& error) {
      LogPresentFailure("previous-frame present", error.what());
    }
  }
  CountPresent();
}

// native_present_shown_log: fed by UpdateDisplayLock, one call per timed present.
void WritePresentShown(const thps::native_renderer::PresentTimingSample& sample) {
  static std::FILE* file = nullptr;
  static bool failed = false;
  static double offset_ms = 0.0;   // system_clock epoch ms minus steady ms, taken once
  if (failed) return;
  if (file == nullptr) {
    std::string path = REXCVAR_GET(native_present_timings_file);
#if defined(_WIN32)
    const auto slash = path.find_last_of("/\\");   // a Windows path may use either separator
#else
    const auto slash = path.find_last_of('/');
#endif
    path = (slash == std::string::npos ? std::string() : path.substr(0, slash + 1)) + "shown.csv";
    file = thps::async_io::OpenForWrite(path.c_str(), REXCVAR_GET(native_async_measure_io));
    if (file == nullptr) {
      failed = true;
      return;
    }
    const double sys = double(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) / 1000.0;
    const double ste = double(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000.0;
    offset_ms = sys - ste;
    std::fprintf(file, "start_ms,shown_ms\n");
  }
  std::fprintf(file, "%.3f,%.3f\n", double(sample.present_ns) / 1.0e6 + offset_ms, double(sample.shown_ns) / 1.0e6 + offset_ms);
}

// native_vblank_display_lock, after each window present on the presenter thread: drain the present waiter's samples, take the circular mean
// of the last 32 leads (window-step start to the flip that showed it, modulo a refresh) and hand the DPC a bounded correction toward the
// target lead. Lead too short (presents land just before the flip, where jitter puts two in one refresh) -> shorter periods for a while
// -> the guest's ticks, and the presents that follow them, move earlier against the display.
void UpdateDisplayLock() {
  const std::uint32_t target_us = REXCVAR_GET(native_vblank_display_lock);
  const bool shown_log = REXCVAR_GET(native_present_shown_log);
  if (target_us == 0u && !shown_log) return;
  constexpr double kP = 16667.0;   // us: the DPC's period (frame_lock_wait.h kVblankPeriod)
  constexpr double kTau = 6.283185307179586;
  static std::array<double, 32> leads{};
  static std::uint64_t count = 0, dropped = 0, corrections = 0;
  static std::int64_t applied_us = 0;
  thps::native_renderer::PresentTimingSample sample;
  bool fresh = false;
  while (thps::native_renderer::pop_present_timing(sample)) {
    if (shown_log) WritePresentShown(sample);
    const double d = (double(sample.shown_ns) - double(sample.present_ns)) / 1000.0;
    if (d <= 0.0 || d > 4.0 * kP) {
      ++dropped;
      continue;
    }
    leads[count++ % leads.size()] = std::fmod(d, kP);
    fresh = true;
  }
  if (target_us == 0u || !fresh || count < leads.size()) return;
  double c = 0.0, s = 0.0;
  for (const double lead : leads) {
    c += std::cos(kTau * lead / kP);
    s += std::sin(kTau * lead / kP);
  }
  double mean = std::atan2(s, c) / kTau * kP;
  if (mean < 0.0) mean += kP;
  const double concentration = std::hypot(c, s) / double(leads.size());   // under 0.5 the leads are spread too wide to steer by
  double err = mean - double(target_us);
  if (err > kP / 2.0) err -= kP;
  if (err < -kP / 2.0) err += kP;
  std::int32_t correction = 0;
  if (concentration >= 0.5 && std::abs(err) > 500.0) correction = std::int32_t(std::clamp(err / 16.0, -20.0, 20.0));
  if (correction != 0) {
    g_display_lock_stamp_ns.store(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch()).count()), std::memory_order_relaxed);
    g_display_lock_correction_us.store(correction, std::memory_order_relaxed);
    applied_us += correction;
    ++corrections;
  }
  static std::uint64_t next_log = 0;
  if (count >= next_log) {
    next_log = count + 600;
    REXLOG_INFO("native vblank display lock: {} presents timed ({} dropped), lead mean {:.2f} ms (concentration {:.2f}) against {:.2f}, "
                "error {:+.2f} ms, {} corrections, {:+.2f} ms of grid shift handed to the DPC", count, dropped, mean / 1000.0, concentration,
                double(target_us) / 1000.0, err / 1000.0, corrections, double(applied_us) / 1000.0);
  }
}

// The part of a present that runs where the frame is composed: the pass, the window present and the bookkeeping. `inputs` is what CaptureInputs took from the guest.
// On the guest's thread by default; on the presenter thread with native_async_present.
void RunPresent(PresentInputs& inputs) {
  PresentTimings timings;   // writes this present's row when it goes out of scope, on every way out
  // A lost device cannot present again: the loss was named once with the pass that hung, and every later present only counts. The guest keeps running
  // (retirement is released by CountPresent at the end of the caller), so the title does not stop on a GPU that is already gone.
  if (g_presenting_stopped.load(std::memory_order_relaxed)) {
    CountPresent();
    return;
  }
  if (!g_session) CreateSession();
  if (!g_session) return;
  thps::native_renderer::set_present_capture_tag(g_presents);   // native_flicker_capture: the number presents.csv and the mark logs give this present
  struct DrainCaptures {
    ~DrainCaptures() { DrainPresentCaptures(); }
  } drain_captures;
  // Nothing has been submitted into this session yet, so there is no completed target to present from.
  // Rather than skip - which leaves a window that is up and showing nothing - produce the cleared frame
  // the presenter needs: an empty ordered pass clears the target and completes a
  // submission, which is what `present()` requires. This is the native path presenting a frame it owns,
  // not a stand-in for one it does not.
  // Submit on **every** present, not only the first.
  //
  // This was gated on `completed_submissions() == 0`, so after the first frame the presenter re-presented the same
  // completed target forever: the window was a static image, and a capture could only ever see that one frame. The
  // pass is the frame - the guest's clear, once there is one - so it has to be submitted per present for the frame to
  // follow the guest's state.
  // Per-present timing, logged every 60 presents: how long the composition took and how long the window present took. A present that
  // slows down reads differently from one that stops, and only the first can be seen in the frame count.
  static double submit_ms_sum = 0.0, present_ms_sum = 0.0;
  static std::uint64_t timed = 0;
  const auto timing_start = std::chrono::steady_clock::now();
  {
    try {
      if (!SubmitBringupPass(*g_session, inputs)) {
        ++g_present_skips;
        LogPresentFailure("pass", "no bringup frame available");
        PresentPreviousFrame();
        return;
      }
    } catch (const std::exception& error) {
      ++g_present_skips;
      LogPresentFailure("pass", error.what());
      if (thps::native_renderer::DeviceLost()) {
        // ComposeSceneFrame names a loss it sees, with that pass's packets; a loss found anywhere else (a window present) is named here instead.
        if (!g_presenting_stopped.exchange(true))
          REXLOG_ERROR("native presenter: the GPU device is lost ({}); this run cannot present again", error.what());
        PresentPreviousFrame();
        return;
      }
      RecoverFailedSession(*g_session, error.what());
      // Whatever refused this pass may be in the retained UI, which every later present would compose again: drop it. The UI returns with its next arrival,
      // and a frame without it is better than a window that stops.
      g_ui_retained.clear();
      g_force_submit = true;
      PresentPreviousFrame();
      return;
    }
  }
  // Lazy, and inside a handler: the window is opened at the frame boundary, when there is a frame to
  // show, and a backend that refuses to open one must cost a skipped frame rather than the process.
  if (!g_presenter) {
    try {
      thps::native_renderer::request_present_timing(REXCVAR_GET(native_vblank_display_lock) != 0u ||
                                                    REXCVAR_GET(native_present_shown_log));
      thps::native_renderer::request_present_ready_per_image(REXCVAR_GET(native_present_ready_per_image));
      thps::native_renderer::request_clothing_draw_log(REXCVAR_GET(native_clothing_draw_log));
      thps::native_renderer::request_clothing_bind_log(REXCVAR_GET(native_clothing_bind_log));
      if (REXCVAR_GET(native_async_measure_io)) thps::native_renderer::presentation_line_sink() = &thps::async_io::StdoutLine;
      g_presenter = std::make_unique<thps::native_renderer::WindowPresenter>(*g_session);
    } catch (const std::exception& error) {
      ++g_present_skips;
      if (!g_present_error_logged) {
        g_present_error_logged = true;
        REXLOG_ERROR("native presenter: window creation failed: {}", error.what());
      }
      return;
    }
  }
  const auto present_start = std::chrono::steady_clock::now();
  submit_ms_sum += std::chrono::duration<double, std::milli>(present_start - timing_start).count();
  try {
    g_presenter->present();
    CountPresent();
    UpdateDisplayLock();
    present_ms_sum += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - present_start).count();
    {
      const auto frame_done = std::chrono::steady_clock::now();
      g_t_window_ns += std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(frame_done - present_start).count());
      g_t_frame_ns += std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(frame_done - timing_start).count());
    }
    if (++timed % 60 == 0) {
      static std::uint64_t last_calls = 0, last_uploads = 0;
      const std::uint64_t calls = g_ui_atlas_calls.load(std::memory_order_relaxed);
      const std::uint64_t uploads = g_ui_uploads.load(std::memory_order_relaxed);
      REXLOG_INFO("native presenter timing: presents {} (last 60): composition {:.2f} ms, window present {:.2f} ms per frame; "
                  "sheet lookups {}, sheet uploads {}",
                  g_presents, submit_ms_sum / 60.0, present_ms_sum / 60.0, calls - last_calls, uploads - last_uploads);
      last_calls = calls;
      last_uploads = uploads;
      submit_ms_sum = present_ms_sum = 0.0;
    }
    if (g_submissions_since_retire >= kRetireEverySubmissions) {
      try {
        g_session->retire_frame();
        g_submissions_since_retire = 0;
        g_force_submit = true;
      } catch (const std::exception& error) {
        // Retried on the next present: the count is kept, so the ledger is not left growing silently.
        static std::atomic<std::uint32_t> retire_failures{0};
        if (retire_failures.fetch_add(1, std::memory_order_relaxed) < 8) {
          REXLOG_WARN("native presenter: frame retirement refused, retrying: {}", error.what());
        }
      }
    }
    // "PresentedFrames() rising with SkippedPresents() flat" is the health check, and a count nobody prints
    // is no evidence. First frame plus every 300th, so a rising count is
    // visible in the log without turning a 60 Hz loop into a log flood.
    // The first few frames and then every 300th. Printing only the first and every 300th made the
    // count unreadable while the title loads: a guest that presents five frames and one that presents
    // two hundred looked identical, and "is the count rising" is the whole question.
    // RSS beside the frame count: the leak that took the workstation down only appeared once the frame
    // loop iterated, so the growth has to be attributed per presented frame rather than per second.
    if (g_presents % 120 == 0) {
      long rss_kb = 0;
      if (std::FILE* status = std::fopen("/proc/self/status", "r"); status != nullptr) {
        char line[256];
        while (std::fgets(line, sizeof(line), status) != nullptr) {
          if (std::strncmp(line, "VmRSS:", 6) == 0) {
            rss_kb = std::strtol(line + 6, nullptr, 10);
            break;
          }
        }
        std::fclose(status);
      }
      REXLOG_INFO("native presenter: {} frames, RSS {} MB{}", g_presents, rss_kb / 1024,
                  REXCVAR_GET(native_async_present)
                      ? ", async, " + std::to_string(g_light_presents_dropped.load(std::memory_order_relaxed)) + " light presents dropped, guest waited for the presenter " +
                            std::to_string(g_post_waits.load(std::memory_order_relaxed)) + " times (" +
                            std::to_string(g_post_wait_ns.load(std::memory_order_relaxed) / 1000000u) + " ms), presenter-thread guest reads " +
                            std::to_string(thps::native_scene_draw::PresenterGuestReads()) + ", UI packets refused " +
                            std::to_string(g_ui_packets_refused.load(std::memory_order_relaxed))
                      : std::string());
    }
    if (g_presents <= 5 || g_presents % 300 == 0) {
      REXLOG_INFO("native presenter: presented frame {} (skipped {} so far)", g_presents,
                  g_present_skips);
    }
  } catch (const std::exception& error) {
    ++g_present_skips;
    LogPresentFailure("window present", error.what());
  }
}

// The presenter thread (native_async_present): the guest captures a frame's inputs on its own thread at the present (CaptureInputs: everything that reads live guest
// memory), hands them over, and goes on with its next frame while this thread converts, composes and presents the one it handed over. One frame is in flight:
// a present that arrives while the previous frame is still being composed waits for it. Every packet the thread builds is a copy the guest does not touch again, the
// session and the window belong to this thread alone, and the statics RunPresent keeps (the retained UI and scene, the counters) are its alone too.
class PresenterThread {
 public:
  PresenterThread() {
    thread_ = std::thread([this] { Main(); });
    // At exit the thread is left blocked and the session and window are left undestroyed (the process takes them): a destructor running under a thread that is
    // still inside the session would be worse. This runs before the statics' destructors (it is registered after them).
    std::atexit([] { Presenter().Quiesce(); });
  }
  static PresenterThread& Presenter() {
    static PresenterThread* thread = new PresenterThread;   // never destroyed: the thread runs until the process exits
    return *thread;
  }
  void Post(PresentInputs&& inputs) {
    std::unique_lock lock(mutex_);
    // native_present_queue_depth=2: the worker waits only while a frame is already queued behind the one being composed, so a presenter frame
    // that runs past the tick no longer holds the next walk.
    static const bool deep = REXCVAR_GET(native_present_queue_depth) >= 2u;
    if (deep ? (job_.has_value() && !stopping_) : (busy_ && !stopping_)) {
      // One frame in flight: this frame is captured already, but it is not handed over (and the guest not released to build the next one) until the previous
      // frame has been composed. The guest is therefore never more than one frame ahead of the presenter.
      const auto waiting_since = std::chrono::steady_clock::now();
      idle_.wait(lock, [&] { return (deep ? !job_.has_value() : !busy_) || stopping_; });
      g_post_waits.fetch_add(1, std::memory_order_relaxed);
      const auto waited = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - waiting_since).count());
      g_post_wait_ns.fetch_add(waited, std::memory_order_relaxed);
      thps::tail_timing::g_post_wait_ns.fetch_add(waited, std::memory_order_relaxed);
      thps::tail_timing::g_last_post_wait_ns.store(waited, std::memory_order_relaxed);
    } else {
      thps::tail_timing::g_last_post_wait_ns.store(0, std::memory_order_relaxed);
    }
    if (stopping_) return;
    job_ = std::move(inputs);
    busy_ = true;
    busy_flag_.store(true, std::memory_order_relaxed);
    lock.unlock();
    work_.notify_one();
  }
  // Whether a frame is being composed now (read without the lock, to decide whether a present that carries nothing new is worth waiting for).
  bool Busy() const { return busy_flag_.load(std::memory_order_relaxed); }
  void Quiesce() {
    std::unique_lock lock(mutex_);
    stopping_ = true;
    idle_.wait_for(lock, std::chrono::seconds(3), [&] { return !busy_; });
    g_presenter.release();   // intentionally leaked
    g_session.release();
  }

 private:
  void Main() {
    ::pthread_setname_np(::pthread_self(), "thps-present"); thps::native_runtime::AvoidWalkCore();
    thps::native_scene_draw::MarkPresenterThread();   // from here a live guest read on this thread is counted: it must stay 0
    for (;;) {
      PresentInputs inputs;
      {
        std::unique_lock lock(mutex_);
        work_.wait(lock, [&] { return job_.has_value(); });
        inputs = std::move(*job_);
        job_.reset();
      }
      idle_.notify_all();   // depth 2: the queue's place is free once the frame is taken
      try {
        RunPresent(inputs);
      } catch (const std::exception& error) {
        LogPresentFailure("presenter thread", error.what());
      } catch (...) {
        LogPresentFailure("presenter thread", "unknown exception");
      }
      thps::native_runtime::PresenterCoreSchedOnce();   // native_presenter_core_sched: once, after 600 presents
      {
        std::lock_guard lock(mutex_);
        busy_ = job_.has_value();   // depth 2: a frame queued meanwhile keeps the presenter busy
        busy_flag_.store(busy_, std::memory_order_relaxed);
      }
      idle_.notify_all();
    }
  }
  std::mutex mutex_;
  std::condition_variable work_, idle_;
  std::optional<PresentInputs> job_;
  bool busy_ = false, stopping_ = false;
  std::atomic<bool> busy_flag_{false};
  std::thread thread_;
};

void PresentFrame() {
  if (!NativeOwnsPresentation()) return;
  struct Timed {
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    ~Timed() {
      thps::tail_timing::g_present_ns.fetch_add(
          std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count()), std::memory_order_relaxed);
    }
  } timed;
  // The guest's side: everything that reads live guest state is captured here, on the guest's thread.
  PresentInputs inputs = CaptureInputs();
  if (REXCVAR_GET(native_async_present)) {
    // The guest's Present drains the vblank completions queued since its last one back to back, and only the first of them carries a frame. A present with no new
    // scene, no UI and no capture armed shows exactly what the window already shows, so while the presenter is busy it is dropped rather than waited for (the wait
    // would hand the whole overlap back). Counted, and reported with the RSS line.
    const bool light = inputs.ui_packets.empty() && !inputs.scene_queued && inputs.chain.empty() && thps::native_scene_draw::BatchIsEmpty(inputs.batch) &&
                       REXCVAR_GET(native_mark_capture_dir).empty() && !g_mark_pending.load(std::memory_order_acquire);
    if (light && PresenterThread::Presenter().Busy()) {
      g_light_presents_dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    PresenterThread::Presenter().Post(std::move(inputs));
    return;
  }
  RunPresent(inputs);
}

uint64_t PresentedFrames() { return g_presents_published.load(std::memory_order_relaxed); }

void RequestMarkCapture(const std::string& label) {
  if (!NativeOwnsPresentation() || label.empty() || MarkDirectory().empty()) return;
  std::lock_guard lock(g_mark_mutex);
  g_mark_requests.push_back(label);
  g_mark_pending.store(true, std::memory_order_release);
}

void NoteSwapIssued() { g_swaps_issued.fetch_add(1, std::memory_order_acq_rel); }
uint64_t SkippedPresents() { return g_present_skips; }

uint64_t IssuedSwaps() { return g_swaps_issued.load(std::memory_order_acquire); }

#else

// No native renderer in this build: presentation is still the native path's responsibility by the
// policy above, but there is nothing here that can carry it out, and that is exactly what
// `Started()` reporting false means.
bool Started() { return false; }
void EnsureStarted() {}
void PresentFrame() {}
void RequestMarkCapture(const std::string&) {}
uint64_t PresentedFrames() { return 0; }
void NoteSwapIssued() {}
uint64_t IssuedSwaps() { return 0; }
uint64_t SkippedPresents() { return 0; }

#endif  // THPS_NATIVE_PRESENTER

std::int32_t TakeDisplayLockCorrectionUs() {
  const std::int32_t us = g_display_lock_correction_us.exchange(0, std::memory_order_relaxed);
  if (us == 0) return 0;
  const auto now = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  return now - g_display_lock_stamp_ns.load(std::memory_order_relaxed) < 100'000'000ull ? us : 0;   // older than 100 ms: the presenter stopped
}

}  // namespace thps::native_presenter

