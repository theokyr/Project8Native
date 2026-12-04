#include "title_postfx_graph.h"
#include "renderer.h"
#include <algorithm>
#include <map>
#include <tuple>
#include <cstring>
namespace thps::native_renderer {
namespace {
// An EDRAM tile holds 1280 samples (5120 bytes), so its shape follows the sample count: 1X 80 by 16, 2X 80 by 8, 4X 40 by 8
// (decomp render_targets_create.cpp). The base is in tiles and a row of tiles is ceil(pitch / tile width) tiles.
struct ColorLayout {uint32_t base,pitch_tiles,tile_w,tile_h;};
ColorLayout color_layout(DrawPacket::AttachmentTarget target,uint32_t width,uint32_t height) {
    const auto pitch=target.surface&0x3fffu;
    // RB_COLOR_INFO: 11-bit physical base, RGBA8 format zero, exponent zero. The MSAA field 3 is reserved.
    const auto msaa=(target.surface>>16)&3;
    // A width past the pitch is allowed: the tiles stay linear (base + row * tiles + column), so a source that wraps its pitch reaches
    // real EDRAM tiles. A destination that wraps is refused where a copy would land in it (below).
    if((target.color&~0x7ffu) || msaa==3 ||
       !pitch || pitch>8192 || !width || !height || width>4096 || height>4096)
        throw Error(ErrorCode::unsupported,("Postfx alias requires RGBA8 nonwrapping targets: surface="+std::to_string(target.surface)+
            " color="+std::to_string(target.color)+" size="+std::to_string(width)+"x"+std::to_string(height)).c_str());
    const uint32_t tile_w=msaa==2?40u:80u,tile_h=msaa==0?16u:8u;
    const auto tiles=(pitch+tile_w-1)/tile_w,base=target.color&0x7ffu;
    if(uint64_t(base)+uint64_t((height-1)/tile_h)*tiles+(width-1)/tile_w>=2048)
        throw Error(ErrorCode::unsupported,"Postfx alias EDRAM address wraps");
    return {base,tiles,tile_w,tile_h};
}
// The EDRAM tiles a rectangle of a layout touches, sorted and unique.
std::vector<uint32_t> rectangle_tiles(const ColorLayout& l,uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1) {
    std::vector<uint32_t> tiles;
    for(uint32_t row=y0/l.tile_h;row<=(y1-1)/l.tile_h;++row)
        for(uint32_t col=x0/l.tile_w;col<=(x1-1)/l.tile_w;++col)
            tiles.push_back(l.base+row*l.pitch_tiles+col);
    std::sort(tiles.begin(),tiles.end());
    tiles.erase(std::unique(tiles.begin(),tiles.end()),tiles.end());
    return tiles;
}
std::array<uint32_t,4> written_rectangle(const DrawPacket& p) {
    constexpr float quad[]={-1,-1,1,1,0,0, 1,-1,1,1,1,0, -1,1,1,1,0,1, 1,1,1,1,1,1};
    if(p.vertex_shader.source_hash!=0x11215C54F02E6FF6ull || p.stride!=24 ||
       p.vertices.size()!=sizeof(quad) || std::memcmp(p.vertices.data(),quad,sizeof(quad)) ||
       p.indices!=std::vector<uint32_t>{0,1,2,2,1,3} ||
       p.viewport!=std::array<float,6>{0,0,float(p.width),float(p.height),0,1} ||
       p.stencil_equal || p.scissor[0]>=p.scissor[2] || p.scissor[1]>=p.scissor[3])
        throw Error(ErrorCode::unsupported,"CPU postfx write coverage is not a qualified full quad");
    return {uint32_t(p.scissor[0]),uint32_t(p.scissor[1]),uint32_t(p.scissor[2]),uint32_t(p.scissor[3])};
}
}
std::vector<PostfxTargetCopy> map_postfx_color_alias(uint64_t producer,
    DrawPacket::AttachmentTarget source,uint32_t source_width,uint32_t source_height,
    std::array<uint32_t,4> written,DrawPacket::AttachmentTarget destination,
    uint32_t destination_width,uint32_t destination_height) {
    const auto src=color_layout(source,source_width,source_height);
    const auto dst=color_layout(destination,destination_width,destination_height);
    if(!producer || written[0]>=written[2] || written[1]>=written[3] ||
       written[2]>source_width || written[3]>source_height)
        throw Error(ErrorCode::invalid_input,"Postfx alias written rectangle");
    if(src.tile_w!=dst.tile_w || src.tile_h!=dst.tile_h) {
        // The same EDRAM bytes are not the same pixels across layouts (a 2X tile holds two samples per pixel), so an alias between
        // layouts would be a per-sample map, which is not modelled. Only a shared tile refuses; disjoint ranges never alias.
        const auto written_tiles=rectangle_tiles(src,written[0],written[1],written[2],written[3]);
        const auto destination_tiles=rectangle_tiles(dst,0,0,destination_width,destination_height);
        for(const auto tile:written_tiles)
            if(std::binary_search(destination_tiles.begin(),destination_tiles.end(),tile))
                throw Error(ErrorCode::unsupported,"Postfx alias crosses EDRAM tile layouts");
        return {};
    }
    std::vector<PostfxTargetCopy> result;
    for(uint32_t y=written[1];y<written[3];) {
        const auto bottom=std::min(written[3],(y/src.tile_h+1)*src.tile_h);
        for(uint32_t x=written[0];x<written[2];) {
            const auto right=std::min(written[2],(x/src.tile_w+1)*src.tile_w);
            const auto tile=src.base+(y/src.tile_h)*src.pitch_tiles+x/src.tile_w;
            if(tile>=dst.base) {
                const auto relative=tile-dst.base;
                const auto dx=(relative%dst.pitch_tiles)*dst.tile_w+x%dst.tile_w;
                const auto dy=(relative/dst.pitch_tiles)*dst.tile_h+y%dst.tile_h;
                if(dx<destination_width && dy<destination_height) {
                    const auto w=std::min(right-x,destination_width-dx);
                    const auto h=std::min(bottom-y,destination_height-dy);
                    if(result.size()>=4096)throw Error(ErrorCode::backpressure,"Postfx alias copy budget");
                    result.push_back({producer,{x,y,x+w,y+h},{dx,dy}});
                }
            }
            x=right;
        }
        y=bottom;
    }
    // A copy writes destination pixels by their tile position, which is one pixel per tile only when the destination does not wrap.
    if(!result.empty() && destination_width>(destination.surface&0x3fffu))
        throw Error(ErrorCode::unsupported,"Postfx alias destination wraps its pitch");
    return result;
}
std::vector<TitlePostfxNode> compile_title_postfx_graph(std::span<const DrawPacket> packets,const DrawPacket& scene,
    bool phase_proven) {
    if(packets.empty() || packets.size()>512 || !scene.frame_id || !scene.draw_id ||
       scene.draw_id>UINT64_MAX-2 || !scene.attachment_target)
        throw Error(ErrorCode::invalid_input,"CPU postfx graph scene identity");
    using Target=std::tuple<uint32_t,uint32_t,uint32_t>;
    // The surface is the physical target. The color and depth words of one surface differ between its ops (the same surface reads 0
    // and 989), so they are not part of the identity.
    const auto target=[](const DrawPacket::AttachmentTarget& t){return Target{t.surface,0u,0u};};
    // The supplied scene is the existing immutable scene-resolve input. Its
    // retained key is not a guest operation ordinal. Start postfx ownership at
    // its first color resolve; earlier scene-tail coverage is a separate gate.
    uint64_t scene_snapshot=UINT64_MAX;
    struct Event {bool draw=false;DrawPacket::PostfxResolve resolve;};
    std::map<uint64_t,Event> events;
    for(const auto& p:packets) {
        validate_packet(p);
        if(!p.postfx_graph || !events.emplace(p.draw_id,Event{true,{}}).second)
            throw Error(ErrorCode::invalid_input,"CPU postfx operation collision");
        for(size_t i=0;i<p.textures.size();++i)if(const auto& r=p.postfx_graph->sources[i]) {
            if(r->control && !((p.textures[i].format==TexturePacket::Format::rgba8 && *r->control==0x100040u) ||
                              (p.textures[i].format==TexturePacket::Format::r32_float && *r->control==4u)))
                throw Error(ErrorCode::unsupported,"CPU postfx resolve control differs from sampled format");
            const auto [it,inserted]=events.emplace(r->order,Event{false,*r});
            if(!inserted && (it->second.draw || it->second.resolve!=*r))
                throw Error(ErrorCode::invalid_input,"CPU postfx conflicting resolve event");
            if(!(*p.postfx_source_draws)[i] && r->target.surface==scene.attachment_target->surface &&
               p.textures[i].format==TexturePacket::Format::rgba8)
                scene_snapshot=std::min(scene_snapshot,r->order);
        }
    }
    const auto continuous=[&](uint64_t begin,uint64_t end) {
        if(begin>=end || end-begin>4096)throw Error(ErrorCode::invalid_input,"CPU postfx ownership interval");
        for(auto order=begin;order<end;++order) {
            const auto event=events.find(order);
            if(event==events.end()) {
                // With the caller-proven phase-order invariant, an ordinal
                // inside the chain that no packet draws is not a guest draw,
                // and guest target clears are owned by their following draw's
                // marker, which is itself a packet draw. It is the guest's
                // post-class bookkeeping — the produced-surface resolve
                // marker at draw+1 for an output no packet consumes (captured
                // DoF chain orders 1673/1693 of frame 2241) — which neither
                // draws nor clears and is inert for the native timeline.
                // Ordinals below the first packet draw still require full
                // accounting: they overlap the scene tail, where unmodelled
                // draws are possible.
                if(phase_proven && order>=packets.front().draw_id)continue;
                throw Error(ErrorCode::unsupported,"CPU postfx ownership has an unknown operation");
            }
            if(!event->second.draw) {
                const auto control=event->second.resolve.control;
                if(!control || (*control!=0x100040u && *control!=4u))
                    throw Error(ErrorCode::unsupported,"CPU postfx ownership has unknown or clearing resolve control");
            }
        }
    };
    struct Write {
        uint64_t order,key,horizon;uint32_t width,height;
        DrawPacket::AttachmentTarget target;
        std::array<uint32_t,4> written;
        bool sample_invariant=false;
    };
    std::map<Target,std::vector<Write>> writes;
    std::vector<Write> physical_writes;
    writes[target(*scene.attachment_target)].push_back({scene.draw_id,scene.draw_id+1,scene_snapshot,
        scene.width,scene.height,*scene.attachment_target,{0,0,scene.width,scene.height},false});
    // Diagnostic: the packet being composed, so a refusal names its own identities.
    std::string where;
    const auto identity_text=[](const DrawPacket::AttachmentTarget& t,uint64_t order) {
        return std::to_string(t.surface)+"/"+std::to_string(t.color)+"/"+std::to_string(t.depth)+"@"+std::to_string(order);
    };
    const auto before=[&](const DrawPacket::AttachmentTarget& t,uint64_t order)->const Write& {
        const auto found=writes.find(target(t));
        if(found!=writes.end())for(auto it=found->second.rbegin();it!=found->second.rend();++it)
            if(it->order<order)return *it;
        // Diagnostic: the identity asked for, and the identities the graph has written so far, so a missing write and a
        // mismatched identity read differently.
        std::string known;
        for(const auto& [key,list]:writes)
            known+=" ["+std::to_string(std::get<0>(key))+"/"+std::to_string(std::get<1>(key))+"/"+std::to_string(std::get<2>(key))+" n="+
                std::to_string(list.size())+" first="+std::to_string(list.front().order)+"]";
        throw Error(ErrorCode::invalid_input,("CPU postfx graph target has no native producer surface="+std::to_string(t.surface)+
            " color="+std::to_string(t.color)+" depth="+std::to_string(t.depth)+" order="+std::to_string(order)+" known:"+known+
            " while "+where).c_str());
    };
    const auto aliases=[&](const Write& base,uint64_t end) {
        std::vector<PostfxTargetCopy> copies;
        for(const auto& write:physical_writes)if(write.order>base.horizon && write.order<end) {
            auto regions=map_postfx_color_alias(write.key,write.target,write.width,write.height,
                write.written,base.target,base.width,base.height);
            if(regions.empty())continue;
            if(!write.sample_invariant)
                throw Error(ErrorCode::unsupported,"CPU postfx alias producer is not sample invariant");
            if(copies.size()+regions.size()>4096)throw Error(ErrorCode::backpressure,"CPU postfx alias graph budget");
            copies.insert(copies.end(),regions.begin(),regions.end());
        }
        return copies;
    };
    // An op's output is read from its raster state at the draw, and the title can leave that state on another target (a 260x146
    // level still reads the scene's surface). The resolve that copies an output is ordered right after its op and has the op's size,
    // so it names the output.
    std::map<uint64_t,DrawPacket::AttachmentTarget> output_of;
    for(const auto& p:packets) {
        if(!p.postfx_graph)continue;
        for(size_t i=0;i<p.textures.size();++i) {
            const auto& r=p.postfx_graph->sources[i];
            if(!r)continue;
            for(const auto& q:packets) {
                if(!q.postfx_graph || q.draw_id+1!=r->order || q.width!=p.textures[i].width || q.height!=p.textures[i].height ||
                   q.postfx_graph->target.surface==r->target.surface)continue;
                output_of[q.draw_id]=r->target;
            }
        }
    }
    uint64_t previous=scene.draw_id+2;bool exposure=false;
    std::vector<TitlePostfxNode> nodes;
    for(const auto& p:packets) {
        validate_packet(p);
        where="draw="+std::to_string(p.draw_id)+" out="+(p.postfx_graph?identity_text(p.postfx_graph->target,0):std::string("none"));
        if(p.postfx_graph) for(size_t i=0;i<2;++i)
            where+=" src"+std::to_string(i)+"="+(p.postfx_graph->sources[i]?identity_text(p.postfx_graph->sources[i]->target,p.postfx_graph->sources[i]->order):std::string("none"));
        if(p.frame_id!=scene.frame_id || p.draw_id<=previous || !p.postfx_graph ||
           p.depth_test || p.depth_write || p.alpha_test || p.color_write_mask!=15)
            throw Error(ErrorCode::invalid_input,"CPU postfx graph packet identity/raster");
        const auto written=written_rectangle(p);
        const bool full=written==std::array<uint32_t,4>{0,0,p.width,p.height};
        const DrawPacket::AttachmentTarget output=output_of.count(p.draw_id)?output_of.at(p.draw_id):p.postfx_graph->target;
        previous=p.draw_id;TitlePostfxNode node;
        if(p.exposure_history && exposure)throw Error(ErrorCode::invalid_input,"CPU postfx graph repeated exposure");
        exposure|=p.exposure_history.has_value();
        for(size_t i=0;i<p.textures.size();++i) {
            if(p.exposure_history && i==1) {
                if(p.postfx_graph->sources[i])throw Error(ErrorCode::invalid_input,"Exposure history is not a current-frame resolve");
                continue;
            }
            const auto& resolve=p.postfx_graph->sources[i];
            if(!resolve)throw Error(ErrorCode::invalid_input,"CPU postfx graph sampler has no resolve");
            const auto& producer=before(resolve->target,resolve->order);
            const auto key=(*p.postfx_source_draws)[i];
            if(key || producer.order!=scene.draw_id) {
                // A postfx output, read by the resolve ordered right after its op.
                const uint64_t source=key?key:producer.order;
                if(source!=producer.order || source+1!=resolve->order || producer.key!=source ||
                   p.textures[i].format!=TexturePacket::Format::rgba8)
                    throw Error(ErrorCode::invalid_input,"CPU postfx graph resolve producer differs");
                node.sources[i]=source;
            } else {
                if(producer.order!=scene.draw_id || resolve->target.surface!=scene.attachment_target->surface ||
                   (p.textures[i].format!=TexturePacket::Format::rgba8 && p.textures[i].format!=TexturePacket::Format::r32_float))
                    throw Error(ErrorCode::invalid_input,"CPU postfx graph external resolve is not the scene snapshot");
                node.sources[i]=scene.draw_id+(p.textures[i].format==TexturePacket::Format::r32_float?2:1);
            }
            if(p.textures[i].width!=producer.width || p.textures[i].height!=producer.height)
                throw Error(ErrorCode::invalid_input,"CPU postfx graph sampler shape differs from producer");
            if(p.textures[i].format==TexturePacket::Format::rgba8 &&
               !aliases(producer,resolve->order).empty())
                throw Error(ErrorCode::unsupported,"CPU postfx resolve needs an alias-composed snapshot");
        }
        if(p.blend || !full) {
            const auto& prior=before(output,p.draw_id);
            if(prior.width!=p.width || prior.height!=p.height || p.exposure_history)
                throw Error(ErrorCode::invalid_input,"CPU postfx graph target load shape/state");
            node.target_load=prior.key;
            node.target_overlays=aliases(prior,p.draw_id);
            continuous(prior.horizon,p.draw_id);
        }
        // Exposure does not depend on interpolated UV or sample ID and writes
        // both guest samples equally. Other resolved producers need their own
        // sample-equivalence proof before they may cross physical target views.
        // A single-sample producer has one sample to copy, so its output is sample invariant by construction. The multi-sample
        // producer (the scene) keeps the proof.
        const bool invariant=(p.pixel_shader.source_hash==0xB483156AEF85FDEAull && !p.blend && full &&
            p.pixel_constants.size()==2 && p.textures.size()==2) || p.samples==1;
        Write write{p.draw_id,p.draw_id,p.draw_id,p.width,p.height,output,written,invariant};
        writes[target(write.target)].push_back(write);physical_writes.push_back(write);
        nodes.push_back(node);
    }
    const auto& final=packets.back();
    if(final.postfx_graph->target.surface!=scene.attachment_target->surface || final.width!=scene.width || final.height!=scene.height)
        throw Error(ErrorCode::invalid_input,"CPU postfx graph does not end on the scene presentation target");
    return nodes;
}
}
