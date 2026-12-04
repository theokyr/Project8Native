#pragma once
#include "native_renderer/title_ui_geometry.h"
#include "native_renderer/title_frame_identity.h"
#include "native_renderer/title_postfx_inputs.h"
#include <optional>
namespace rex::graphics {struct NativeGuestOutputProbeContext;}
namespace thps::native_renderer {
struct PendingTitlePostfxDraw {
    TitleFrameIdentity frame;
    std::array<uint8_t,72> vertices{};
    std::optional<TitlePostfxInputs> inputs;
    bool claimed=false;
};
std::optional<PendingTitlePostfxDraw> BeginNativePostfxDraw(uint32_t,const UiSubmitRequest&) noexcept;
class NativePostfxScope {
public:
    NativePostfxScope(uint32_t device,uint32_t stack,PendingTitlePostfxDraw* pending)
        :device_(device),stack_(stack>=304?stack-304:0),pending_(pending),previous_(current_) {current_=this;}
    ~NativePostfxScope(){current_=previous_;}
    NativePostfxScope(const NativePostfxScope&)=delete;
    NativePostfxScope& operator=(const NativePostfxScope&)=delete;
    static PendingTitlePostfxDraw* claim(uint32_t device,uint32_t stack,uint32_t caller,uint32_t words,uint32_t alignment) {
        auto* s=current_;
        if(!s || !s->stack_ || device!=s->device_ || stack!=s->stack_ || caller!=0x823B40B8 ||
           words!=18 || alignment!=16 || !s->pending_ || s->pending_->claimed)return nullptr;
        s->pending_->claimed=true;return s->pending_;
    }
private:
    uint32_t device_,stack_;
    PendingTitlePostfxDraw* pending_;
    NativePostfxScope* previous_;
    static inline thread_local NativePostfxScope* current_=nullptr;
};
struct PendingTitleUiDraw {
    UiGeometry geometry;
    uint32_t vertex_shader=0,pixel_shader=0;
    TitleFrameIdentity title_frame;
    // Non-indexed inputs precede retail submit and are checked against its
    // state flush. Indexed inputs still use the flushed state. Presentation
    // gamma is copied from the title's CPU upload. The CPU present interval is
    // owned here; GPU frame assignment and initial attachments remain unbound.
    std::optional<DrawPacket> packet;
    bool pre_submit_requested=false,pre_submit_verified=false;
    bool allocation_seen=false,allocation_succeeded=false,packet_transferred=false;
    std::array<std::array<uint32_t,6>,2> fetch{};
};
std::optional<PendingTitleUiDraw> BeginNativeTitleDraw(uint32_t device,const UiSubmitRequest&) noexcept;
// Synchronous scope only; nested submissions mask their parent, even when the
// nested draw is unsupported. Never retain this scope in a renderer queue.
class NativeTitleDrawScope {
public:
    NativeTitleDrawScope(uint32_t device,uint32_t submit_stack,PendingTitleUiDraw* pending) noexcept
        :device_(device),allocator_stack_(submit_stack>=304?submit_stack-304:0),pending_(pending),previous_(current_) { current_=this; }
    ~NativeTitleDrawScope() { current_=previous_; }
    NativeTitleDrawScope(const NativeTitleDrawScope&)=delete;
    NativeTitleDrawScope& operator=(const NativeTitleDrawScope&)=delete;
    static PendingTitleUiDraw* Claim(uint32_t device,uint32_t caller,uint32_t words,uint32_t alignment,uint32_t stack) noexcept {
        auto* scope=current_;
        if(!scope || !scope->allocator_stack_ || scope->allocator_stack_!=stack || scope->device_!=device || !scope->pending_ || caller!=0x823b40b8 || alignment!=16) return nullptr;
        auto* pending=scope->pending_;
        if(pending->allocation_seen || pending->geometry.vertices.empty() ||
           pending->geometry.vertices.size()!=uint64_t(words)*4) return nullptr;
        pending->allocation_seen=true;
        return pending;
    }
private:
    // 128-byte submit frame plus 176-byte state-flush frame, from owner source.
    uint32_t device_,allocator_stack_;
    PendingTitleUiDraw* pending_;
    NativeTitleDrawScope* previous_;
    static inline thread_local NativeTitleDrawScope* current_=nullptr;
};
void PrepareNativeTitleDraw(uint32_t device,PendingTitleUiDraw& pending) noexcept;
void FinishNativeTitleDraw(const PendingTitleUiDraw& pending) noexcept;
bool NativeTitleLiveEnabled() noexcept;
bool NativeTitleGpuJoin(const rex::graphics::NativeGuestOutputProbeContext&,void*) noexcept;
// Diagnostic-only bridge at the recovered UI submit entry. Owner bytes go to
// an explicitly supplied private path; never part of the player/native packet.
void capture_title_shader_defaults(uint32_t device,ReadUiBytes virtual_read,
                                  ReadUiBytes physical_read,void* context) noexcept;
}
