#pragma once
#include "title_operation_stream.h"
#include "title_raster_state.h"
#include <array>
#include <optional>

namespace thps::native_renderer {
// A synchronous snapshot at 823B52A0 return site 823BCE94, after the owner
// computes/emits copy state and before it constructs the resolve rectangle.
// These are CPU device fields, not words parsed from a GPU command buffer.
// Written ranges and completion still belong to the independent GPU oracle.
struct TitleResolveInputs {
    TitleOperationIdentity operation;
    std::array<int32_t,4> bounds{};
    enum Field {surface,depth,color,control,destination,destination_info,pitch,
        function,reference,mask,depth_clear,window,scissor_tl,scissor_br,raster,vte,count};
    static constexpr std::array<uint32_t,count> registers={
        0x2000,0x2002,0x2001,0x2318,0x2319,0x231b,0x231a,
        0x2320,0x2321,0x2322,0x231d,0x2080,0x2081,0x2082,0x2205,0x2206};
    static constexpr uint32_t color1_register=0x2003;
    std::array<uint32_t,count> words{};
    std::optional<uint32_t> color1_info;
};
inline TitleResolveInputs copy_title_resolve_inputs(uint32_t device,uint32_t destination_kind,
    uint32_t source_select,std::array<int32_t,4> bounds,const TitleRasterState& raster,
    ReadUiBytes read,void* context,bool include_color1=false) {
    if(!device || device>UINT32_MAX-10691 || !read ||
       (source_select!=0 && source_select!=4 && !(source_select==1 && include_color1)) ||
       bounds[0]<0 || bounds[1]<0 || bounds[2]<=bounds[0] || bounds[3]<=bounds[1] ||
       bounds[2]>16384 || bounds[3]>16384)
        throw Error(ErrorCode::unsupported,
            "CPU resolve source/rectangle bounds kind="+std::to_string(destination_kind)+
            " source="+std::to_string(source_select)+
            " rect="+std::to_string(bounds[0])+","+std::to_string(bounds[1])+","+
            std::to_string(bounds[2])+","+std::to_string(bounds[3]));
    TitleResolveInputs out;out.bounds=bounds;
    constexpr std::array<uint32_t,11> offsets={10240,10248,10244,10648,10652,10660,10656,
        10680,10684,10688,10668};
    for(size_t i=0;i<offsets.size();++i) {
        std::array<uint8_t,4> bytes{};
        if(!read(context,device+offsets[i],bytes.data(),bytes.size()))
            throw Error(ErrorCode::invalid_input,"CPU resolve device field unavailable");
        out.words[i]=uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
    }
    if(include_color1) {
        std::array<uint8_t,4> bytes{};
        if(!read(context,device+10252,bytes.data(),bytes.size()))
            throw Error(ErrorCode::invalid_input,"CPU resolve color1 info unavailable");
        out.color1_info=uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
    }
    if((out.words[TitleResolveInputs::control]&7)!=source_select)
        throw Error(ErrorCode::invalid_input,"CPU resolve source selection changed");
    // 823BCE24 temporarily removes color format 1 for a kind-3 destination.
    // Source1 requires the extra CPU color1 snapshot and version-2 GPU oracle;
    // other MRT slots remain outside the qualified domain.
    if(destination_kind==3 && source_select==0 && (out.words[TitleResolveInputs::color]&0xf0000)==0x10000)
        out.words[TitleResolveInputs::color]&=~0xf0000u;
    out.words[TitleResolveInputs::window]=raster.get(TitleRasterState::window_offset);
    out.words[TitleResolveInputs::scissor_tl]=raster.get(TitleRasterState::scissor_tl);
    out.words[TitleResolveInputs::scissor_br]=raster.get(TitleRasterState::scissor_br);
    // Temporary direct writes in 823BC3D8, deliberately not the restored
    // device values: no viewport transform and screen-space rasterization.
    out.words[TitleResolveInputs::raster]=0x10000;
    out.words[TitleResolveInputs::vte]=0x300;
    return out;
}
inline void verify_title_resolve_inputs(const TitleResolveInputs& cpu,
    std::span<const uint32_t> registers,std::span<const uint32_t> words) {
    if(registers.size()!=TitleResolveInputs::count || words.size()!=registers.size())
        throw Error(ErrorCode::invalid_input,"CPU resolve oracle field count");
    for(size_t i=0;i<words.size();++i)if(registers[i]!=TitleResolveInputs::registers[i] || words[i]!=cpu.words[i])
        throw Error(ErrorCode::invalid_input,("CPU resolve field differs from oracle index="+std::to_string(i)+
            " cpu="+std::to_string(cpu.words[i])+" gpu="+std::to_string(words[i])).c_str());
}
inline void verify_title_resolve_color1_info(const TitleResolveInputs& cpu,
    std::optional<uint32_t> gpu) {
    if(cpu.color1_info!=gpu)
        throw Error(ErrorCode::invalid_input,"CPU resolve color1 differs from oracle");
}
}
