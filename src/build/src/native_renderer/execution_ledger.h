#pragma once
#include "renderer.h"
#include <map>
#include <optional>
#include <string>

namespace thps::native_renderer {
class ExecutionLedger;
class ExecutionTicket {
    friend class ExecutionLedger;
    std::shared_ptr<const unsigned> epoch_;
    std::shared_ptr<const DrawPacket> inputs_;
    uint64_t id_=0;
    ExecutionTicket(std::shared_ptr<const unsigned> epoch,std::shared_ptr<const DrawPacket> inputs,uint64_t id)
        :epoch_(std::move(epoch)),inputs_(std::move(inputs)),id_(id) {}
};

// Single-queue bookkeeping. A prepared submission owns leases but publishes
// no completion. The backend commits it only after the actual Vulkan fence.
// The resulting manifest covers admitted native inputs, not guest bypass.
class ExecutionLedger {
public:
    static constexpr uint32_t color_load=UINT32_MAX,depth_load=UINT32_MAX-1;
    struct AttachmentUse {uint64_t attachment=0,version=0,producer=0,draw=0;uint32_t binding=0;uint64_t frame=0;};
    struct AttachmentCopy {
        AttachmentUse source;
        uint64_t destination=0,source_key=0;
        std::array<uint32_t,4> source_rect{};
        std::array<uint32_t,2> destination_xy{};
    };
    void admit_title(std::span<DrawPacket> scene,std::span<DrawPacket> postfx,std::span<DrawPacket> ui);
    void derive(DrawPacket& packet,ExecutionRole role);
    uint64_t create_attachment(uint32_t width,uint32_t height,uint32_t samples,const char* aspect);
    AttachmentUse read_attachment(uint64_t id,uint64_t frame,uint64_t draw=0,uint32_t binding=0) const;
    AttachmentUse read_history(uint64_t id,uint64_t source_frame,uint64_t consumer_frame,uint64_t draw,uint32_t binding) const;
    bool known(uint64_t id) const noexcept {return attachments_.contains(id);}
    bool initialized(uint64_t id,uint64_t frame) const noexcept;
    // skipped (optional, one entry per packet) marks the packets the backend will not record (the shadow skip). They are not
    // expected draws, so the recorded sequence and the prepared sequence stay the same length.
    void prepare(PacketRefs packets,std::vector<AttachmentUse> reads,
                 std::vector<uint64_t> writes,bool continuation,
                 std::vector<AttachmentCopy> copies={},const std::vector<bool>* skipped=nullptr);
    void record_draw(const DrawPacket& packet);
    // The same check from the draw's ids (frame, order, generation, ticket id), taken from the packet earlier in the pass.
    void record_draw(uint64_t frame,uint64_t order,uint64_t generation,uint64_t ticket);
    static uint64_t ticket_id(const DrawPacket& packet);   // the id record_draw compares (0: no ticket)
    void validate_recording() const;
    void complete();
    void seal(uint64_t frame,uint64_t first_scene,uint64_t last_ui,uint64_t gamma,uint64_t completed);
    void seal_postfx(uint64_t frame,uint64_t first_scene,uint64_t last_postfx,uint64_t completed);
    void presented(uint64_t attachment,uint64_t frame);
    uint64_t presented_submission(uint64_t frame) const;
    void retire(uint64_t retained_history=0);
    // native_pass_scratch_reuse: a retired frame's submission draw lists are kept and handed to the next prepares (cleared, reserved to the
    // pass), not freed and grown again draw by draw.
    void keep_draw_tables(bool on) {keep_draw_tables_=on;if(!on)spare_draws_.clear();}
    std::string manifest() const;
private:
    struct Entry {std::shared_ptr<const ExecutionTicket> ticket;ExecutionRole role;uint64_t completed=0;};
    struct Attachment {uint64_t id=0,version=0,producer=0,frame=0;uint32_t width=0,height=0,samples=0;std::string aspect;};
    struct Draw {uint64_t ticket=0,frame=0,order=0,generation=0;};
    struct Submission {
        uint64_t sequence=0,frame=0;std::vector<Draw> draws;std::vector<AttachmentUse> reads;
        std::vector<AttachmentCopy> copies;
        std::vector<uint64_t> writes;bool continuation=false;
        std::optional<DrawPacket::AttachmentClear> clear;
        size_t initial_color_bytes=0,initial_depth_samples=0;
        size_t recorded=0;
    };
    void bind(DrawPacket& packet,ExecutionRole role);
    std::shared_ptr<const unsigned> epoch_=std::make_shared<const unsigned>(0);
    std::map<uint64_t,Entry> entries_;
    std::map<uint64_t,Attachment> attachments_;
    std::optional<Attachment> inherited_history_;
    std::vector<Submission> submissions_;
    std::optional<Submission> pending_;
    std::optional<AttachmentUse> presented_;
    uint64_t next_ticket_=1,next_attachment_=1,completed_=0,frame_=0;
    bool title_=false,sealed_=false;
    bool keep_draw_tables_=false;
    std::vector<std::vector<Draw>> spare_draws_;
};
}
