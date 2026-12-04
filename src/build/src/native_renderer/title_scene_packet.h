#pragma once
#include "title_scene_inputs.h"

namespace thps::native_renderer {
// Convert owned CPU inputs before indexed submission. Identity (1,1) is a
// placeholder unless a CPU operation supplies the draw ordinal. Frame identity
// remains unbound. Only an explicit no_op reason qualifies an empty result.
struct TitleScenePacketResult {
    std::optional<DrawPacket> packet;
    TitleSceneNoOpReason no_op=TitleSceneNoOpReason::none;
};
TitleScenePacketResult prepare_title_scene_packet(const TitleSceneInputs&);
// Whether conversion elides the default attachment snapshots (see SceneMaterialCapture::elide_default_snapshots). On by default;
// the verifier turns it off to build the reference packet. The scene path is single-threaded, so the switch is not synchronised.
bool& elide_default_snapshots_setting();
// A translated pair's capture reads only the float registers its stages index (the ABI's packed lists), not all 512: the other registers
// are never bound, and reading them cost the conversion pool a vector lookup each (and refused a draw for a register it does not read).
bool& translated_packed_constants_setting();
// Called only after the late adapter independently returns the same outcome
// and its source inputs have joined the owned CPU snapshot.
TitleSceneNoOp bind_title_scene_no_op(const TitleSceneInputs&,TitleSceneNoOpReason,uint64_t order);
// Compact only the adapters' explicit zero-color/one-depth snapshots. Empty
// attachment data is never interpreted as a clear. Releases snapshot capacity.
void compact_title_scene_packet(DrawPacket&);
// Diagnostic bridge: retain CPU payloads, assign the caller's validated GPU
// frame alias, and reject any difference from the existing late adapter result.
// A supplied CPU ordinal must already match; it is never replaced from the GPU.
// The target oracle may come from the independently checked GPU scope, without
// copying the legacy adapter's large initial attachment arrays.
DrawPacket bind_title_scene_packet(const DrawPacket& prepared,const DrawPacket& oracle,uint64_t cpu_order=0,
    std::optional<DrawPacket::AttachmentTarget> oracle_target={});
// Payloads aliased to immutable texture-cache snapshots remain charged there.
size_t title_scene_packet_bytes(const DrawPacket&);
// V1246 measured a dense Funpark interval at 56.2MB of input snapshots and
// more than 67.1MB of converted payloads before the old limit rejected its
// tail. Bound the two lifetimes independently with room for that complete
// interval; the texture cache separately charges shared immutable assets.
constexpr size_t title_scene_queue_component_limit=128*1024*1024;
constexpr bool title_scene_queue_fits(size_t inputs,size_t packets,size_t add_inputs,size_t add_packets) {
    return inputs<=title_scene_queue_component_limit && packets<=title_scene_queue_component_limit &&
        add_inputs<=title_scene_queue_component_limit-inputs && add_packets<=title_scene_queue_component_limit-packets;
}
}
