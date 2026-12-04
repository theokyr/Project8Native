#pragma once
#include "renderer.h"
#include <plume_render_interface.h>
#include <plume_vulkan.h>
#include <memory>
#include <vector>
namespace thps::native_renderer {
// The depth-resolve pipeline, which no pass's textures shape: made once per session (its owner dies before the device) instead of once a
// multisampled pass. Building it, the readback buffer and the read pipeline every pass was 82 us a multisampled pass, 80% of all passes
// (run split147-1).
struct MsaaShared {
    std::unique_ptr<plume::RenderShader> depth_vertex, depth_fragment;
    std::unique_ptr<plume::RenderPipelineLayout> depth_layout;
    std::unique_ptr<plume::RenderPipeline> depth_pipeline;
    // The depth resolve's descriptor sets, from pools of their own and reused: a Plume set made per multisampled pass made its own pool
    // too (5.9 cpu-s of the presenter with the postfx chain, dk253-cpu). A set comes back when its MsaaAttachments is destroyed, which is
    // after the passes that bound it completed (the session holds it with the newest pass in flight, or with the submission batch).
    VkDevice device_vk=VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> depth_pools;
    std::vector<VkDescriptorSet> free_depth_sets;
    VkDescriptorSet take_depth_set();
    ~MsaaShared();
};
// Per-pixel then per-sample RGBA8/D32. Own all helpers through draw completion.
class MsaaAttachments {
    std::array<uint32_t,4> shape_;
    plume::RenderDevice* device_=nullptr;
    std::shared_ptr<MsaaShared> shared_;
    std::unique_ptr<plume::RenderBuffer> initial_, result_;
    std::unique_ptr<plume::RenderShader> vertex_, fragment_, compute_;
    std::unique_ptr<plume::RenderDescriptorSet> init_set_, read_set_, depth_set_;
    std::unique_ptr<plume::RenderPipelineLayout> init_layout_, read_layout_;
    std::unique_ptr<plume::RenderPipeline> init_pipeline_, read_pipeline_;
    std::unique_ptr<plume::RenderFramebuffer> depth_framebuffer_;
    VkDescriptorSet depth_vk_=VK_NULL_HANDLE;   // from shared_'s pools, given back on destruction
public:
    ~MsaaAttachments();
    MsaaAttachments(plume::RenderDevice* device,const DrawPacket& packet,
                    plume::RenderTexture* color,plume::RenderTexture* depth,
                    plume::RenderTexture* resolved_depth=nullptr, bool initialize_from_packet=true,
                    std::shared_ptr<MsaaShared>* shared=nullptr);
    void initialize(plume::RenderCommandList* commands);
    void read(plume::RenderCommandList* commands,plume::RenderTexture* color,plume::RenderTexture* depth);
    void resolve_depth(plume::RenderCommandList* commands,plume::RenderTexture* depth,
                       plume::RenderTexture* resolved_depth,
                       DepthResolveMode mode=DepthResolveMode::minimum);
    // Caller has waited the submission fence before collection.
    void collect(Image& image);
};
}
