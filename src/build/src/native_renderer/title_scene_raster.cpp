#include "title_scene_raster.h"
#include "renderer.h"
#include <bit>

namespace thps::native_renderer {
TitleRasterState prepare_title_scene_raster(uint32_t device,uint32_t base_vertex,
    const TitleRasterState& previous,ReadUiBytes read,void* context) try {
    if(!device || uint64_t(device)+12424>uint64_t(UINT32_MAX)+1 || !read)
        throw Error(ErrorCode::invalid_input,"Scene raster device or reader");
    const auto word=[&](uint32_t offset) {
        uint8_t b[4];
        if(!read(context,device+offset,b,4))throw Error(ErrorCode::invalid_input,"Scene raster metadata read");
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    const auto wide=[&](uint32_t offset){return uint64_t(word(offset))<<32|word(offset+4);};
    auto next=previous;
    uint64_t dirty=wide(16);
    uint32_t mode=0;bool mode_changed=false;
    if(dirty&(uint64_t(15)<<49)) {
        // 823C28D8's bin-selected mode writes require their own state model.
        if(word(10808)&0x40000000u)
            throw Error(ErrorCode::unsupported,"Scene raster bin-selected shader mode");
        const bool pixel=word(12416)!=0;
        if(!pixel || (dirty&(uint64_t(1)<<52))) {
            const auto cached=word(10452);mode=(cached&~7u)|(pixel?4u:5u);
            if(mode!=cached) {
                mode_changed=true;
                // A mode transition requests VS defaults and RB_MODECONTROL.
                dirty|=(uint64_t(1)<<51)|8;
            }
        }
    }
    // Same pending register runs as 823B4710. Shader-derived program controls
    // and HIZ are outside this consumed raster set. No CPU cache is rewritten.
    next.emit(0x2200,(dirty&0xfff)<<52,device+10420,read,context);
    if(mode_changed)next.set(TitleRasterState::mode_control,mode);
    const auto context_dirty=wide(24),other_dirty=wide(32);
    next.emit(0x2100,std::rotl(context_dirty,41)&0xfffff80000000000ull,device+10316,read,context);
    next.emit(0x2000,std::rotl(context_dirty,25)&0xffff000000000000ull,device+10240,read,context);
    next.emit(0x2300,std::rotl(other_dirty,26)&0xfffffffffc000000ull,device+10552,read,context);
    // The indexed body emits this after flushing, on every draw iteration.
    next.set(TitleRasterState::index_offset,base_vertex);
    return next;
} catch(const Error&) {throw;}
catch(...) {throw Error(ErrorCode::invalid_input,"Scene raster reader threw");}
}
