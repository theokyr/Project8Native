#include "native_retail_clear.h"
#include "native_retail_clear_counters.h"

#include <cassert>
#include <limits>

using namespace thps8::native_render;

static void Put(RetailClearSnapshot& s, uint32_t vertex, uint32_t component, float value) {
  const uint32_t bits = std::bit_cast<uint32_t>(value);
  const uint32_t offset = vertex * 28 + component * 4;
  for (uint32_t byte = 0; byte < 4; ++byte)
    s.payload[offset + byte] = uint8_t(bits >> (24 - 8 * byte));
}

static RetailClearSnapshot Fixture() {
  RetailClearSnapshot s;
  s.vertex_shader = 0x0A6D1DD7767FDF27ull;
  s.pixel_shader = 0x2E372EA28CC404B7ull;
  s.draw_serial = s.capture_serial = 17;
  s.width = 1040; s.height = 584;
  s.primitive = 8; s.vertex_count = 3;
  s.max_index = 0xFFFFFF;
  s.fetch_count = 1; s.fetch_type = 3; s.fetch_endian = 2;
  s.payload_size = 84; s.stride = 28;
  s.rb_modecontrol = 4; s.rb_surface_info = 0x10810410;
  s.rb_blendcontrol[0] = 0x10001;
  s.rb_color_mask = 0xF;
  s.rb_depth_info = 949; s.rb_depthcontrol = 0x8777;
  s.rb_stencilrefmask = 0x00FF0000;
  s.vte = 0x300; s.clip = 0x10000;
  s.vertex_control = 4; s.sc_mode = 0x10000;
  s.half_pixel_offset = true;
  s.scissor_width = s.width; s.scissor_height = s.height;
  s.unconditional = true;
  constexpr float xy[3][2] = {{-.5f, -.5f}, {1039.5f, -.5f}, {-.5f, 583.5f}};
  for (uint32_t v = 0; v < 3; ++v) {
    Put(s,v,0,xy[v][0]); Put(s,v,1,xy[v][1]); Put(s,v,2,1);
    Put(s,v,3,0); Put(s,v,4,0); Put(s,v,5,0); Put(s,v,6,1);
  }
  return s;
}

