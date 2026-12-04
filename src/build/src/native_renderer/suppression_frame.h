#pragma once
#include "renderer.h"
#include <array>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace thps::native_renderer {
inline bool native_reference_output_requested(const char* value) {
    if(!value)return false;
    if(std::string_view(value)!="1")
        throw Error(ErrorCode::invalid_input,"THPS_NATIVE_REFERENCE_OUTPUT requires exactly 1 when set");
    return true;
}
enum class SuppressionRole : unsigned { scene, postfx, ui, clear };
struct TakeoverMarker {
    std::uint64_t first=0,last=0,frame=0;
    bool clear=false;
    bool valid() const noexcept {return first && first<=last && last<=4096;}
    // A presentation's order range cannot transfer ownership to another
    // frame. This is a necessary identity check, not packet ownership proof.
    bool contains(std::uint64_t frame_id,std::uint64_t order,bool preceding_clear=false) const noexcept {
        if(!valid() || !frame || frame_id!=frame) return false;
        return preceding_clear ? clear && order==first-1 : order>=first && order<=last;
    }
    bool operator==(const TakeoverMarker&) const = default;
};
struct FrameTakeoverState {
    bool requested=false;
    TakeoverMarker marker{};
    bool allows_cpu(bool clear,bool owned_draw,std::uint64_t order,
                    std::uint64_t current_order,bool packet_owned) const noexcept {
        return requested && !clear && owned_draw && order==current_order && packet_owned;
    }
    bool allows_marker(std::uint64_t frame,std::uint64_t order,bool clear,
                       bool owned_draw) const noexcept {
        return requested && (clear || owned_draw) && marker.contains(frame,order,clear);
    }
};
inline TakeoverMarker read_takeover_marker(std::istream& in) {
    TakeoverMarker marker;unsigned clear=0;
    if(!(in>>marker.first>>marker.last>>clear) || clear>1) return {};
    marker.clear=clear;
    // Old standalone workers write three fields. Retain them for diagnostics,
    // but a marker without frame identity cannot authorize suppression.
    in>>std::ws;
    if(!in.eof()) {
        if(!(in>>marker.frame)) return {};
        in>>std::ws;
        if(!in.eof()) return {};
    }
    return marker.valid()?marker:TakeoverMarker{};
}
struct SuppressionFrame {
    std::uint64_t frame=0,presented_frame=0,last_order=0;
    std::array<std::uint64_t,4> eligible{},suppressed{};
    void finish(std::uint64_t order,const TakeoverMarker& begin,const TakeoverMarker& end) noexcept {
        last_order=order;
        presented_frame=begin.valid() && begin==end?begin.frame:0;
    }
    void record(SuppressionRole role,bool did_suppress) {
        const auto index=static_cast<unsigned>(role);
        ++eligible[index];if(did_suppress)++suppressed[index];
    }
    bool valid() const noexcept {
        if(!frame || !last_order || last_order>4096) return false;
        std::uint64_t sum=0;
        for(unsigned i=0;i<4;++i) {
            if(eligible[i]>last_order || suppressed[i]>eligible[i]) return false;
            sum+=eligible[i];
        }
        return sum<=last_order;
    }
    bool covered() const noexcept {
        return valid() && presented_frame && frame>presented_frame &&
            eligible[0] && eligible[1] && eligible[2] && eligible==suppressed;
    }
    bool covered_exact_frame(std::uint64_t rendered_frame,bool rendered_ui) const noexcept {
        if(!valid() || frame!=rendered_frame || !eligible[0] || !eligible[1] || eligible!=suppressed)
            return false;
        return rendered_ui ? eligible[2]!=0 : eligible[2]==0;
    }
    // Reference output preserves the original guest draws. Scene eligibility
    // is narrower than the archived scene packet set; postfx and UI cover
    // their complete packet sets. Full source census is verified separately.
    bool reference_exact_frame(std::uint64_t rendered_frame,std::uint64_t rendered_last_order,
                               const std::array<std::uint64_t,3>& packets) const noexcept {
        return valid() && frame==rendered_frame && last_order==rendered_last_order &&
            eligible[0] && eligible[0]<=packets[0] &&
            eligible[1] && eligible[1]==packets[1] &&
            eligible[2] && eligible[2]==packets[2] && count()==0;
    }
    std::uint64_t count() const noexcept {
        std::uint64_t result=0;for(auto n:suppressed)result+=n;return result;
    }
};
inline std::string format_suppression_frame(const SuppressionFrame& frame) {
    if(!frame.valid())throw Error(ErrorCode::invalid_input,"Invalid suppression frame counters");
    std::ostringstream out;
    out<<"THP8SUP1 "<<frame.frame<<' '<<frame.presented_frame<<' '<<frame.last_order;
    for(unsigned i=0;i<4;++i)out<<' '<<frame.eligible[i]<<' '<<frame.suppressed[i];
    return out.str()+"\n";
}
inline SuppressionFrame parse_suppression_frame(const std::string& line) {
    std::istringstream in(line);std::string tag,extra;SuppressionFrame frame;
    in>>tag>>frame.frame>>frame.presented_frame>>frame.last_order;
    for(unsigned i=0;i<4;++i)in>>frame.eligible[i]>>frame.suppressed[i];
    if(!in || tag!="THP8SUP1" || (in>>extra) || !frame.valid())
        throw Error(ErrorCode::invalid_input,"Invalid completed suppression frame record");
    return frame;
}
// Consume append-only records in order. A writer's partial final line is not
// a completed frame and must be retried from the same byte offset.
class SuppressionFrameReader {
public:
    std::optional<SuppressionFrame> next(std::istream& in) {
        in.clear();in.seekg(offset_);std::string line;
        if(!std::getline(in,line) || in.eof())return {};
        auto frame=parse_suppression_frame(line);
        if(frame.frame<=last_frame_)
            throw Error(ErrorCode::invalid_input,"Suppression frame sequence is not increasing");
        offset_=in.tellg();last_frame_=frame.frame;return frame;
    }
private:
    std::streamoff offset_=0;
    std::uint64_t last_frame_=0;
};
}
