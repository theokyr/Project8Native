#include "draw_packet.h"

#include <cstdio>
#include "ground_material_capture.h"
#include "renderer.h"
#include <cmath>
#include <bit>
#include <cstring>
#include <unordered_set>
namespace thps::native_renderer {
namespace {
// True when every 32-bit word of the range is a finite float: one pass with no branch per word, so it vectorises. A caller that must name the
// offending lane falls back to its per-lane loop when this says no, so the messages and the accept/reject decision are unchanged. The per-lane
// loops (memcpy, isfinite, a branch each) ran over every vertex's every lane, about 3.6 million lanes a present and three times a draw (the adapter,
// the admission, the pass): the largest part of the pass's unattributed time.
bool all_finite_words(const uint8_t* data,size_t words) {
    uint32_t bad=0;
    for(size_t i=0;i<words;++i) {
        uint32_t bits;std::memcpy(&bits,data+i*4,4);
        bad|=uint32_t((bits&0x7F800000u)==0x7F800000u);
    }
    return bad==0;
}
}
void write_vertices(const DrawPacket& p,uint8_t* out) noexcept {
    if(!p.deferred_vertices) {if(!p.vertices.empty())std::memcpy(out,p.vertices.data(),p.vertices.size());return;}
    uint32_t cursor=0;
    for(const auto& part:p.vertices_parts) {
        if(!part.data)break;
        if(part.offset>cursor)std::memset(out+cursor,0,part.offset-cursor);
        std::memcpy(out+part.offset,part.data,part.bytes);
        cursor=part.offset+part.bytes;
    }
    if(p.deferred_vertices>cursor)std::memset(out+cursor,0,p.deferred_vertices-cursor);
}
std::vector<uint8_t> vertex_bytes_copy(const DrawPacket& p) {
    if(!p.deferred_vertices)return p.vertices;
    std::vector<uint8_t> bytes(p.deferred_vertices);
    write_vertices(p,bytes.data());
    return bytes;
}
void materialize_vertices(DrawPacket& p) {
    if(!p.deferred_vertices)return;
    p.vertices=vertex_bytes_copy(p);
    p.deferred_vertices=0;p.vertices_parts={};
}
void validate_packet(const DrawPacket& p, bool first_draw) {
    auto require=[](bool valid,const char* reason) {
        if(!valid) throw Error(ErrorCode::invalid_input,reason);
    };
    require(p.abi==DrawPacket::Abi::authored_color_v1 || p.abi==DrawPacket::Abi::retail_ui_v1 || p.abi==DrawPacket::Abi::ui_dd_fixture_v1 || p.abi==DrawPacket::Abi::ui_dual_fixture_v1 || p.abi==DrawPacket::Abi::scene_textured_v1 || p.abi==DrawPacket::Abi::scene_color_v1 || p.abi==DrawPacket::Abi::scene_material_v1 || p.abi==DrawPacket::Abi::scene_depth_v1 || p.abi==DrawPacket::Abi::scene_depth_textured_v1 || p.abi==DrawPacket::Abi::scene_depth_textured_v2 || p.abi==DrawPacket::Abi::scene_atmosphere_v1 || p.abi==DrawPacket::Abi::postfx_downsample_v1 || p.abi==DrawPacket::Abi::scene_fog_v1 || p.abi==DrawPacket::Abi::scene_translated_v1,"Unknown packet ABI");
    require(p.width>0 && p.height>0 && p.width<=4096 && p.height<=4096,"Invalid target dimensions");
    require(p.samples==1 || p.samples==2,"Unsupported sample count");
    require(!p.depth_resolve_order || (p.abi==DrawPacket::Abi::scene_fog_v1 &&
        p.depth_resolve_order<4096 && p.depth_resolve_order+1==p.draw_id),"Invalid CPU fog resolve dependency");
    if(p.attachment_target)require(p.samples==(1u<<((p.attachment_target->surface>>16)&3)),"CPU target sample count differs");
    require(!p.initial_clear_order || (p.attachment_target && p.initial_clear && p.initial_clear_order<p.draw_id),
        "CPU clear initialization identity/state missing");
    if(p.missing_material_checker) {
        // A checker packet keeps the refused draw's geometry, target, depth state and vertex program and replaces only its pixel stage (the checker is
        // opaque and samples nothing). The family texture rules below describe a material this packet does not have, so they are not applied; what the
        // pass does need is a vertex buffer that divides by its stride, triangles, both programs, and no blend or alpha test.
        require(p.textures.empty(),"Missing-material checker binds a texture");
        require(p.stride!=0 && !p.vertices.empty() && p.vertices.size()%p.stride==0,"Missing-material checker vertex shape");
        require(p.indices_size()>=3 && !p.vertex_shader.spirv.empty() && !p.pixel_shader.spirv.empty(),
            "Missing-material checker program or indices missing");
        require(!p.blend && !p.alpha_test,"Missing-material checker blend/alpha state");
        return;
    }
    if(p.postfx_graph) {
        require(p.abi==DrawPacket::Abi::postfx_downsample_v1 && p.samples==1 &&
            p.postfx_source_draws && p.postfx_graph->target.surface && p.textures.size()<=2,"CPU postfx graph target/state");
        for(size_t i=0;i<2;++i) {
            const auto& source=p.postfx_graph->sources[i];
            require(!source || (i<p.textures.size() && source->target.surface && source->order &&
                source->order<p.draw_id),"CPU postfx graph resolve identity");
            // Preserve an available raw control even when it carries clears.
            // The graph must prove its side-effect contract before reuse;
            // generic archive validation must not turn unknown into no-clear.
            require(!(*p.postfx_source_draws)[i] || source.has_value(),"CPU postfx graph producer has no resolve");
        }
    }
    if(p.exposure_history) {
        const auto& h=*p.exposure_history;const auto& o=h.output;
        if(p.abi!=DrawPacket::Abi::postfx_downsample_v1 || !p.postfx_source_draws ||
           p.pixel_shader.source_hash!=0xB483156AEF85FDEAull || p.width!=1 || p.height!=1 ||
           p.samples!=1 || p.textures.size()!=2 || p.textures[1].width!=1 || p.textures[1].height!=1 ||
           p.textures[1].format!=TexturePacket::Format::rgba8 || !o.device || !o.call || !o.order ||
           o.order!=p.draw_id || (*p.postfx_source_draws)[1])
            throw Error(ErrorCode::invalid_input,"Exposure history output identity/shape");
        if(h.input) {
            const auto& i=*h.input;
            if(i.device!=o.device || !i.call || !i.order || i.call>=o.call ||
               i.present_count>=o.present_count || o.present_count-i.present_count!=1)
                throw Error(ErrorCode::invalid_input,"Exposure history input identity");
        }
        if(h.native_startup) {
            const auto seed=p.textures[1].bytes();
            require(!p.blend && p.color_write_mask==15 && p.pixel_constants.size()==2 &&
                seed.size()==4 && seed[0]==0 && seed[1]==0 && seed[2]==0 && seed[3]==0,
                "Native exposure bootstrap requires unblended RGB and an authored zero seed");
            for(const auto& row:p.pixel_constants)for(auto value:row)
                require(std::isfinite(std::bit_cast<float>(value)),"Native exposure bootstrap constant is nonfinite");
        }
    }
    if(p.postfx_source_draws) {
        require(p.abi==DrawPacket::Abi::postfx_downsample_v1,"CPU postfx source on non-postfx packet");
        for(size_t i=0;i<p.postfx_source_draws->size();++i) {
            const auto source=(*p.postfx_source_draws)[i];
            require(!source || (i<p.textures.size() && source<p.draw_id),"CPU postfx source slot/order");
        }
    }
    const uint64_t pixels=uint64_t(p.width)*p.height*p.samples;
    require(pixels<=16*1024*1024,"Attachment budget exceeded");
    if(first_draw && p.initial_clear) {
        require(p.initial_color.empty() && p.initial_depth.empty(),"Clear and snapshot initialization conflict");
        require(std::isfinite(p.initial_clear->depth) && p.initial_clear->depth>=0 && p.initial_clear->depth<=1,"Invalid clear depth");
    } else if(first_draw) require(p.initial_color.size()==pixels*4 && p.initial_depth.size()==pixels,"Incomplete initial attachments");
    else require(!p.initial_clear && p.initial_color.empty() && p.initial_depth.empty(),"Pass continuation must not reinitialize attachments");
    for(float depth:p.initial_depth) require(std::isfinite(depth) && depth>=0 && depth<=1,"Invalid initial depth");
    const bool translated=p.abi==DrawPacket::Abi::scene_translated_v1;
    require((translated && p.stride==0 && p.guest_vertices && p.guest_base%4==0 &&
            p.fetch_size()==192 && p.system_constants.size()==128 &&
            p.texture_bindings.size()==p.textures.size() && !p.vertex_constants.empty() &&
            !p.pixel_constants.empty()) ||
        (p.stride==28 || (p.abi==DrawPacket::Abi::scene_color_v1 && p.stride==32) || ((p.abi==DrawPacket::Abi::scene_textured_v1 || p.abi==DrawPacket::Abi::scene_fog_v1) && p.stride==48) || (p.abi==DrawPacket::Abi::postfx_downsample_v1 && p.stride==24) || ((p.abi==DrawPacket::Abi::scene_depth_textured_v1 || p.abi==DrawPacket::Abi::scene_depth_textured_v2) && p.stride==20) || ((p.abi==DrawPacket::Abi::retail_ui_v1 || p.abi==DrawPacket::Abi::ui_dual_fixture_v1 || p.abi==DrawPacket::Abi::scene_atmosphere_v1) && p.stride==36) ||
        (p.abi==DrawPacket::Abi::scene_material_v1 && (p.stride==44 || p.stride==68 || p.stride==84 || p.stride==148 || (p.stride==sizeof(GroundVertex) && ground_material_spec(p)))) ||
        // The register image is the one layout that is a whole number of vec4s.
        (p.vertex_register_image && p.stride%16==0 && p.stride>=16 && p.stride<=64*16)),"Unsupported vertex layout");
    // The register-image form is the one layout that is a whole number of
    // vec4s, so it is checked as its own stride rule rather than joining the
    // hand-authored list above.
    if(p.vertex_register_image)
        require(p.abi==DrawPacket::Abi::scene_material_v1 && p.stride%16==0 &&
                p.stride>=16 && p.stride<=64*16 && p.vertex_constants.size()==256 &&
                !p.pixel_constants.empty(),"Unsupported vertex register image layout");
    // A translated packet carries guest memory, not a vertex layout: the stride
    // is zero and the bound is the stream's own vertex count, which the packet
    // builder computed from the guest's fetch constants.
    // A deferred composite (translated only) has its size and its parts in place of the bytes: each part inside it, in order.
    if(p.deferred_vertices) {
        require(translated && p.vertices.empty() && p.vertices_identity && p.vertices_parts[0].data,"Deferred guest memory outside a translated packet");
        uint64_t cursor=0;
        for(const auto& part:p.vertices_parts) {
            if(!part.data)break;
            require(part.offset>=cursor && uint64_t(part.offset)+part.bytes<=p.deferred_vertices,"Deferred guest memory part outside its range");
            cursor=uint64_t(part.offset)+part.bytes;
        }
    }
    const size_t vertex_size=vertex_bytes(p);
    require(vertex_size!=0 && vertex_size<=4*1024*1024 &&
        (translated ? vertex_size%4==0 : vertex_size%p.stride==0),"Invalid vertex byte range");
    require(!p.indices_empty() && p.indices_size()<=1024*1024 && p.indices_size()%3==0,"Invalid triangle index range");
    const size_t vertices=translated?p.guest_vertices:p.vertices.size()/p.stride;
    if(translated && p.highest_index_known) {
        require(p.highest_index<vertices,"Index outside owned vertex range");
    } else {
        uint32_t highest=0;
        for(const uint32_t index:p.indices)highest=highest>index?highest:index;
        require(highest<vertices,"Index outside owned vertex range");
    }
    for(float value:p.viewport) require(std::isfinite(value),"Nonfinite viewport");
    require(p.viewport[2]>0 && p.viewport[3]>0 && p.viewport[4]>=0 && p.viewport[5]<=1 && p.viewport[4]<=p.viewport[5],"Invalid viewport extent/depth");
    require(p.scissor[0]>=0 && p.scissor[1]>=0 && p.scissor[2]>=p.scissor[0] && p.scissor[3]>=p.scissor[1] && uint32_t(p.scissor[2])<=p.width && uint32_t(p.scissor[3])<=p.height,"Invalid scissor");
    if(p.abi!=DrawPacket::Abi::authored_color_v1 && p.abi!=DrawPacket::Abi::scene_color_v1 &&
       p.abi!=DrawPacket::Abi::scene_depth_v1 && p.abi!=DrawPacket::Abi::scene_depth_textured_v1 &&
       p.abi!=DrawPacket::Abi::scene_depth_textured_v2) {
        for(float value:p.ndc_scale) require(std::isfinite(value),"Nonfinite NDC scale");
        for(float value:p.ndc_offset) require(std::isfinite(value),"Nonfinite NDC offset");
        for(size_t offset=0;!translated && offset<p.vertices.size();offset+=p.stride) {
            if(p.vertex_register_image) {
                // Every lane is a decoded guest fetch, so a non-finite lane
                // means the decode or the stream is wrong rather than a
                // legitimate value. There is no CPU clip position to test: the
                // translated program exports the guest's own position, and the
                // CPU never reconstructs the transform that produced it.
                if(!all_finite_words(p.vertices.data()+offset,p.stride/4))
                    for(size_t lane=0;lane<p.stride;lane+=4) {
                        float value; std::memcpy(&value,p.vertices.data()+offset+lane,4);
                        require(std::isfinite(value),"Nonfinite vertex register lane");
                    }
                continue;
            }
            float position[4]; std::memcpy(position,p.vertices.data()+offset,16);
            for(float value:position) require(std::isfinite(value),"Nonfinite UI position");
            if(p.abi==DrawPacket::Abi::scene_material_v1 || p.abi==DrawPacket::Abi::scene_atmosphere_v1)
                require(position[3]!=0.f,"Scene clip W is zero");
            else if(p.abi!=DrawPacket::Abi::scene_fog_v1 && !is_world_textured_packet(p))
                require(position[3]==1.f,"UI bootstrap requires observed W=1 domain");
            if(p.stride>20 && !all_finite_words(p.vertices.data()+offset+20,(p.stride-20)/4))
                for(size_t uv=20;uv<p.stride;uv+=4) {
                    float value; std::memcpy(&value,p.vertices.data()+offset+uv,4);
                    require(std::isfinite(value),"Nonfinite UI UV");
                }
        }
    }
    if(p.abi==DrawPacket::Abi::scene_fog_v1) {
        require(p.stride==48 && p.samples==2 && p.textures.empty() && p.vertex_constants.empty() &&
            p.pixel_constants.size()==4 && p.vertex_shader.source_hash==0xD29F793A3627368Full &&
            p.pixel_shader.source_hash==0x871053C761F556B8ull,"Native fog packet contract");
        const auto f=[&](size_t row,size_t word){return std::bit_cast<float>(p.pixel_constants[row][word]);};
        for(const auto [row,word]:{std::pair{0u,0u},{1u,2u},{1u,3u},{2u,1u},{2u,2u},{2u,3u},{3u,0u},{3u,1u}})
            require(std::isfinite(f(row,word)),"Nonfinite consumed fog constant");
        require(f(0,0)>0 && f(2,1)>0 && f(2,2)>0 && f(2,3)>0 &&
            f(1,3)+f(3,0)>0 && f(1,2)+f(1,3)+f(3,0)>0,"Native fog reciprocal domain");
    }
    // A translated pair carries the control words when its program reads the bool/loop banks (39f5dcc8); a bridge only for the refractive material.
    require(p.abi==DrawPacket::Abi::scene_translated_v1 || p.shader_controls.has_value()==is_refractive_material(p),
            "Shader control ownership does not match material");
    require(p.vertex_constants.size()<=256 && p.pixel_constants.size()<=256,"Constant budget exceeded");
    require(p.textures.size()<=DrawPacket::maximum_textures,"Texture budget exceeded");
    require(!p.native_texture_mask || (p.abi==DrawPacket::Abi::postfx_downsample_v1 &&
        p.native_texture_mask<=3 && !(p.native_texture_mask>>p.textures.size())),"Native sampler mask/ABI");
    uint64_t texture_bytes=0;
    for(size_t slot=0;slot<p.textures.size();++slot) {
        const auto& texture=p.textures[slot];
        const auto payload=texture.bytes();
        require(texture.width>0 && texture.height>0 && texture.width<=4096 && texture.height<=4096,"Invalid texture extent");
        require(uint32_t(texture.format)<=uint32_t(TexturePacket::Format::r32_float),"Unsupported texture format");
        require(texture.dimension==TexturePacket::Dimension::image_2d ||
            (texture.dimension==TexturePacket::Dimension::cube && texture.width==texture.height &&
             uint32_t(texture.format)<=uint32_t(TexturePacket::Format::bc5_unorm) &&
             texture.address_u==TexturePacket::Address::clamp && texture.address_v==TexturePacket::Address::clamp &&
             p.abi!=DrawPacket::Abi::postfx_downsample_v1),"Unsupported texture dimension/face shape");
        const bool blocks=texture.format==TexturePacket::Format::bc1_rgba ||
            texture.format==TexturePacket::Format::bc3_rgba || texture.format==TexturePacket::Format::bc5_unorm;
        const uint32_t block_bytes=texture.format==TexturePacket::Format::bc1_rgba?8:16;
        const uint32_t row=blocks?((texture.width+3)/4)*block_bytes:texture.width*4;
        const uint32_t rows=blocks?(texture.height+3)/4:texture.height;
        const bool native=p.native_texture_mask&(1u<<slot);
        uint64_t expected=uint64_t(row)*rows*texture.array_layers();
        require(texture.mips.size()<=12 && (texture.mips.empty() || texture.dimension==TexturePacket::Dimension::image_2d),"Unsupported texture mip chain");
        uint32_t prior_width=texture.width,prior_height=texture.height;
        for(const auto& mip:texture.mips) {
            const uint32_t mip_row=blocks?((mip.width+3)/4)*block_bytes:mip.width*4;
            const uint32_t mip_rows=blocks?(mip.height+3)/4:mip.height;
            require(mip.width==std::max(prior_width/2,1u) && mip.height==std::max(prior_height/2,1u) &&
                mip.row_bytes==mip_row && mip.offset==expected,"Invalid texture mip layout");
            expected+=uint64_t(mip_row)*mip_rows;prior_width=mip.width;prior_height=mip.height;
        }
        // A texture the title resolved a natively rendered pass into carries its content on the GPU (RenderSession::resolve_region): its payload is empty by
        // design, exactly like a native sampler slot's.
        const bool resolved_native=(texture.guest_address!=0 && payload.empty());
        if(!(texture.row_bytes==row && ((native||resolved_native)?payload.empty():payload.size()==expected))) {
            // stderr is not captured by the run harness, so the numbers go to a file: an unread diagnostic is the same as no
            // diagnostic, and this rejection has cost several runs already.
            if(FILE* f=std::fopen("/tmp/thp8-texture-reject.log","a");f!=nullptr) {
                std::fprintf(f,"texture %u: %ux%u format=%u row_bytes=%u expected_row=%u payload=%zu expected=%llu native=%d\n",
                             slot,texture.width,texture.height,uint32_t(texture.format),texture.row_bytes,row,
                             payload.size(),(unsigned long long)expected,int(native));
                std::fclose(f);
            }
            require(false,"Incomplete texture bytes or native sampler payload");
        }
        require(!native || texture.format==TexturePacket::Format::rgba8 || texture.format==TexturePacket::Format::r32_float,"Native sampler format");
        require(uint32_t(texture.min_filter)<=1 && uint32_t(texture.mag_filter)<=1 && uint32_t(texture.mip_filter)<=1 &&
            (texture.max_anisotropy==1 || texture.max_anisotropy==2 || texture.max_anisotropy==4 ||
             texture.max_anisotropy==8 || texture.max_anisotropy==16) &&
            uint32_t(texture.address_u)<=1 && uint32_t(texture.address_v)<=1,"Unsupported sampler");
        texture_bytes+=payload.size();
        require(texture_bytes<=64*1024*1024,"Texture byte budget exceeded");
    }
    for(const auto* shader:{&p.vertex_shader,&p.pixel_shader}) {
        require(shader->spirv.size()>=5 && shader->spirv.size()<=262144 && shader->spirv[0]==0x07230203,"Invalid SPIR-V artifact");
        require(shader->source_words.size()<=16384,"Shader source budget exceeded");
        require(shader->specialization.size()<=64,"Specialization budget exceeded");
        // At most 64 entries, usually a handful: a pairwise check, not a hash set allocated for every packet of every pass.
        for(size_t i=0;i<shader->specialization.size();++i)
            for(size_t j=0;j<i;++j) require(shader->specialization[i].id!=shader->specialization[j].id,"Duplicate specialization ID");
        if(p.abi==DrawPacket::Abi::retail_ui_v1) require(shader->source_hash && !shader->source_words.empty(),"Retail shader provenance missing");
    }
    require(p.color_write_mask<=15,"Invalid color write mask");
    for(const auto& channel:{p.color_blend,p.alpha_blend}) {
        require(uint32_t(channel.source)<=10 && uint32_t(channel.destination)<=10,"Unknown blend factor");
        require(uint32_t(channel.operation)<=4,"Unknown blend operation");
    }
    require(uint32_t(p.depth_compare)<=3 && uint32_t(p.alpha_compare)<=3,"Unknown comparison operation");
    // Any packet that tests or writes depth may carry the title's bias (PA_SU_POLY_OFFSET, applied the SDK's way to every draw); the rule
    // used to allow it on the two depth-pass ABIs only, from when the oracle was its one source, and refused the skater's shadow casters.
    require(std::isfinite(p.depth_bias_constant_factor) && std::isfinite(p.depth_bias_slope_factor) &&
        (!(p.depth_bias_constant_factor || p.depth_bias_slope_factor) || p.depth_write || p.depth_test),"Invalid depth bias");
    require(std::isfinite(p.alpha_reference) && p.alpha_reference>=0 && p.alpha_reference<=1,"Invalid alpha reference");
}
bool& trust_admitted_packets_setting() {static bool trust=false;return trust;}
bool& lean_texture_prefetch_skip_setting() {static bool skip=false;return skip;}
bool& packet_prefetch_hot_setting() {static bool hot=false;return hot;}
uint32_t& ledger_prefetch_setting() {static uint32_t distance=0;return distance;}
namespace {
// The fields the presenter sets on an admitted packet after the conversion validated it (validate_packet's rules for them).
void validate_admitted_packet(const DrawPacket& p) {
    auto require=[](bool valid,const char* reason) {
        if(!valid) throw Error(ErrorCode::invalid_input,reason);
    };
    require(p.width>0 && p.height>0 && p.width<=4096 && p.height<=4096,"Invalid target dimensions");
    require(p.samples==1 || p.samples==2,"Unsupported sample count");
    if(p.attachment_target)require(p.samples==(1u<<((p.attachment_target->surface>>16)&3)),"CPU target sample count differs");
    require(!p.initial_clear_order || (p.attachment_target && p.initial_clear && p.initial_clear_order<p.draw_id),
        "CPU clear initialization identity/state missing");
    require(uint64_t(p.width)*p.height*p.samples<=16*1024*1024,"Attachment budget exceeded");
}
// The shared payloads a pass has counted once (validate_pass_impl's byte budget): an open-addressed set stamped per pass, per thread. An
// unordered_set allocated a node for every texture of every draw (~8,000 a heavy frame on the presenter's thread).
struct CountedPayloads {
    std::vector<std::pair<const void*,uint32_t>> slots;
    uint32_t stamp=0;
    size_t used=0;
    void begin(size_t expected) {
        size_t want=64;
        while(want<expected*2)want<<=1;
        if(slots.size()<want || ++stamp==0) {slots.assign(want,{nullptr,0});stamp=1;}
        used=0;
    }
    bool insert(const void* key) {   // true when the key was not counted in this pass yet
        if(used*2>=slots.size()) {   // past half full: grow, keeping this pass's keys
            std::vector<std::pair<const void*,uint32_t>> old;old.swap(slots);
            slots.assign(old.size()*2,{nullptr,0});used=0;
            for(const auto& [k,s]:old)if(s==stamp)insert(k);
        }
        const size_t mask=slots.size()-1;
        size_t at=(reinterpret_cast<uintptr_t>(key)>>4)*0x9E3779B97F4A7C15ull>>17&mask;
        for(;;at=(at+1)&mask) {
            auto& slot=slots[at];
            if(slot.second!=stamp) {slot={key,stamp};++used;return true;}
            if(slot.first==key)return false;
        }
    }
};
void validate_pass_impl(PacketRefs packets, bool initialize, std::span<const std::exception_ptr> checked) {
    if(packets.empty() || packets.size()>4096)
        throw Error(ErrorCode::invalid_input,"Invalid pass draw count");
    const auto& first=packets.front();
    uint64_t bytes=0, previous=0;
    thread_local CountedPayloads shared_textures;
    shared_textures.begin(packets.size()*4);
    // Validation is each packet's first touch in a pass, and a heavy frame's packets are cold (built on other cores, larger than the Deck's L3):
    // the packet three ahead and the texture list two ahead are fetched while this one is checked (the presenter's draw loop does the same).
    const bool hot_lines=packet_prefetch_hot_setting();
    const auto prefetch_struct=[hot_lines](const DrawPacket& q) {prefetch_packet(q,hot_lines);};
    const bool skip_lean=lean_texture_prefetch_skip_setting();
    const auto prefetch_textures=[skip_lean](const DrawPacket& q) {
        const char* textures=reinterpret_cast<const char*>(q.textures.data());
        if(!(skip_lean && lean_planned_from_memo(q)))
            for(size_t line=0;line<q.textures.size()*sizeof(TexturePacket);line+=64)__builtin_prefetch(textures+line);
        __builtin_prefetch(q.indices_data());
    };
    for(size_t i=0;i<3 && i<packets.size();++i)prefetch_struct(packets[i]);
    for(size_t i=0;i<2 && i<packets.size();++i)prefetch_textures(packets[i]);
    for(size_t i=0;i<packets.size();++i) {
        if(i+3<packets.size())prefetch_struct(packets[i+3]);
        if(i+2<packets.size())prefetch_textures(packets[i+2]);
        const auto& p=packets[i];
        if(checked.empty()) {
            if(p.admitted && i>0 && trust_admitted_packets_setting())validate_admitted_packet(p);
            else validate_packet(p,initialize && i==0);
        }
        else if(checked[i])std::rethrow_exception(checked[i]);
        if(p.width!=first.width || p.height!=first.height || p.samples!=first.samples || p.frame_id!=first.frame_id || p.attachment_target!=first.attachment_target)
            throw Error(ErrorCode::invalid_input,"Pass target or frame mismatch");
        if((!initialize || packets.size()>1) && (!p.draw_id || p.draw_id<=previous || !p.resource_generation))
            throw Error(ErrorCode::invalid_input,"Pass requires ordered draw and resource identities");
        previous=p.draw_id;
        if(p.admitted && p.lean_checked && p.lean_decline==0xFF && p.lean_budget_bytes && trust_admitted_packets_setting()) {
            // A converter-checked packet's share, summed where it was converted (its textures carry no per-pass payload). The composer only
            // clears a packet's initial snapshots, so the sum can only be larger than what the packet now holds.
            bytes+=p.lean_budget_bytes;
            if(bytes>256*1024*1024) throw Error(ErrorCode::invalid_input,"Pass byte budget exceeded");
            continue;
        }
        bytes+=vertex_bytes(p)+p.indices_size()*4+p.initial_color.size()+p.initial_depth.size()*4;
        bytes+=(p.vertex_constants.size()+p.pixel_constants.size())*16;
        for(const auto* shader:{&p.vertex_shader,&p.pixel_shader})
            bytes+=(shader->spirv.size()+shader->source_words.size())*4+shader->specialization.size()*8;
        for(const auto& texture:p.textures) if(!texture.shared_rgba || shared_textures.insert(texture.shared_rgba.get()))
            bytes+=texture.bytes().size();
        if(bytes>256*1024*1024) throw Error(ErrorCode::invalid_input,"Pass byte budget exceeded");
    }
}
}
void validate_pass(PacketRefs packets, bool initialize) {validate_pass_impl(packets,initialize,{});}
void validate_pass(PacketRefs packets, bool initialize, std::span<const std::exception_ptr> checked) {
    if(checked.size()!=packets.size())throw Error(ErrorCode::invalid_input,"Pass prechecked count differs");
    validate_pass_impl(packets,initialize,checked);
}

}
