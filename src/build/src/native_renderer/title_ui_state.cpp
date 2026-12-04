#include "title_ui_state.h"
#include "renderer.h"
#include <bit>

namespace thps::native_renderer {
TitleUiState prepare_title_ui_state(uint32_t device,uint32_t stride,
    const TitleShaderConstants& previous_constants,const TitleRasterState& previous_raster,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context) {
    if(!device || uint64_t(device)+12424>uint64_t(UINT32_MAX)+1 ||
       (stride!=28 && stride!=36) || !virtual_read || !physical_read)
        throw Error(ErrorCode::invalid_input,"Pre-submit UI device, stride or reader");
    const auto read=[&](uint64_t address,void* out,size_t size) {
        if(address>UINT32_MAX || size>uint64_t(UINT32_MAX)+1-address)
            throw Error(ErrorCode::invalid_input,"Pre-submit UI state address overflow");
        bool copied=false;
        try {copied=virtual_read(context,uint32_t(address),out,size);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Pre-submit UI state reader threw");}
        if(!copied)throw Error(ErrorCode::invalid_input,"Pre-submit UI state read failed");
    };
    const auto word=[&](uint64_t address) {
        uint8_t b[4];read(address,b,4);return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    const auto wide=[&](uint64_t address) {return uint64_t(word(address))<<32|word(address+4);};
    const auto byte=[&](uint64_t address) {uint8_t b;read(address,&b,1);return b;};
    TitleUiState next{previous_constants,previous_raster,word(uint64_t(device)+12420),word(uint64_t(device)+12416)};
    if(!next.vertex_shader || !next.pixel_shader)
        throw Error(ErrorCode::unsupported,"Pre-submit UI requires both selected shaders");
    // Owner 823B3DF8 consumes dirty CPU constants before shader defaults.
    next.constants.load_dirty_bank(false,wide(device),device+1792,virtual_read,context);
    next.constants.load_dirty_bank(true,wide(uint64_t(device)+8),device+5888,virtual_read,context);
    uint64_t shader_dirty=wide(uint64_t(device)+16);
    if(byte(uint64_t(device)+11552)!=stride/4)shader_dirty|=uint64_t(1)<<51;
    if(shader_dirty&(uint64_t(15)<<49)) {
        const uint64_t vs=next.vertex_shader,ps=next.pixel_shader;
        const uint64_t vertex_metadata=vs+872+word(vs+896);
        const uint64_t pixel_metadata=ps+40+word(ps+64);
        if((byte(uint64_t(device)+10810)&0x80) ||
           ((word(vertex_metadata+20)^word(pixel_metadata+20))&0x7ffff))
            throw Error(ErrorCode::unsupported,"Pre-submit UI shader variant is not the compatible route");
        const auto defaults=[&](uint64_t metadata,uint32_t source) {
            const auto relative=word(metadata+20);
            if(!relative)return;
            const uint64_t block=metadata+relative;
            const auto size=word(block+24);
            if(size>65536)throw Error(ErrorCode::invalid_input,"Pre-submit UI shader defaults exceed budget");
            std::vector<uint8_t> records(size);
            if(size)read(block+32,records.data(),size);
            next.constants.load_defaults(records,source,physical_read,context);
        };
        // 823C28D8 applies PS defaults first. A PS mode transition requests VS
        // defaults too; the mode itself is outside the consumed UI raster ABI.
        if(shader_dirty&(uint64_t(1)<<52)) {
            defaults(ps+40,word(ps+24));
            if((word(uint64_t(device)+10452)&7)!=4)shader_dirty|=uint64_t(1)<<51;
        }
        if(shader_dirty&(uint64_t(1)<<51))defaults(vs+872,word(vs+28));
    }
    // Only pending fields replace native state: direct setters may have
    // emitted values that aren't mirrored in these CPU cache ranges. These
    // masks are the consumed register runs of 823B3DF8 -> 823C1788.
    const auto context_dirty=wide(uint64_t(device)+24),other_dirty=wide(uint64_t(device)+32);
    if(context_dirty&2)
        next.constants.emit_control(0x4900,0xffffffffff000000ull,device+9984,virtual_read,context);
    next.raster.emit(0x2200,(shader_dirty&0xfff)<<52,device+10420,virtual_read,context);
    next.raster.emit(0x2100,std::rotl(context_dirty,41)&0xfffff80000000000ull,device+10316,virtual_read,context);
    next.raster.emit(0x2000,std::rotl(context_dirty,25)&0xffff000000000000ull,device+10240,virtual_read,context);
    next.raster.emit(0x2300,std::rotl(other_dirty,26)&0xfffffffffc000000ull,device+10552,virtual_read,context);
    return next;
}
}
