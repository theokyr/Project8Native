#include "title_raster_state.h"
#include "renderer.h"
#include <bit>
#include <cmath>
#include <cstdio>
namespace thps::native_renderer {
namespace {
constexpr std::array<uint32_t,TitleRasterState::count> destinations={
    0x2000,0x2001,0x2002,0x2080,0x2081,0x2082,
    0x2104,0x210e,0x210f,0x2110,0x2111,0x2112,0x2113,0x2114,
    0x2200,0x2201,0x2202,0x2204,0x2205,0x2206,0x2302,
    0x2208,0x2209,0x220a,0x220b,0x2003,0x2004,0x2005,
    0x2102,0x2101,0x2100,0x210d,0x200e,0x200f,0x2103,
    0x2380,0x2381,0x2382,0x2383};
}
void TitleRasterState::emit(uint32_t first,uint64_t dirty,uint32_t source,ReadUiBytes read,void* context) {
    if(!dirty) return;
    // Bit b (MSB first) is register first+b; the highest set bit is the last register named.
    if(uint64_t(first)+uint64_t(63-std::countr_zero(dirty))>UINT32_MAX) throw Error(ErrorCode::invalid_input,"Raster destination overflow");
    // Each field has one destination, so the fields the mask names are found by testing each field's bit (39 tests), not by scanning every
    // field for each of 64 bits (`emit` was ~0.44 ms of a heavy frame's walk, walk-investigation-3 #2). The words are read first and
    // written after, so a failed read leaves the state as it was.
    std::array<uint32_t,count> values;
    std::bitset<count> hit;
    for(size_t field=0;field<destinations.size();++field) {
        const uint32_t destination=destinations[field];
        if(destination<first || destination-first>=64 || !(dirty&(uint64_t(1)<<(63-(destination-first))))) continue;
        const uint64_t address=uint64_t(source)+uint64_t(destination-first)*4;
        if(!read || address+4>uint64_t(UINT32_MAX)+1)
            throw Error(ErrorCode::invalid_input,"Raster source bounds");
        uint8_t bytes[4];
        bool copied=false;
        try {copied=read(context,uint32_t(address),bytes,4);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Raster source reader threw");}
        if(!copied) throw Error(ErrorCode::invalid_input,"Raster source read");
        values[field]=uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
        hit.set(field);
    }
    for(size_t field=0;field<count;++field)
        if(hit.test(field)) words_[field]=values[field];
    known_|=hit;
}
void TitleRasterState::window(std::array<uint32_t,4> bounds,bool direct) {
    for(auto field:{window_offset,scissor_tl,scissor_br}) known_.set(field,direct);
    if(!direct) return;
    words_[window_offset]=0;
    words_[scissor_tl]=(bounds[0]&0x3fff)|((bounds[1]&0x3fff)<<16);
    words_[scissor_br]=(bounds[2]&0x3fff)|((bounds[3]&0x3fff)<<16);
}
uint32_t TitleRasterState::get(Field field) const {
    if(size_t(field)>=count || !known_.test(field)) throw Error(ErrorCode::unsupported,("Unknown title raster field="+std::to_string(field)).c_str());
    return words_[field];
}
void TitleRasterState::set(Field field,uint32_t value) {
    if(size_t(field)>=count)throw Error(ErrorCode::invalid_input,"Raster field outside range");
    words_[field]=value;known_.set(field);
}
void TitleRasterState::reset() {*this={};}
void bind_title_raster(DrawPacket& packet,const TitleRasterState& state) {
    using S=TitleRasterState;
    auto get=[&](S::Field f){return state.get(f);};
    auto require=[](bool value){if(!value) throw Error(ErrorCode::unsupported,"Live raster state outside qualified UI domain");};
    // Demand every consumed field before modifying the packet.
    for(unsigned i=0;i<S::ui_count;++i) state.get(S::Field(i));
    // Named one term at a time. A single conjunction says only that the state is
    // outside the domain; it cannot say which register left it, and five of them
    // are compared here. Each disjunct prints the field, what was read and what
    // the domain said, so the next question - which register, and what its legal
    // set actually is - is answered by the log rather than by another run.
    {
        struct Term {S::Field field;uint32_t expected;uint32_t mask;const char* name;};
        static constexpr Term terms[]={{S::vte_control,0x43fu,~0u,"vte_control"},
            {S::clip_control,0x80000u,~0u,"clip_control"},
            {S::raster_control,0x218000u,~7u,"raster_control"},
            {S::vertex_control,4u,~0u,"vertex_control"},
            {S::window_offset,0u,~0u,"window_offset"}};
        const auto hex=[](uint32_t word) {
            char text[11];std::snprintf(text,sizeof text,"0x%08x",word);return std::string(text);};
        for(const auto& term:terms) {
            // The mask column carries the one derived term. `raster_control` is
            // PA_SU_SC_MODE_CNTL, and its low three bits are the cull front/back and face
            // registers. The scene adapters already qualify it that way - `raster_control &
            // ~7u == 0x218000`, with the reason written beside one of them: face culling and
            // winding cannot restore geometry the clip planes removed, but they are not part
            // of the raster convention being matched either. This path was the only one
            // demanding bit-exact equality, and factory's UI draws read 0x00218002 - accepted
            // by every other adapter and refused here 1702 times, which is why the run reports
            // ui=0. Masking is not a widening: a value whose remaining bits differ is still
            // outside the domain, and every other term is compared whole.
            const uint32_t actual=get(term.field)&term.mask;
            if(actual!=term.expected)
                throw Error(ErrorCode::unsupported,("Live raster state outside qualified UI domain field="+
                    std::string(term.name)+" read="+hex(actual)+" domain="+hex(term.expected)+
                    " others=vte:"+hex(get(S::vte_control))+" clip:"+hex(get(S::clip_control))+
                    " raster:"+hex(get(S::raster_control))+" vertex:"+hex(get(S::vertex_control))+
                    " window:"+hex(get(S::window_offset))).c_str());
        }
    }
    auto value=[&](S::Field f){const float v=std::bit_cast<float>(get(f));require(std::isfinite(v));return v;};
    const float width=value(S::xscale)*2,height=-value(S::yscale)*2;
    require(width>0 && width<=4096 && height>0 && height<=4096 &&
            std::floor(width)==width && std::floor(height)==height &&
            value(S::xoffset)==width/2 && value(S::yoffset)==height/2 &&
            value(S::zscale)==1 && value(S::zoffset)==0);
    require((get(S::surface)&0x3fff)==uint32_t(width) && (get(S::surface)>>16&3)==1 &&
            !(get(S::color_target)&0xffff0000) && !(get(S::depth_target)&0xffff0000));
    const auto depth=get(S::depth_control),color=get(S::color_control),blend=get(S::blend_control);
    require(!(depth&1) && !(color&16) && get(S::color_mask)<=15);
    auto compare=[&](uint32_t raw) {
        switch(raw) {case 7:return DrawPacket::Compare::always;case 1:return DrawPacket::Compare::less;
        case 3:return DrawPacket::Compare::less_equal;case 4:return DrawPacket::Compare::greater;}
        throw Error(ErrorCode::unsupported,"Live UI comparison unsupported");
    };
    auto factor=[](uint32_t raw) {
        switch(raw) {case 0:return 0u;case 1:return 1u;case 4:return 2u;case 5:return 3u;case 6:return 4u;
        case 7:return 5u;case 8:return 6u;case 9:return 7u;case 10:return 8u;case 11:return 9u;case 16:return 10u;}
        throw Error(ErrorCode::unsupported,"Live UI blend factor unsupported");
    };
    auto operation=[](uint32_t raw) {
        switch(raw) {case 0:return 0u;case 1:return 1u;case 4:return 2u;case 2:return 3u;case 3:return 4u;}
        throw Error(ErrorCode::unsupported,"Live UI blend operation unsupported");
    };
    auto next=packet;
    next.width=uint32_t(width);next.height=uint32_t(height);next.samples=2;
    next.viewport={0,0,width,height,0,1};next.ndc_scale={1,-1,1,0};next.ndc_offset={1/width,1/height,0,0};
    const auto tl=get(S::scissor_tl),br=get(S::scissor_br);
    next.scissor={int32_t(tl&0x3fff),int32_t(tl>>16&0x3fff),int32_t(br&0x3fff),int32_t(br>>16&0x3fff)};
    require(next.scissor[2]>=next.scissor[0] && next.scissor[3]>=next.scissor[1] &&
            next.scissor[2]<=width && next.scissor[3]<=height);
    next.depth_test=depth&2;next.depth_write=depth&4;next.depth_compare=compare(depth>>4&7);
    next.alpha_test=color&8;next.alpha_compare=compare(color&7);next.alpha_reference=value(S::alpha_reference);
    require(next.alpha_reference>=0 && next.alpha_reference<=1 && (!next.alpha_test || next.alpha_compare==DrawPacket::Compare::greater));
    next.blend=true;next.color_write_mask=get(S::color_mask);
    next.color_blend={DrawPacket::BlendFactor(factor(blend&31)),DrawPacket::BlendFactor(factor(blend>>8&31)),DrawPacket::BlendOperation(operation(blend>>5&7))};
    next.alpha_blend={DrawPacket::BlendFactor(factor(blend>>16&31)),DrawPacket::BlendFactor(factor(blend>>24&31)),DrawPacket::BlendOperation(operation(blend>>21&7))};
    packet=std::move(next);
}
}
