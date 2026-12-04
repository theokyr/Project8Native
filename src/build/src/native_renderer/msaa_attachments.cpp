#include "msaa_attachments.h"
#include "attachment_shaders.h"
#include <plume_vulkan.h>
#include <cstring>
#include <bit>
namespace thps::native_renderer {
namespace {
using namespace plume;
template<class T,class U> T* valid(const std::unique_ptr<U>& object) {
    auto* native=dynamic_cast<T*>(object.get());
    if(!native || !native->vk) throw Error(ErrorCode::creation,"Invalid MSAA utility object");
    return native;
}
void require(VkResult result,const char* message) {
    if(result!=VK_SUCCESS) throw Error(result==VK_ERROR_DEVICE_LOST?ErrorCode::device_lost:ErrorCode::readback,message);
}
}
MsaaAttachments::MsaaAttachments(plume::RenderDevice* device,const DrawPacket& p,
    plume::RenderTexture* color,plume::RenderTexture* depth,plume::RenderTexture* resolved_depth,bool initialize_from_packet,
    std::shared_ptr<MsaaShared>* shared):shape_{p.width,p.height,p.samples,0},device_(device) {
    using namespace plume;
    (void)color;(void)depth;
    const size_t samples=size_t(p.width)*p.height*p.samples, bytes=samples*8;
    RenderBufferStructuredView view(8);
    if(initialize_from_packet && !p.initial_clear) {
        std::vector<uint32_t> packed(samples*2);
        for(size_t i=0;i<samples;++i) {
            std::memcpy(&packed[i*2],p.initial_color.data()+i*4,4);
            packed[i*2+1]=std::bit_cast<uint32_t>(p.initial_depth[i]);
        }
        initial_=device->createBuffer(RenderBufferDesc::UploadBuffer(bytes,RenderBufferFlag::STORAGE));
        auto* initial=valid<VulkanBuffer>(initial_);
        void* mapped=nullptr;
        require(vmaMapMemory(initial->device->allocator,initial->allocation,&mapped),"MSAA initial map");
        std::memcpy(mapped,packed.data(),bytes);
        auto flushed=vmaFlushAllocation(initial->device->allocator,initial->allocation,0,bytes);
        vmaUnmapMemory(initial->device->allocator,initial->allocation);
        require(flushed,"MSAA initial flush");
        vertex_=device->createShader(attachment_init_vert,sizeof(attachment_init_vert),"main",RenderShaderFormat::SPIRV);
        fragment_=device->createShader(attachment_init_frag,sizeof(attachment_init_frag),"main",RenderShaderFormat::SPIRV);
        valid<VulkanShader>(vertex_);valid<VulkanShader>(fragment_);
        RenderDescriptorRange init_range(RenderDescriptorRangeType::STRUCTURED_BUFFER,0,1);
        RenderDescriptorSetDesc init_desc(&init_range,1);
        init_set_=device->createDescriptorSet(init_desc);valid<VulkanDescriptorSet>(init_set_);
        init_set_->setBuffer(0,initial_.get(),bytes,&view);
        RenderPushConstantRange init_push(0,0,0,16,RenderShaderStageFlag::PIXEL);
        RenderPipelineLayoutDesc ld;
        ld.descriptorSetDescs=&init_desc;ld.descriptorSetDescsCount=1;
        ld.pushConstantRanges=&init_push;ld.pushConstantRangesCount=1;
        init_layout_=device->createPipelineLayout(ld);valid<VulkanPipelineLayout>(init_layout_);
        RenderGraphicsPipelineDesc pd;
        pd.pipelineLayout=init_layout_.get(); pd.vertexShader=vertex_.get(); pd.pixelShader=fragment_.get();
        pd.renderTargetCount=1; pd.renderTargetFormat[0]=RenderFormat::R8G8B8A8_UNORM;
        pd.renderTargetBlend[0]=RenderBlendDesc::Copy(); pd.depthTargetFormat=RenderFormat::D32_FLOAT_S8_UINT;
        pd.depthEnabled=pd.depthWriteEnabled=true; pd.depthFunction=RenderComparisonFunction::ALWAYS;
        pd.multisampling.sampleCount=p.samples;
        init_pipeline_=device->createGraphicsPipeline(pd); valid<VulkanGraphicsPipeline>(init_pipeline_);
    }
    if(resolved_depth) {
        std::shared_ptr<MsaaShared> local;
        auto& owner=shared?*shared:local;
        if(!owner) owner=std::make_shared<MsaaShared>();
        shared_=owner;
        RenderDescriptorRange range(RenderDescriptorRangeType::TEXTURE,0,1);
        RenderDescriptorSetDesc desc(&range,1);
        if(!shared_->depth_pipeline) {
            shared_->depth_vertex=device->createShader(attachment_init_vert,sizeof(attachment_init_vert),"main",RenderShaderFormat::SPIRV);
            shared_->depth_fragment=device->createShader(attachment_depth_resolve_frag,sizeof(attachment_depth_resolve_frag),"main",RenderShaderFormat::SPIRV);
            valid<VulkanShader>(shared_->depth_vertex);valid<VulkanShader>(shared_->depth_fragment);
            RenderPipelineLayoutDesc layout_desc;
            RenderPushConstantRange depth_push(0,0,0,4,RenderShaderStageFlag::PIXEL);
            layout_desc.pushConstantRanges=&depth_push;layout_desc.pushConstantRangesCount=1;
            layout_desc.descriptorSetDescs=&desc;layout_desc.descriptorSetDescsCount=1;
            shared_->depth_layout=device->createPipelineLayout(layout_desc);valid<VulkanPipelineLayout>(shared_->depth_layout);
            RenderGraphicsPipelineDesc pipeline_desc;
            pipeline_desc.pipelineLayout=shared_->depth_layout.get();
            pipeline_desc.vertexShader=shared_->depth_vertex.get();pipeline_desc.pixelShader=shared_->depth_fragment.get();
            pipeline_desc.renderTargetCount=1;pipeline_desc.renderTargetFormat[0]=RenderFormat::R32_FLOAT;
            pipeline_desc.renderTargetBlend[0]=RenderBlendDesc::Copy();
            shared_->depth_pipeline=device->createGraphicsPipeline(pipeline_desc);valid<VulkanGraphicsPipeline>(shared_->depth_pipeline);
        }
        auto* layout=valid<VulkanPipelineLayout>(shared_->depth_layout);
        if(layout->descriptorSetLayouts.empty() || layout->descriptorSetLayouts[0]->setBindings.empty())
            throw Error(ErrorCode::creation,"MSAA depth resolve layout has no set");
        auto* vulkan_device=dynamic_cast<VulkanDevice*>(device);
        if(!vulkan_device || !vulkan_device->vk)throw Error(ErrorCode::creation,"MSAA depth resolve: not a Vulkan device");
        if(!shared_->device_vk)shared_->device_vk=vulkan_device->vk;
        depth_vk_=shared_->take_depth_set();
        VkDescriptorImageInfo image{};
        auto* depth_texture=dynamic_cast<VulkanTexture*>(depth);
        if(!depth_texture || !depth_texture->imageView)throw Error(ErrorCode::creation,"MSAA depth resolve: depth has no view");
        image.imageView=depth_texture->imageView;image.imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=depth_vk_;write.dstBinding=layout->descriptorSetLayouts[0]->setBindings[0].binding;
        write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;write.pImageInfo=&image;
        vkUpdateDescriptorSets(shared_->device_vk,1,&write,0,nullptr);
        const RenderTexture* attachment=resolved_depth;
        RenderFramebufferDesc framebuffer_desc;
        framebuffer_desc.colorAttachments=&attachment;framebuffer_desc.colorAttachmentsCount=1;
        depth_framebuffer_=device->createFramebuffer(framebuffer_desc);valid<VulkanFramebuffer>(depth_framebuffer_);
    }
}
MsaaAttachments::~MsaaAttachments() {
    if(shared_ && depth_vk_)shared_->free_depth_sets.push_back(depth_vk_);
}
VkDescriptorSet MsaaShared::take_depth_set() {
    if(!free_depth_sets.empty()) {const VkDescriptorSet set=free_depth_sets.back();free_depth_sets.pop_back();return set;}
    auto* layout=static_cast<plume::VulkanPipelineLayout*>(depth_layout.get());
    const VkDescriptorSetLayout set_layout=layout->descriptorSetLayouts[0]->vk;
    for(int attempt=0;attempt<2;++attempt) {
        if(attempt==1 || depth_pools.empty()) {
            constexpr uint32_t sets=64;
            const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,sets};
            VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            info.maxSets=sets;info.poolSizeCount=1;info.pPoolSizes=&size;
            VkDescriptorPool pool=VK_NULL_HANDLE;
            if(vkCreateDescriptorPool(device_vk,&info,nullptr,&pool)!=VK_SUCCESS)throw Error(ErrorCode::creation,"MSAA depth set pool");
            depth_pools.push_back(pool);
        }
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool=depth_pools.back();allocate.descriptorSetCount=1;allocate.pSetLayouts=&set_layout;
        VkDescriptorSet set=VK_NULL_HANDLE;
        const VkResult result=vkAllocateDescriptorSets(device_vk,&allocate,&set);
        if(result==VK_SUCCESS)return set;
        if(result!=VK_ERROR_OUT_OF_POOL_MEMORY && result!=VK_ERROR_FRAGMENTED_POOL)break;
    }
    throw Error(ErrorCode::creation,"MSAA depth set allocation");
}
MsaaShared::~MsaaShared() {
    // The session is idle by now (its destructor waits for the device); the pools take their sets with them, before the layout does.
    for(const VkDescriptorPool pool:depth_pools)vkDestroyDescriptorPool(device_vk,pool,nullptr);
}
void MsaaAttachments::initialize(plume::RenderCommandList* commands) {
    using namespace plume;
    if(!init_pipeline_) throw Error(ErrorCode::invalid_input,"MSAA snapshot initialization unavailable");
    commands->setViewports(RenderViewport(0,0,shape_[0],shape_[1],0,1));
    commands->setScissors(RenderRect(0,0,shape_[0],shape_[1]));
    commands->setGraphicsPipelineLayout(init_layout_.get()); commands->setPipeline(init_pipeline_.get());
    commands->setGraphicsDescriptorSet(init_set_.get(),0);
    for(uint32_t s=0;s<shape_[2];++s) {
        shape_[3]=s; commands->setGraphicsPushConstants(0,shape_.data());
        commands->drawInstanced(3,1,0,0);
    }
}
void MsaaAttachments::read(plume::RenderCommandList* commands,plume::RenderTexture* color,plume::RenderTexture* depth) {
    using namespace plume;
    if(!read_pipeline_) {
        // The readback path, made on the first read: a pass that reads nothing back never allocates its buffer or pipeline.
        const size_t bytes=size_t(shape_[0])*shape_[1]*shape_[2]*8;
        RenderBufferStructuredView view(8);
        result_=device_->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes,RenderBufferFlag::STORAGE));
        valid<VulkanBuffer>(result_);
        compute_=device_->createShader(attachment_read_comp,sizeof(attachment_read_comp),"main",RenderShaderFormat::SPIRV);
        valid<VulkanShader>(compute_);
        RenderDescriptorRange read_ranges[]={{RenderDescriptorRangeType::TEXTURE,0,1},
            {RenderDescriptorRangeType::TEXTURE,1,1},{RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER,2,1}};
        RenderDescriptorSetDesc read_desc(read_ranges,3);
        read_set_=device_->createDescriptorSet(read_desc);valid<VulkanDescriptorSet>(read_set_);
        read_set_->setTexture(0,color,RenderTextureLayout::SHADER_READ);
        read_set_->setTexture(1,depth,RenderTextureLayout::SHADER_READ);
        read_set_->setBuffer(2,result_.get(),bytes,&view);
        RenderPushConstantRange read_push(0,0,0,16,RenderShaderStageFlag::COMPUTE);
        RenderPipelineLayoutDesc ld;
        ld.descriptorSetDescs=&read_desc;ld.descriptorSetDescsCount=1;
        ld.pushConstantRanges=&read_push;ld.pushConstantRangesCount=1;
        read_layout_=device_->createPipelineLayout(ld);valid<VulkanPipelineLayout>(read_layout_);
        read_pipeline_=device_->createComputePipeline(RenderComputePipelineDesc(read_layout_.get(),compute_.get(),8,8,1));
        valid<VulkanComputePipeline>(read_pipeline_);
    }
    commands->barriers(RenderBarrierStage::COMPUTE,RenderTextureBarrier(color,RenderTextureLayout::SHADER_READ));
    commands->barriers(RenderBarrierStage::COMPUTE,RenderTextureBarrier(depth,RenderTextureLayout::SHADER_READ));
    commands->setComputePipelineLayout(read_layout_.get()); commands->setPipeline(read_pipeline_.get());
    commands->setComputeDescriptorSet(read_set_.get(),0); commands->setComputePushConstants(0,shape_.data());
    commands->dispatch((shape_[0]+7)/8,(shape_[1]+7)/8,1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(static_cast<VulkanCommandList*>(commands)->vk,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
}
void MsaaAttachments::resolve_depth(plume::RenderCommandList* commands,plume::RenderTexture* depth,
                                    plume::RenderTexture* resolved_depth,DepthResolveMode depth_resolve_mode) {
    using namespace plume;
    if(!shared_ || !shared_->depth_pipeline || !depth_framebuffer_) throw Error(ErrorCode::invalid_input,"MSAA depth resolve unavailable");
    commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(depth,RenderTextureLayout::SHADER_READ));
    commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(resolved_depth,RenderTextureLayout::COLOR_WRITE));
    commands->setFramebuffer(depth_framebuffer_.get());
    commands->setViewports(RenderViewport(0,0,shape_[0],shape_[1],0,1));
    commands->setScissors(RenderRect(0,0,shape_[0],shape_[1]));
    commands->setGraphicsPipelineLayout(shared_->depth_layout.get());commands->setPipeline(shared_->depth_pipeline.get());
    vkCmdBindDescriptorSets(static_cast<VulkanCommandList*>(commands)->vk,VK_PIPELINE_BIND_POINT_GRAPHICS,
                            static_cast<VulkanPipelineLayout*>(shared_->depth_layout.get())->vk,0,1,&depth_vk_,0,nullptr);
    const uint32_t mode=static_cast<uint32_t>(depth_resolve_mode);
    commands->setGraphicsPushConstants(0,&mode);
    commands->drawInstanced(3,1,0,0);
    static_cast<VulkanCommandList*>(commands)->endActiveRenderPass();
    commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(resolved_depth,RenderTextureLayout::SHADER_READ));
}
void MsaaAttachments::collect(Image& image) {
    if(!result_) throw Error(ErrorCode::invalid_input,"MSAA collect without a read");
    const size_t count=size_t(shape_[0])*shape_[1]*shape_[2];
    image.samples=shape_[2];
    image.sample_rgba.resize(count*4); image.depth.resize(count);
    auto* result=valid<plume::VulkanBuffer>(result_); void* mapped=nullptr;
    require(vmaMapMemory(result->device->allocator,result->allocation,&mapped),"MSAA result map");
    auto invalidated=vmaInvalidateAllocation(result->device->allocator,result->allocation,0,count*8);
    if(invalidated==VK_SUCCESS) {
        const auto* words=static_cast<const uint32_t*>(mapped);
        for(size_t i=0;i<count;++i) {
            std::memcpy(image.sample_rgba.data()+i*4,words+i*2,4);
            image.depth[i]=std::bit_cast<float>(words[i*2+1]);
        }
    }
    vmaUnmapMemory(result->device->allocator,result->allocation);
    require(invalidated,"MSAA result invalidate");
}
}
