#pragma once
#include "title_frame_close.h"
#include <string>
#include <vector>

#include "title_operation_stream.h"
#include "title_scene_outcome.h"

namespace thps::native_renderer {
enum class TitleCpuPacketRole { scene,postfx,ui };
struct TitleCpuFramePacket {
    TitleOperationIdentity operation;
    TitleCpuPacketRole role=TitleCpuPacketRole::scene;
    std::shared_ptr<const DrawPacket> packet;
    TitleSceneNoOpReason no_op=TitleSceneNoOpReason::none;
};
struct TitleCpuFrameSummary {
    TitleFrameIdentity frame;
    uint64_t operations=0,scene=0,postfx=0,ui=0,no_ops=0,unprepared=0,other_operations=0;
    // Unprepared entries are the only reason publication fails closed, so the
    // summary names them: role, CPU order and the producer's own rejection
    // text. Bounded because a summary is written for every sealed frame.
    struct Unprepared { uint32_t role=0,order=0; std::string rejection; };
    std::vector<Unprepared> unprepared_entries;
};
struct TitleCpuFrameBatch {
    TitleCpuFrameSummary summary;
    std::vector<TitleCpuFramePacket> packets;
    std::vector<TitleOperationEvent> operations;
};
// The caller serializes access. Only CPU producers may stage or revise a
// packet, and only the CPU present boundary may seal the collection. Late
// comparisons cannot insert packets or repair missing CPU ownership. They may
// complete fields explicitly owned by a synchronous late oracle. Sealing
// reports unprepared outcomes for diagnostics, but publication rejects them;
// other operations remain explicit gaps in coverage.
class TitleCpuFrames {
    using Key=std::pair<uint32_t,uint32_t>;
    struct Entry {TitleCpuFramePacket value;size_t bytes=0;bool compared=false;};
    struct Frame {
        std::map<uint64_t,Entry> entries;
        std::vector<TitleOperationEvent> operations;
        std::optional<TitleCpuFrameSummary> sealed;
        // The entries that will fail publication, keyed by order so a revised
        // attempt replaces rather than accumulates: an order can be staged
        // more than once and only the final outcome is sealed.
        std::map<uint64_t,TitleCpuFrameSummary::Unprepared> sealed_unprepared;
        uint64_t latest_call=0,latest_order=0,alias=0;
    };
    std::map<Key,Frame> frames_;
    std::map<uint32_t,uint32_t> retired_;
    // Retain unique assets until a frame retires, including assets replaced
    // during shader finalization. This is conservative and prevents address
    // reuse from disguising an uncharged shared allocation.
    std::map<const void*,std::shared_ptr<const std::vector<uint8_t>>> assets_;
    size_t private_bytes_=0,asset_bytes_=0,peak_bytes_=0;
    size_t limit_;
    static Key key(TitleFrameIdentity f){return {f.device,f.present_count};}
    void recount();
    void discard_stale_warmup_frames(TitleFrameIdentity);
public:
    // Dense gameplay frames retain deduplicated assets plus immutable packet
    // revisions until their late oracle comparisons finish.
    // Fully loaded Funpark frames retain several large immutable five-texture
    // material sets until the close is sequence-verified. Keep one bounded
    // frame's private geometry and shared assets below a GiB.
    static constexpr size_t maximum_owned_bytes=1024ull*1024*1024;
    static constexpr uint32_t maximum_pending_present_intervals=4;
    explicit TitleCpuFrames(size_t limit=maximum_owned_bytes):limit_(limit){}
    void stage(const TitleOperationIdentity&,TitleCpuPacketRole,std::shared_ptr<const DrawPacket>,
        TitleSceneNoOpReason=TitleSceneNoOpReason::none,std::string rejection={});
    std::optional<TitleCpuFrameSummary> seal(TitleFrameIdentity,std::span<const TitleOperationEvent>,bool complete);
    void compare(const TitleOperationIdentity&,const DrawPacket&);
    void compare_no_op(const TitleOperationIdentity&,TitleSceneNoOpReason,uint64_t alias);
    TitleCpuFrameBatch take(const TitleFrameClose&);
    size_t bytes() const{return private_bytes_+asset_bytes_;}
    size_t peak_bytes() const{return peak_bytes_;}
    size_t pending_frames() const{return frames_.size();}
};
}