int main() {
  RetailClearCounters counters;
  counters.Observe({true,true,true,true,true,true,1,1});
  counters.Observe({true,false,true,false,false,false,6,0});
  counters.Observe({true,true,false,false,false,false,1,0});
  counters.Observe({true,true,true,true,true,false,1,5});
  counters.Observe({false,false,false,false,false,false,99,0});
  assert(counters.observed_rectangles == 5 && counters.state_available == 4);
  assert(counters.payload_available == 3 && counters.full_target == 3);
  assert(counters.fresh_full_target == 2 && counters.recognized == 2);
  assert(counters.attempted == 2 && counters.issued == 1 && counters.full_target_issued == 1);
  assert(counters.payload_reasons[1] == 3 && counters.payload_reasons[6] == 1);
  assert(counters.payload_reasons[7] == 1 && counters.backend_reasons[0] == 0);
  assert(counters.backend_reasons[1] == 1 && counters.backend_reasons[5] == 1);
  counters.observed_rectangles = std::numeric_limits<uint64_t>::max();
  counters.Observe({false,false,false,false,true,false,99,99});
  assert(counters.saturated && counters.observed_rectangles == std::numeric_limits<uint64_t>::max());
  assert(counters.payload_reasons[7] == 2 && counters.backend_reasons[10] == 1);
  RetailClearCounters retained_counts;
  retained_counts.Observe({true,true,true,true,true,true,6,1,2,true,8});
  retained_counts.Observe({true,true,true,true,true,true,6,1,1,true,7});
  retained_counts.Observe({true,false,true,false,false,false,6,0,0,true,5});
  assert(retained_counts.payload_available == 2 && retained_counts.fresh_payload_available == 1);
  assert(retained_counts.retained_payload_available == 1 && retained_counts.retained_full_target == 1);
  assert(retained_counts.fresh_full_target == 1 && retained_counts.retained_issued == 1);
  assert(retained_counts.retained_query_attempts == 3 && retained_counts.payload_reasons[6] == 3);
  assert(retained_counts.retained_reasons[5] == 1 && retained_counts.retained_reasons[7] == 1 &&
         retained_counts.retained_reasons[8] == 1);
  retained_counts.Observe({true,false,true,false,false,false,6,0,2,true,8,true});
  assert(retained_counts.retained_proof_rejected == 1 && retained_counts.retained_query_attempts == 4);
  assert(retained_counts.payload_available == 2 && retained_counts.retained_reasons[8] == 2);
  RetailClearCommand out;
  const auto good = Fixture();
  assert(RecognizeRetailClear(good,out));
  assert(out.width == 1040 && out.height == 584 && out.msaa_samples == 2);
  assert(out.depth_base_tiles == 949 && out.color_base_tiles == 0);
  assert(out.color[3] == 1 && out.depth == 1 && out.stencil == 0);
  // V289 raw draw-state observation: a 16-bit vertex ceiling and all raw
  // target write masks. Neither changes this 3-vertex, oC0-only shader draw.
  auto observed = good;
  observed.max_index = 0xFFFF;
  observed.rb_color_mask = 0xFFFF;
  assert(RecognizeRetailClear(observed, out));
  assert(out.draw_serial == good.draw_serial && out.width == 1040);
  // V291 fresh staging observation, reconstructed from geometric facts:
  // upper-left, upper-right, lower-right; depth1 and RGBA all zero. The
  // original packet had already passed CP admission; this fixture assumes
  // the independently proven no-remaining-condition callback contract.
  auto fresh_observed = observed;
  Put(fresh_observed,2,0,1039.5f);
  for (uint32_t vertex=0;vertex<3;++vertex) Put(fresh_observed,vertex,6,0);
  assert(RecognizeRetailClear(fresh_observed,out));
  assert(out.color == (std::array<float,4>{0,0,0,0}));
  assert(out.depth == 1 && out.stencil == 0 && out.msaa_samples == 2);
  fresh_observed.unconditional=false;
  assert(!RecognizeRetailClear(fresh_observed,out));
  assert(out.draw_serial == 0);
  auto reject = [&](RetailClearSnapshot s) {
    out = {}; out.draw_serial = 999; out.width = 777;
    assert(!RecognizeRetailClear(s,out));
    assert(out.draw_serial == 0 && out.width == 0);
  };
  auto retained_good = good;
  retained_good.capture_serial = 0;
  retained_good.payload_kind = RetailClearPayloadKind::kProvenStaging;
  // Upload serial has an independent namespace and may exceed current draw.
  retained_good.staging_proof = {2,17,999,12,3,5,101,0x1000,0x1003,0x10000056};
  assert(RecognizeRetailClear(retained_good,out));
  assert(out.draw_serial == 17);
  auto bad_proof = retained_good;
  bad_proof.capture_serial = 17; reject(bad_proof); // Cannot relabel retained upload.
  bad_proof=retained_good; bad_proof.staging_proof.current_draw_serial=16; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.original_upload_serial=0; reject(bad_proof);
  auto outside_clear_upload = retained_good;
  outside_clear_upload.staging_proof.original_upload_draw_serial = 0;
  assert(RecognizeRetailClear(outside_clear_upload,out));
  assert(out.draw_serial == 17);
  outside_clear_upload.staging_proof.source = 1; reject(outside_clear_upload);
  outside_clear_upload=retained_good;
  outside_clear_upload.staging_proof.original_upload_draw_serial=0;
  outside_clear_upload.staging_proof.original_upload_serial=0; reject(outside_clear_upload);
  bad_proof=retained_good; bad_proof.staging_proof.original_upload_draw_serial=17; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.original_upload_draw_serial=18; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.buffer_generation=0; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.registration_serial=0; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.page_write_sequence=0; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.descriptor_0^=4; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.descriptor_1^=4; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.descriptor_1^=2; reject(bad_proof);
  bad_proof=retained_good; bad_proof.staging_proof.source=3; reject(bad_proof);
  bad_proof=retained_good; bad_proof.payload_kind=RetailClearPayloadKind(99); reject(bad_proof);
  bad_proof=retained_good; bad_proof.unconditional=false; reject(bad_proof);
  auto proven_fresh = retained_good;
  proven_fresh.staging_proof.source = 1;
  proven_fresh.staging_proof.original_upload_draw_serial = 17;
  assert(RecognizeRetailClear(proven_fresh,out));
  proven_fresh.staging_proof.original_upload_draw_serial = 12;
  reject(proven_fresh);
  auto s = good; s.capture_serial++; reject(s);
  s=good; s.draw_serial=s.capture_serial=0; reject(s);
  s=good; s.vertex_shader++; reject(s);
  s=good; s.pixel_shader++; reject(s);
  s=good; s.unconditional=false; reject(s);
  s=good; s.width=0; reject(s);
  s=good; s.height=8193; reject(s);
  s=good; s.width=8192; s.height=1;
  s.scissor_width=8192; s.scissor_height=1;
  s.rb_surface_info=(s.rb_surface_info & ~0x3FFFu)|8192;
  Put(s,1,0,8191.5f); Put(s,2,1,.5f); reject(s);
  s=good; s.width=1; s.height=8192;
  s.scissor_width=1; s.scissor_height=8192;
  s.rb_surface_info=(s.rb_surface_info & ~0x3FFFu)|1;
  Put(s,1,0,.5f); Put(s,2,1,8191.5f); reject(s);
  s=good; s.indexed=true; reject(s);
  s=good; s.processed_index_buffer_type=1; reject(s);
  s=good; s.host_vertex_shader_type=10; reject(s);
  s=good; s.index_offset=1; reject(s);
  s=good; s.max_index=2; reject(s);
  s=good; s.max_index=1; reject(s);
  s=good; s.max_index=0xFFFE; reject(s);
  s=good; s.min_index=1; reject(s);
  s=good; s.payload_size=83; reject(s);
  s=good; s.fetch_endian=0; reject(s);
  s=good; s.fetch_count=2; reject(s);
  s=good; s.stride=36; reject(s);
  s=good; s.clip=0; reject(s);
  s=good; s.clip|=1; reject(s);
  s=good; s.vte|=1; reject(s);
  s=good; s.sc_mode|=1; reject(s);
  s=good; s.window_offset=1; reject(s);
  s=good; s.half_pixel_offset=false; reject(s);
  s=good; s.vertex_control|=1; reject(s);
  s=good; s.scissor_width--; reject(s);
  s=good; s.scissor_x=1; reject(s);
  s=good; s.rb_modecontrol=6; reject(s);
  s=good; s.rb_color_mask=7; reject(s);
  s=good; s.rb_color_mask=0xFFFE; reject(s);
  s=good; s.rb_color_mask=0xFF; reject(s);
  s=good; s.rb_colorcontrol=8; reject(s);
  s=good; s.rb_blendcontrol[0]=0; reject(s);
  s=good; s.rb_color_info[0]=0x10000; reject(s);
  s=good; s.rb_depth_info|=0x10000; reject(s);
  s=good; s.rb_depthcontrol^=4; reject(s);
  s=good; s.rb_stencilrefmask=0x007F0000; reject(s);
  s=good; s.rb_surface_info^=1; reject(s);
  s=good; s.rb_surface_info|=0x30000; reject(s);
  s=good; Put(s,0,0,std::numeric_limits<float>::quiet_NaN()); reject(s);
  s=good; Put(s,0,0,std::numeric_limits<float>::infinity()); reject(s);
  s=good; Put(s,0,0,0); reject(s); // Missing half-pixel coverage.
  s=good; Put(s,1,0,-.5f); reject(s); // Duplicate corner.
  s=good; Put(s,1,2,0); reject(s); // Varying depth.
  s=good; Put(s,1,3,1); reject(s); // Varying color.
  s=good; for(uint32_t v=0;v<3;++v) Put(s,v,2,.5f); reject(s);
  s=good; for(uint32_t v=0;v<3;++v) Put(s,v,6,.5f); reject(s);
  s=good; s.clip=0x90000; assert(RecognizeRetailClear(s,out));
  // The remaining distinct corner replaces any one corner without changing
  // the full rectangle. Input order is not a retained geometry pointer.
  s=good; Put(s,0,0,1039.5f); Put(s,0,1,583.5f);
  assert(RecognizeRetailClear(s,out));
  // All six input permutations retain the unique longest diagonal for the
  // observed extent; the guest rectangle GS rotates around that edge.
  constexpr uint32_t permutations[6][3] = {
      {0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
  for (const auto& permutation : permutations) {
    s=good;
    for (uint32_t v=0;v<3;++v)
      for (uint32_t byte=0;byte<28;++byte)
        s.payload[v*28+byte]=good.payload[permutation[v]*28+byte];
    assert(RecognizeRetailClear(s,out));
  }
}
