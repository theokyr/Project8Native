#include "native_renderer/title_postfx_graph.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* name){++cases;failed+=!ok;if(!ok)std::cerr<<name<<'\n';};
    const auto reject=[&](auto action,const char* name){bool caught=false;try{action();}catch(const Error&){caught=true;}check(caught,name);};
    DrawPacket scene;scene.frame_id=7;scene.draw_id=10;scene.width=scene.height=4;
    scene.attachment_target=DrawPacket::AttachmentTarget{0x10810004,0,8};
    // The graph keys targets by surface (6bb560db), so scratch is a distinct physical target by its own surface word.
    const DrawPacket::AttachmentTarget scratch{0x10810008,12,8};
    const auto packet=[&](uint64_t order,uint64_t source,uint64_t resolve,DrawPacket::AttachmentTarget source_target,
                          DrawPacket::AttachmentTarget output,bool blend=false) {
        DrawPacket p;p.abi=DrawPacket::Abi::postfx_downsample_v1;p.frame_id=7;p.draw_id=order;p.resource_generation=1;
        p.width=p.height=4;p.stride=24;p.viewport={0,0,4,4,0,1};p.scissor={0,0,4,4};p.initial_clear=DrawPacket::AttachmentClear{};
        p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
        constexpr float quad[]={-1,-1,1,1,0,0, 1,-1,1,1,1,0, -1,1,1,1,0,1, 1,1,1,1,1,1};
        p.vertices.resize(sizeof(quad));std::memcpy(p.vertices.data(),quad,sizeof(quad));
        p.vertex_shader.source_hash=0x11215C54F02E6FF6ull;
        p.indices={0,1,2,2,1,3};TexturePacket t;t.width=t.height=4;t.row_bytes=16;t.rgba.resize(64);p.textures.push_back(t);
        p.postfx_source_draws=std::array<uint64_t,2>{source,0};p.postfx_graph=DrawPacket::PostfxGraph{output,{DrawPacket::PostfxResolve{source_target,resolve,0x100040u},{}}};
        p.blend=blend;return p;
    };
    std::vector<DrawPacket> p;
    p.push_back(packet(14,0,13,*scene.attachment_target,scratch));
    p.push_back(packet(16,14,15,scratch,*scene.attachment_target,true));
    // The old scene resolve remains the sampled producer after blending over
    // the scene target. Native target loading must preserve that old version.
    p.push_back(packet(17,0,13,*scene.attachment_target,scratch));
    p.push_back(packet(19,17,18,scratch,*scene.attachment_target,true));
    auto nodes=compile_title_postfx_graph(p,scene);
    check(nodes.size()==4 && nodes[0].sources[0]==11 && !nodes[0].target_load,"CPU scene resolve chooses retained snapshot");
    check(nodes[1].sources[0]==14 && nodes[1].target_load==11,"first blend loads scene producer");
    check(nodes[2].sources[0]==11 && !nodes[2].target_load,"early scene resolve survives later target writes");
    check(nodes[3].sources[0]==17 && nodes[3].target_load==16,"later blend loads newest target version");
    auto extended=p;extended[1].draw_id=18;extended[2].draw_id=19;extended[3].draw_id=21;
    (*extended[3].postfx_source_draws)[0]=19;extended[3].postfx_graph->sources[0]->order=20;
    extended.insert(extended.begin()+1,packet(16,14,15,scratch,scratch));
    (*extended[2].postfx_source_draws)[0]=16;extended[2].postfx_graph->sources[0]->order=17;
    check(compile_title_postfx_graph(extended,scene).size()==5,"extra CPU producer needs no positional graph slot");
    auto partial=p;partial[2].scissor={1,1,3,3};
    check(compile_title_postfx_graph(partial,scene)[2].target_load==14,
        "partial unblended write preserves a complete existing target");
    for(unsigned mutation=0;mutation<9;++mutation) {
        auto bad=p;
        switch(mutation) {
        case 0:bad[1].postfx_graph.reset();break;
        case 1:(*bad[1].postfx_source_draws)[0]=12;break;
        case 2:bad[1].postfx_graph->sources[0]->order=14;break;
        case 3:bad[2].postfx_graph->sources[0]->order=22;break;
        case 4:bad[0].postfx_graph->sources[0]->target.color=99;break;
        case 5:bad[1].postfx_graph->target.surface=0x10810020;break; // A surface nothing produced: the blend has no prior target.
        case 6:bad.back().postfx_graph->target=scratch;break;
        case 7:bad[0].textures[0].width=2;bad[0].textures[0].row_bytes=8;bad[0].textures[0].rgba.resize(32);break;
        case 8:bad[1].draw_id=14;break;
        }
        bool caught=false;try{compile_title_postfx_graph(bad,scene);}catch(const Error&){caught=true;}
        check(caught,"malformed dependency/target rejected");if(!caught)std::cerr<<"  malformed mutation "<<mutation<<" accepted\n";
    }
    {
        // A colour word is not target identity (6bb560db): the same surface with another colour word is the same target.
        auto recolored=p;recolored[1].postfx_graph->target.color=99;
        check(compile_title_postfx_graph(recolored,scene)[1].target_load==11,"a colour word alone is not target identity");
    }
    const DrawPacket::AttachmentTarget pitch80{0x00010050,0,8},pitch160{0x000100a0,0,8},pitch1040{0x00010410,0,8};
    const auto mapped=map_postfx_color_alias(42,pitch80,80,16,{3,7,5,10},pitch1040,1040,16);
    check(mapped==std::vector<PostfxTargetCopy>{{42,{3,7,5,8},{3,7}},{42,{3,8,5,10},{83,0}}},"different pitches preserve physical tile and local pixels");
    check(map_postfx_color_alias(42,pitch1040,1040,16,{83,1,84,2},pitch80,80,32)==
        std::vector<PostfxTargetCopy>{{42,{83,1,84,2},{3,9}}},"reverse physical tile mapping");
    check(map_postfx_color_alias(42,pitch160,160,16,{78,7,82,10},pitch1040,1040,16)==
        std::vector<PostfxTargetCopy>{{42,{78,7,80,8},{78,7}},{42,{80,7,82,8},{80,7}},
            {42,{78,8,80,10},{238,0}},{42,{80,8,82,10},{240,0}}},"both tile boundaries split copies without padding");
    auto distant=pitch1040;distant.color=1000;
    check(map_postfx_color_alias(42,pitch80,80,16,{3,7,5,10},distant,1040,16).empty(),"disjoint physical ranges do not copy");
    check(map_postfx_color_alias(42,pitch80,80,16,{3,7,5,10},pitch1040,84,1)==
        std::vector<PostfxTargetCopy>{{42,{3,8,4,9},{83,0}}},"copies clip to actual destination dimensions");
    auto offset_source=pitch80;offset_source.color=8;
    auto offset_destination=pitch1040;offset_destination.color=7;
    check(map_postfx_color_alias(42,offset_source,80,16,{3,0,5,2},offset_destination,1040,16)==
        std::vector<PostfxTargetCopy>{{42,{3,0,5,2},{83,0}}},"overlapping different nonzero physical bases");
    // 1X tiles are 80 by 16 (msaa field 0). A 1X pair maps tile for tile, and row 1 starts at tile pitch_tiles.
    const DrawPacket::AttachmentTarget line80{0x00000050,0,8},line1040{0x00000410,0,8},shifted2x{0x00010410,8,8};
    check(map_postfx_color_alias(42,line80,80,16,{3,7,5,10},line1040,1040,16)==
        std::vector<PostfxTargetCopy>{{42,{3,7,5,10},{3,7}}},"1X pair maps tile for tile with 16-row tiles");
    check(map_postfx_color_alias(42,line80,80,32,{3,16,5,18},line1040,1040,32)==
        std::vector<PostfxTargetCopy>{{42,{3,16,5,18},{83,0}}},"1X row 1 starts at tile pitch_tiles");
    check(map_postfx_color_alias(42,line80,80,16,{3,7,5,10},shifted2x,1040,16).empty(),
        "a 1X source sharing no tile with a 2X target does not alias");
    reject([&]{map_postfx_color_alias(42,line80,80,16,{3,7,5,10},pitch1040,1040,16);},
        "a 1X source sharing a tile with a 2X target is refused");
    // A source wider than its pitch keeps linear tiles: column 1 of an 80-pixel pitch is tile 1, which is real EDRAM. A wrapping
    // source with no shared tile does not alias, and a wrapping destination refuses only where a copy would land in it.
    const DrawPacket::AttachmentTarget wrap80{0x00010050,0,8};
    check(map_postfx_color_alias(42,wrap80,260,146,{80,0,82,1},pitch1040,1040,16)==
        std::vector<PostfxTargetCopy>{{42,{80,0,82,1},{80,0}}},"a wrapping source maps its linear tiles");
    check(map_postfx_color_alias(42,wrap80,260,146,{3,0,5,1},distant,1040,16).empty(),
        "a wrapping source with no shared tile does not alias");
    reject([&]{map_postfx_color_alias(42,pitch80,80,16,{0,0,8,8},wrap80,160,16);},
        "a wrapping destination with a shared tile is refused");
    for(unsigned mutation=0;mutation<7;++mutation) {
        auto source=pitch80;auto rect=std::array<uint32_t,4>{3,7,5,10};
        switch(mutation) {
        case 0:source.color|=1u<<16;break;
        case 1:source.surface&=~0x30000u;break;
        case 2:source.surface=0x10000;break;
        case 3:source.color=2047;break;
        case 4:rect[2]=81;break;
        case 5:rect[2]=rect[0];break;
        case 6:source.surface=0x10000u|8193u;break;
        }
        reject([&]{map_postfx_color_alias(42,source,80,16,rect,pitch1040,1040,16);},"unsupported layout/rectangle rejected");
    }
    auto exposure=packet(14,0,13,*scene.attachment_target,pitch80);
    exposure.width=exposure.height=1;exposure.viewport={0,0,1,1,0,1};exposure.scissor={0,0,1,1};
    exposure.pixel_shader.source_hash=0xB483156AEF85FDEAull;exposure.pixel_constants.resize(2);
    exposure.textures.push_back(exposure.textures[0]);exposure.postfx_graph->sources[1]=exposure.postfx_graph->sources[0];
    auto cutoff=packet(16,14,15,pitch80,*scene.attachment_target,true);
    cutoff.textures[0].width=cutoff.textures[0].height=1;cutoff.textures[0].row_bytes=4;cutoff.textures[0].rgba.resize(4);
    std::vector<DrawPacket> aliased{exposure,cutoff};
    const auto alias_nodes=compile_title_postfx_graph(aliased,scene);
    check(alias_nodes[1].target_load==11 && alias_nodes[1].target_overlays==
        std::vector<PostfxTargetCopy>{{14,{0,0,1,1},{0,0}}},"exposure overlays later mutable scene load");
    auto preserved=aliased;preserved.push_back(p[2]);preserved.push_back(p[3]);
    const auto preserved_nodes=compile_title_postfx_graph(preserved,scene);
    check(preserved_nodes[2].sources[0]==11 && preserved_nodes[3].target_load==16 &&
        preserved_nodes[3].target_overlays.empty(),"early sampled scene stays immutable and new full target supersedes old overlap");
    auto second=exposure;second.draw_id=16;second.postfx_graph->target.surface=0x00810050;
    for(size_t i=0;i<2;++i) {
        second.textures[i]=cutoff.textures[0];(*second.postfx_source_draws)[i]=14;
        second.postfx_graph->sources[i]=DrawPacket::PostfxResolve{pitch80,15,0x100040u};
    }
    auto last=cutoff;last.draw_id=18;(*last.postfx_source_draws)[0]=16;
    last.postfx_graph->sources[0]=DrawPacket::PostfxResolve{second.postfx_graph->target,17,0x100040u};
    const auto ordered=compile_title_postfx_graph(std::vector<DrawPacket>{exposure,second,last},scene);
    check(ordered.back().target_overlays==std::vector<PostfxTargetCopy>{
        {14,{0,0,1,1},{0,0}},{16,{0,0,1,1},{0,0}}},"alias overlays retain newest-write order");
    for(unsigned mutation=0;mutation<11;++mutation) {
        auto bad=aliased;
        switch(mutation) {
        case 0:bad[1].draw_id=17;break; // Unrepresented operation16 may be a clear.
        case 1:bad[1].postfx_graph->sources[0]->control.reset();break;
        case 2:bad[1].postfx_graph->sources[0]->control=0x100140;break;
        case 3:bad[0].pixel_shader.source_hash=0xFE4C9B95A407AD0Aull;bad[0].samples=2;break; // Multi-sample, not the exposure proof.
        case 4:bad[0].postfx_graph->target.color|=1u<<16;bad[1].postfx_graph->sources[0]->target=bad[0].postfx_graph->target;break;
        case 5:bad[0].viewport[2]=2;break;
        case 6:bad[0].scissor[2]=0;break;
        case 7:bad[0].postfx_graph->sources[1]->control=4;break; // Same operation, conflicting facts.
        case 8:bad[1].postfx_graph->sources[0]=DrawPacket::PostfxResolve{*scene.attachment_target,15,0x100040u};
            (*bad[1].postfx_source_draws)[0]=0;bad[1].textures[0]=exposure.textures[0];break;
        case 9:bad[0].blend=true;break; // Partial/new target has no complete native backing.
        case 10:bad[1].postfx_graph->sources[0]->control=4;break; // Unique RGBA source cannot use depth resolve control.
        }
        bool caught=false;try{compile_title_postfx_graph(bad,scene);}catch(const Error&){caught=true;}
        check(caught,"alias provenance/state rejection");if(!caught)std::cerr<<"  alias mutation "<<mutation<<" accepted\n";
    }
    std::cout<<"CPU postfx graph cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
