#include "title_texture.h"
#include "execution_ledger.h"
#include "title_scene_shaders.h"
#include <algorithm>
#include <bit>
#include <set>
#include <sstream>

namespace thps::native_renderer {
namespace {
const char* role_name(ExecutionRole role) {
    switch(role) {
    case ExecutionRole::scene:return "scene";case ExecutionRole::postfx:return "postfx";
    case ExecutionRole::ui:return "ui";case ExecutionRole::ui_copy:return "ui_copy";
    case ExecutionRole::presentation_gamma:return "presentation_gamma";
    }return "invalid";
}
std::shared_ptr<const DrawPacket> snapshot_inputs(DrawPacket& packet) {
    // Admission owns this mutable packet exclusively. Detach initialization
    // buffers while copying so a dense frame's repeated snapshots are not
    // pinned a second time. Restore producer storage even on allocation failure.
    struct Restore {
        DrawPacket& packet;std::vector<uint8_t> color;std::vector<float> depth;
        std::optional<DrawPacket::AttachmentClear> clear;
        std::shared_ptr<const ExecutionTicket> ticket;
        ~Restore(){packet.initial_color=std::move(color);packet.initial_depth=std::move(depth);
            packet.initial_clear=clear;packet.execution_ticket=std::move(ticket);}
    } restore{packet,std::move(packet.initial_color),std::move(packet.initial_depth),
              packet.initial_clear,std::move(packet.execution_ticket)};
    packet.initial_clear.reset();
    return std::make_shared<const DrawPacket>(packet);
}
}
void ExecutionLedger::bind(DrawPacket& packet,ExecutionRole role) {
    if(entries_.size()>=4098 || !next_ticket_)throw Error(ErrorCode::backpressure,"Execution ticket budget");
    const auto id=next_ticket_++;
    auto ticket=std::shared_ptr<const ExecutionTicket>(new ExecutionTicket(epoch_,snapshot_inputs(packet),id));
    entries_.emplace(id,Entry{ticket,role,0});packet.execution_ticket=std::move(ticket);
}
void ExecutionLedger::admit_title(std::span<DrawPacket> scene,std::span<DrawPacket> postfx,std::span<DrawPacket> ui) {
    if(title_ || pending_ || !submissions_.empty() || scene.empty() || scene.size()+postfx.size()+ui.size()>4096)
        throw Error(ErrorCode::invalid_input,"Execution admission requires a fresh title frame");
    const auto frame=scene.front().frame_id;std::set<uint64_t> orders;
    for(const auto phase:{scene,postfx,ui})for(const auto& p:phase)
        if(!frame || p.frame_id!=frame || !p.draw_id || !p.resource_generation || p.execution_ticket ||
           !orders.insert(p.draw_id).second)
            throw Error(ErrorCode::invalid_input,"Execution admission packet identity");
    title_=true;frame_=frame;
    for(auto& p:scene)bind(p,ExecutionRole::scene);
    for(auto& p:postfx)bind(p,ExecutionRole::postfx);
    for(auto& p:ui)bind(p,ExecutionRole::ui);
}
void ExecutionLedger::derive(DrawPacket& packet,ExecutionRole role) {
    if(!title_ || sealed_ || pending_ || packet.frame_id!=frame_ || !packet.draw_id || !packet.resource_generation ||
       (role!=ExecutionRole::ui_copy && role!=ExecutionRole::presentation_gamma))
        throw Error(ErrorCode::invalid_input,"Invalid derived execution packet");
    for(const auto& [id,entry]:entries_)if(entry.ticket->inputs_->draw_id==packet.draw_id)
        throw Error(ErrorCode::invalid_input,"Derived execution order aliases an admitted packet");
    bind(packet,role);
}
uint64_t ExecutionLedger::create_attachment(uint32_t width,uint32_t height,uint32_t samples,const char* aspect) {
    if(!width || !height || !samples || !next_attachment_ || attachments_.size()>=32768)
        throw Error(ErrorCode::backpressure,"Execution attachment allocation bounds");
    const auto id=next_attachment_++;
    attachments_.emplace(id,Attachment{id,0,0,0,width,height,samples,aspect});return id;
}
bool ExecutionLedger::initialized(uint64_t id,uint64_t frame) const noexcept {
    const auto found=attachments_.find(id);
    return found!=attachments_.end() && found->second.version && found->second.producer &&
        found->second.producer<=completed_ && found->second.frame==frame;
}
ExecutionLedger::AttachmentUse ExecutionLedger::read_attachment(uint64_t id,uint64_t frame,uint64_t draw,uint32_t binding) const {
    if(!initialized(id,frame))throw Error(ErrorCode::invalid_input,"Attachment has no completed producer in this frame");
    const auto& a=attachments_.at(id);return {id,a.version,a.producer,draw,binding,frame};
}
ExecutionLedger::AttachmentUse ExecutionLedger::read_history(uint64_t id,uint64_t source_frame,
    uint64_t consumer_frame,uint64_t draw,uint32_t binding) const {
    if(!inherited_history_ || inherited_history_->id!=id || inherited_history_->frame!=source_frame ||
       !initialized(id,source_frame) || source_frame>=consumer_frame || consumer_frame-source_frame!=1 ||
       !draw || binding>=depth_load)
        throw Error(ErrorCode::invalid_input,"Attachment has no inherited history producer");
    return read_attachment(id,source_frame,draw,binding);
}
void ExecutionLedger::prepare(PacketRefs packets,std::vector<AttachmentUse> reads,
                              std::vector<uint64_t> writes,bool continuation,
                              std::vector<AttachmentCopy> copies,const std::vector<bool>* skipped) {
    if(pending_ || packets.empty() || submissions_.size()>=4098 || reads.size()>65536 || copies.size()>4097)
        throw Error(ErrorCode::invalid_input,"Execution submission state or bounds");
    Submission next;next.sequence=completed_+1;next.frame=packets.front().frame_id;next.continuation=continuation;
    next.clear=packets.front().initial_clear;next.initial_color_bytes=packets.front().initial_color.size();
    next.initial_depth_samples=packets.front().initial_depth.size();
    if(keep_draw_tables_) {
        if(!spare_draws_.empty()) {next.draws=std::move(spare_draws_.back());spare_draws_.pop_back();next.draws.clear();}
        next.draws.reserve(packets.size());
    }
    // The tickets seen, checked for a duplicate once after the loop: a std::set took a node allocation a draw (presenter-investigation-5 P6).
    thread_local std::vector<uint64_t> used;
    used.clear();
    // native_ledger_prefetch (dk452pcpu: the loop's first read of each packet, frame_id at :102, was 0.27-0.31 ms of a 2,000+ present's
    // presenter, a cold line a draw - validate touched the packets ~10 ms earlier and the lean commit has since evicted them): the lines this
    // loop reads of the packet `ahead` draws on - its identities, texture mask, texture list header and ticket. Hints only.
    const size_t ahead=ledger_prefetch_setting();
    const auto prefetch_packet=[](const DrawPacket& q) {
        __builtin_prefetch(&q.frame_id);__builtin_prefetch(&q.native_texture_mask);
        __builtin_prefetch(&q.textures);__builtin_prefetch(&q.execution_ticket);
    };
    if(ahead)for(size_t i=0;i<ahead && i<packets.size();++i)prefetch_packet(packets[i]);
    for(size_t packet_index=0;packet_index<packets.size();++packet_index) {
        if(ahead && packet_index+ahead<packets.size())prefetch_packet(packets[packet_index+ahead]);
        const auto& packet=packets[packet_index];
        if(skipped && packet_index<skipped->size() && (*skipped)[packet_index]) continue;
        if(packet.frame_id!=next.frame)throw Error(ErrorCode::invalid_input,"Mixed execution frame");
        uint64_t id=0;
        if(title_) {
            const auto& ticket=packet.execution_ticket;
            if(!ticket || ticket->epoch_!=epoch_ || packet.frame_id!=frame_)
                throw Error(ErrorCode::invalid_input,"Packet has no execution lease in this session");
            id=ticket->id_;const auto found=entries_.find(id);
            if(found==entries_.end() || found->second.ticket!=ticket || found->second.completed ||
               !same_draw_packet_inputs(*ticket->inputs_,packet))
                throw Error(ErrorCode::invalid_input,"Execution packet changed, duplicated or already completed");
            used.push_back(id);
        } else if(packet.execution_ticket)throw Error(ErrorCode::invalid_input,"Foreign execution lease");
        next.draws.push_back({id,packet.frame_id,packet.draw_id,packet.resource_generation});
        for(size_t slot=0;slot<packet.textures.size();++slot)if(packet.native_texture_mask&(1u<<slot)) {
            const auto count=std::count_if(reads.begin(),reads.end(),[&](const AttachmentUse& read) {
                return read.draw==packet.draw_id && read.binding==slot*2;
            });
            if(count!=1)throw Error(ErrorCode::invalid_input,"Native sampler has no unique executed attachment read");
        }
    }
    std::sort(used.begin(),used.end());
    if(std::adjacent_find(used.begin(),used.end())!=used.end())
        throw Error(ErrorCode::invalid_input,"Execution packet changed, duplicated or already completed");
    for(const auto& read:reads) {
        const auto current=read.frame==next.frame?read_attachment(read.attachment,next.frame,read.draw,read.binding)
            :read_history(read.attachment,read.frame,next.frame,read.draw,read.binding);
        if(current.version!=read.version || current.producer!=read.producer)
            throw Error(ErrorCode::invalid_input,"Attachment producer changed before submission");
    }
    std::sort(writes.begin(),writes.end());
    if(std::adjacent_find(writes.begin(),writes.end())!=writes.end())
        throw Error(ErrorCode::invalid_input,"Duplicate execution attachment output");
    for(auto id:writes) {
        if(!attachments_.contains(id))throw Error(ErrorCode::invalid_input,"Unknown execution attachment output");
        if(inherited_history_ && inherited_history_->id==id)
            throw Error(ErrorCode::invalid_input,"Inherited history is immutable");
    }
    for(const auto& read:reads)if(read.binding!=color_load && read.binding!=depth_load &&
        std::binary_search(writes.begin(),writes.end(),read.attachment))
        throw Error(ErrorCode::invalid_input,"Execution cannot sample its own attachment output");
    for(const auto& copy:copies) {
        const auto& source=copy.source;
        const auto from=attachments_.find(source.attachment),to=attachments_.find(copy.destination);
        const auto& rect=copy.source_rect;const auto& xy=copy.destination_xy;
        if(!copy.source_key || source.binding!=color_load || source.frame!=next.frame ||
           source.attachment==copy.destination || from==attachments_.end() || to==attachments_.end() ||
           !std::binary_search(writes.begin(),writes.end(),copy.destination) ||
           from->second.samples!=1 || to->second.samples!=1 || to->second.aspect!="color" ||
           (from->second.aspect!="color" && from->second.aspect!="resolved_color") ||
           rect[0]>=rect[2] || rect[1]>=rect[3] ||
           rect[2]>from->second.width || rect[3]>from->second.height ||
           xy[0]>to->second.width || xy[1]>to->second.height ||
           rect[2]-rect[0]>to->second.width-xy[0] || rect[3]-rect[1]>to->second.height-xy[1] ||
           std::none_of(next.draws.begin(),next.draws.end(),[&](const Draw& draw){return draw.order==source.draw;}) ||
           std::none_of(reads.begin(),reads.end(),[&](const AttachmentUse& read) {
               return read.attachment==source.attachment && read.version==source.version &&
                   read.producer==source.producer && read.draw==source.draw &&
                   read.binding==source.binding && read.frame==source.frame;
           }))
            throw Error(ErrorCode::invalid_input,"Execution color copy lacks its exact bounded attachment dependency");
    }
    next.copies=std::move(copies);
    next.reads=std::move(reads);next.writes=std::move(writes);
    submissions_.reserve(submissions_.size()+1);pending_=std::move(next);sealed_=false;presented_.reset();
}
uint64_t ExecutionLedger::ticket_id(const DrawPacket& packet) {return packet.execution_ticket?packet.execution_ticket->id_:0;}
void ExecutionLedger::record_draw(const DrawPacket& packet) {
    record_draw(packet.frame_id,packet.draw_id,packet.resource_generation,ticket_id(packet));
}
void ExecutionLedger::record_draw(uint64_t frame,uint64_t order,uint64_t generation,uint64_t ticket) {
    if(!pending_ || pending_->recorded>=pending_->draws.size())
        throw Error(ErrorCode::invalid_input,"Unexpected recorded draw");
    const auto& expected=pending_->draws[pending_->recorded];
    if(expected.frame!=frame || expected.order!=order || expected.generation!=generation || expected.ticket!=ticket)
        throw Error(ErrorCode::invalid_input,"Recorded draw differs from prepared execution");
    ++pending_->recorded;
}
void ExecutionLedger::validate_recording() const {
    if(!pending_ || pending_->recorded!=pending_->draws.size())
        throw Error(ErrorCode::invalid_input,"Prepared execution has unrecorded draws");
}
void ExecutionLedger::complete() {
    if(!pending_ || pending_->sequence!=completed_+1)throw Error(ErrorCode::invalid_input,"Execution completion without submission");
    validate_recording();
    for(auto id:pending_->writes) {
        auto& a=attachments_.at(id);++a.version;a.frame=pending_->frame;a.producer=pending_->sequence;
    }
    for(const auto& draw:pending_->draws)if(draw.ticket)entries_.at(draw.ticket).completed=pending_->sequence;
    completed_=pending_->sequence;submissions_.push_back(std::move(*pending_));pending_.reset();
}
void ExecutionLedger::seal(uint64_t frame,uint64_t first_scene,uint64_t last_ui,uint64_t gamma,uint64_t completed) {
    if(!title_ || pending_ || frame!=frame_ || completed!=completed_ || entries_.empty())
        throw Error(ErrorCode::invalid_input,"Incomplete execution frame");
    bool scene=false,postfx=false,ui=false,present=false;size_t copies=0,presentations=0;
    for(const auto& [id,e]:entries_) {
        if(!e.completed)throw Error(ErrorCode::invalid_input,"Admitted packet was never completed");
        const auto order=e.ticket->inputs_->draw_id;
        scene=scene || (e.role==ExecutionRole::scene && order==first_scene);
        postfx=postfx || e.role==ExecutionRole::postfx;
        ui=ui || (e.role==ExecutionRole::ui && order==last_ui);
        present=present || (e.role==ExecutionRole::presentation_gamma && order==gamma && e.completed==completed);
        copies+=e.role==ExecutionRole::ui_copy;presentations+=e.role==ExecutionRole::presentation_gamma;
    }
    if(!scene || !postfx || !ui || !present || copies!=1 || presentations!=1)
        throw Error(ErrorCode::invalid_input,"Execution frame lacks its declared presentation path");
    sealed_=true;
}
void ExecutionLedger::seal_postfx(uint64_t frame,uint64_t first_scene,uint64_t last_postfx,uint64_t completed) {
    if(!title_ || pending_ || frame!=frame_ || completed!=completed_ || entries_.empty())
        throw Error(ErrorCode::invalid_input,"Incomplete execution frame");
    bool scene=false,postfx=false;
    for(const auto& [id,e]:entries_) {
        if(!e.completed)throw Error(ErrorCode::invalid_input,"Admitted packet was never completed");
        const auto order=e.ticket->inputs_->draw_id;
        scene=scene || (e.role==ExecutionRole::scene && order==first_scene);
        postfx=postfx || (e.role==ExecutionRole::postfx && order==last_postfx && e.completed==completed);
        if(e.role==ExecutionRole::ui || e.role==ExecutionRole::ui_copy || e.role==ExecutionRole::presentation_gamma)
            throw Error(ErrorCode::invalid_input,"Postfx presentation contains a UI path");
    }
    if(!scene || !postfx)throw Error(ErrorCode::invalid_input,"Execution frame lacks its declared postfx presentation path");
    sealed_=true;
}
void ExecutionLedger::presented(uint64_t attachment,uint64_t frame) {
    if(!sealed_)return; // Standalone/partial draws have no title execution certificate.
    const auto source=read_attachment(attachment,frame);
    if(frame!=frame_ || source.producer!=completed_)
        throw Error(ErrorCode::invalid_input,"Presentation did not use the sealed execution output");
    presented_=source;
}
uint64_t ExecutionLedger::presented_submission(uint64_t frame) const {
    if(!sealed_ || pending_ || frame!=frame_ || !presented_ || presented_->producer!=completed_)
        throw Error(ErrorCode::invalid_input,"Native frame has no completed presentation");
    return completed_;
}
void ExecutionLedger::retire(uint64_t retained_history) {
    if(pending_)throw Error(ErrorCode::invalid_input,"Cannot retire an incomplete execution submission");
    std::optional<Attachment> retained;
    if(retained_history) {
        const auto found=attachments_.find(retained_history);
        if(found==attachments_.end() || !initialized(retained_history,found->second.frame) ||
           (inherited_history_ && inherited_history_->id==retained_history))
            throw Error(ErrorCode::invalid_input,"History retirement needs a new completed producer");
        retained=found->second;
    }
    if(keep_draw_tables_)
        for(auto& submission:submissions_)if(spare_draws_.size()<64 && submission.draws.capacity())spare_draws_.push_back(std::move(submission.draws));
    entries_.clear();attachments_.clear();submissions_.clear();title_=sealed_=false;frame_=0;
    inherited_history_=retained;
    if(retained)attachments_.emplace(retained->id,*retained);
    epoch_=std::make_shared<const unsigned>(0);presented_.reset();
}
std::string ExecutionLedger::manifest() const {
    if(!sealed_ || pending_)throw Error(ErrorCode::invalid_input,"Execution frame is not sealed");
    std::ostringstream out;
    out<<"{\"schema\":1,\"scope\":\"admitted_native_packets\",\"frame\":"<<frame_<<",\"completed_submission\":"<<completed_<<",\"packets\":[";
    bool comma=false;
    for(const auto& [id,e]:entries_) {
        if(comma)out<<',';comma=true;const auto& p=*e.ticket->inputs_;
        out<<"{\"ticket\":"<<id<<",\"role\":\""<<role_name(e.role)<<"\",\"order\":"<<p.draw_id
           <<",\"generation\":"<<p.resource_generation<<",\"vertex_source\":"<<p.vertex_shader.source_hash
           <<",\"pixel_source\":"<<p.pixel_shader.source_hash
           <<",\"depth_resolve_order\":"<<p.depth_resolve_order
           <<",\"initial_clear_order\":"<<p.initial_clear_order
           <<",\"attachment_target\":";
        if(p.attachment_target)out<<'['<<p.attachment_target->surface<<','<<p.attachment_target->color<<','<<p.attachment_target->depth<<']';
        else out<<"null";
        out<<",\"native_texture_mask\":"<<p.native_texture_mask;
        out<<",\"postfx_source_draws\":";
        if(p.postfx_source_draws)out<<'['<<(*p.postfx_source_draws)[0]<<','<<(*p.postfx_source_draws)[1]<<']';
        else out<<"null";
        out<<",\"postfx_graph\":";
        if(p.postfx_graph) {
            const auto target=[&](const DrawPacket::AttachmentTarget& t){out<<'['<<t.surface<<','<<t.color<<','<<t.depth<<']';};
            out<<"{\"target\":";target(p.postfx_graph->target);out<<",\"sources\":[";
            for(size_t i=0;i<2;++i) {
                if(i)out<<',';const auto& source=p.postfx_graph->sources[i];
                if(source) {
                    out<<"{\"order\":"<<source->order<<",\"target\":";target(source->target);
                    out<<",\"control\":";if(source->control)out<<*source->control;else out<<"null";
                    out<<'}';
                }
                else out<<"null";
            }
            out<<"]}";
        } else out<<"null";
        out<<",\"exposure_history\":";
        if(p.exposure_history) {
            const auto identity=[&](const DrawPacket::PostfxOperationIdentity& op) {
                out<<'['<<op.device<<','<<op.present_count<<','<<op.call<<','<<op.order<<']';
            };
            out<<"{\"output\":";identity(p.exposure_history->output);out<<",\"input\":";
            if(p.exposure_history->input)identity(*p.exposure_history->input);else out<<"null";
            out<<",\"native_startup\":"<<(p.exposure_history->native_startup?"true":"false")<<'}';
        } else out<<"null";
        out
           <<",\"vertex_source_words\":"<<p.vertex_shader.source_words.size()
           <<",\"pixel_source_words\":"<<p.pixel_shader.source_words.size()
           <<",\"vertex_source_fingerprint\":"<<title_shader_word_fingerprint(p.vertex_shader.source_words)
           <<",\"pixel_source_fingerprint\":"<<title_shader_word_fingerprint(p.pixel_shader.source_words)
           <<",\"submission\":"<<e.completed<<",\"textures\":[";
        bool texture_comma=false;
        for(const auto& texture:p.textures) {
            if(texture_comma)out<<',';texture_comma=true;
            out<<"{\"dimension\":"<<uint32_t(texture.dimension)<<",\"bytes\":"<<texture.bytes().size()<<",\"fingerprint\":"<<title_texture_fingerprint(texture.bytes())<<'}';
        }
        out<<']';
        if(p.shader_controls) {
            out<<",\"shader_control_words\":[";
            for(size_t i=0;i<p.shader_controls->size();++i) {if(i)out<<',';out<<(*p.shader_controls)[i];}
            out<<']';
        }
        out<<'}';
    }
    out<<"],\"inherited_history\":";
    if(inherited_history_) {
        const auto& a=*inherited_history_;
        out<<"{\"id\":"<<a.id<<",\"frame\":"<<a.frame<<",\"version\":"<<a.version<<",\"producer\":"<<a.producer<<'}';
    } else out<<"null";
    out<<",\"attachments\":[";comma=false;
    for(const auto& [id,a]:attachments_) {
        if(comma)out<<',';comma=true;
        out<<"{\"id\":"<<id<<",\"aspect\":\""<<a.aspect<<"\",\"width\":"<<a.width<<",\"height\":"<<a.height
           <<",\"samples\":"<<a.samples<<",\"version\":"<<a.version<<",\"producer\":"<<a.producer<<",\"frame\":"<<a.frame<<'}';
    }
    out<<"],\"submissions\":[";comma=false;
    for(const auto& s:submissions_) {
        if(comma)out<<',';comma=true;
        out<<"{\"sequence\":"<<s.sequence<<",\"frame\":"<<s.frame<<",\"continuation\":"<<(s.continuation?"true":"false")
           <<",\"clear\":"<<(s.clear?"true":"false")<<",\"initial_color_bytes\":"<<s.initial_color_bytes
           <<",\"initial_depth_samples\":"<<s.initial_depth_samples;
        if(s.clear)out<<",\"clear_color\":["<<unsigned(s.clear->color[0])<<','<<unsigned(s.clear->color[1])<<','
            <<unsigned(s.clear->color[2])<<','<<unsigned(s.clear->color[3])<<"],\"clear_depth_bits\":"
            <<std::bit_cast<uint32_t>(s.clear->depth)<<",\"clear_stencil\":"<<unsigned(s.clear->stencil);
        out<<",\"recorded_draws\":"<<s.recorded<<",\"draws\":[";
        for(size_t i=0;i<s.draws.size();++i){if(i)out<<',';const auto& d=s.draws[i];out<<"{\"ticket\":"<<d.ticket<<",\"order\":"<<d.order<<",\"generation\":"<<d.generation<<'}';}
        out<<"],\"reads\":[";
        for(size_t i=0;i<s.reads.size();++i){if(i)out<<',';const auto& r=s.reads[i];out<<"{\"attachment\":"<<r.attachment<<",\"version\":"<<r.version<<",\"producer\":"<<r.producer<<",\"draw\":"<<r.draw<<",\"binding\":"<<r.binding<<",\"frame\":"<<r.frame<<'}';}
        out<<"],\"color_copies\":[";
        for(size_t i=0;i<s.copies.size();++i) {
            if(i)out<<',';const auto& copy=s.copies[i];const auto& source=copy.source;
            const auto& rect=copy.source_rect;const auto& xy=copy.destination_xy;
            out<<"{\"source_key\":"<<copy.source_key<<",\"source_attachment\":"<<source.attachment
               <<",\"source_version\":"<<source.version<<",\"source_producer\":"<<source.producer
               <<",\"draw\":"<<source.draw<<",\"destination_attachment\":"<<copy.destination
               <<",\"source_rect\":["<<rect[0]<<','<<rect[1]<<','<<rect[2]<<','<<rect[3]
               <<"],\"destination_rect\":["<<xy[0]<<','<<xy[1]<<','<<xy[0]+rect[2]-rect[0]<<','
               <<xy[1]+rect[3]-rect[1]<<"]}";
        }
        out<<"],\"writes\":[";for(size_t i=0;i<s.writes.size();++i){if(i)out<<',';out<<s.writes[i];}out<<"]}";
    }
    out<<"],\"presentation\":";
    if(presented_)out<<"{\"attachment\":"<<presented_->attachment<<",\"version\":"<<presented_->version
        <<",\"producer\":"<<presented_->producer<<",\"blit_fenced\":true,\"queue_idle\":true}";
    else out<<"null";
    out<<"}\n";return out.str();
}
}
