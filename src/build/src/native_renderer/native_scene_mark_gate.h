#pragma once
#include <cstdint>
#include <limits>
#include <string_view>

namespace thps::native_renderer {
// Pair discovery and pose qualification may occur in either draw order. Keep
// only the current frame's exact pair, and release once both facts are known.
// This arms a future capture; the exported frame still needs its own witness.
class NativeScenePairPoseJoin {
public:
    void Reset() noexcept {*this=NativeScenePairPoseJoin{};}
    bool Observe(uint64_t frame,bool exact_pair,bool pose_qualified) noexcept {
        if(!frame){Reset();return false;}
        if(frame!=frame_) {
            frame_=frame;pair_seen_=false;released_=false;
        }
        pair_seen_|=exact_pair;
        if(released_||!pair_seen_||!pose_qualified)return false;
        released_=true;
        return true;
    }
private:
    uint64_t frame_=0;
    bool pair_seen_=false,released_=false;
};

constexpr uint64_t native_scene_frame_after_mark(uint64_t frame) noexcept {
    return frame>std::numeric_limits<uint64_t>::max()-2?std::numeric_limits<uint64_t>::max():frame+2;
}
constexpr uint64_t native_scene_frame_after_mark_floor(uint64_t frame,uint32_t floor) noexcept {
    const auto marked=native_scene_frame_after_mark(frame);
    return marked<floor?floor:marked;
}
constexpr uint64_t native_scene_pair_delayed_boundary(uint64_t pair_frame,uint32_t delay) noexcept {
    const auto bounded=delay>120?120:delay;
    return pair_frame>std::numeric_limits<uint64_t>::max()-bounded?
        std::numeric_limits<uint64_t>::max():pair_frame+bounded;
}
constexpr bool native_scene_boundary_closes_prior_frame(
    bool marked_gate_active, bool presentation, uint64_t boundary_frame,
    uint64_t captured_frame, bool has_draws, bool already_closed) noexcept {
    return marked_gate_active && presentation && captured_frame && has_draws &&
        !already_closed && boundary_frame!=captured_frame;
}
constexpr bool native_scene_pair_triggers_capture(uint64_t vertex,uint64_t pixel,
    uint32_t texture_mask,uint32_t primitive,bool indexed,uint32_t bindings,
    std::string_view target="v1700",uint32_t index_count=0) noexcept {
    if(primitive!=6 || !indexed || bindings!=1)return false;
    if(target=="42fb214")return vertex==0x42FB43A9CF72C756ull &&
        pixel==0xA182991C9EEE2B83ull && texture_mask==0 && index_count==214;
    if(target=="f114")return vertex==0xF11494320624E15Cull &&
        pixel==0xC81B64DF30BCF07Dull && texture_mask==0x003fu && index_count==112;
    if(target=="f660")return vertex==0xF660E2C6F8C25B8Cull &&
        pixel==0x633E98AB4B7DC314ull && texture_mask==0x000fu && index_count==9;
    if(target=="d58b")return vertex==0xEF0E19B166E9EA75ull &&
        pixel==0xD58BE2A06833FAE1ull && texture_mask==0x000fu;
    if(target=="227e")return vertex==0x117ED964325D72C4ull &&
        pixel==0x227EEA26D1AC808Dull && texture_mask==0x000fu;
    if(target=="9f78")return vertex==0xA67094102B3B810Aull &&
        pixel==0x9F781E6360A65514ull && texture_mask==0x01ffu;
    if(target=="0af2")return vertex==0x65D8783091AD4366ull &&
        pixel==0x0AF2B9D7B734C549ull && texture_mask==0x003fu;
    if(target=="bad1")return vertex==0x1B0C072A3A86CE60ull &&
        pixel==0xBAD1922EB0997980ull && texture_mask==0x00ffu;
    if(target=="efa6")return vertex==0x24A752FF1236C93Eull &&
        pixel==0xEFA6F49617EB0165ull && texture_mask==0x007fu;
    if(target!="v1700")return false;
    return (vertex==0xE12F4482848FA2F0ull && pixel==0x4485E858BBC173A8ull && texture_mask==0x01ffu) ||
        (vertex==0x0C9C861F0B07F49Bull && pixel==0xDD13F86BD7D13E4Cull && texture_mask==0x003fu);
}
void ArmNativeSceneCaptureAfterMark(std::string_view name);
}
