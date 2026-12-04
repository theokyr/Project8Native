#include "title_indexed_constants.h"
#include "renderer.h"

namespace thps::native_renderer {
void set_title_indexed_shaders(TitleIndexedConstants& next,uint32_t device,ReadUiBytes virtual_read,void* context,uint32_t pixel_fallback) {
    if(!device || uint64_t(device)+12424>uint64_t(UINT32_MAX)+1 || !virtual_read)
        throw Error(ErrorCode::invalid_input,"Indexed constant device or reader");
    uint8_t b[8];
    bool copied=false;
    try {copied=virtual_read(context,device+12416,b,8);}
    catch(...) {throw Error(ErrorCode::invalid_input,"Indexed constant reader threw");}
    if(!copied)throw Error(ErrorCode::invalid_input,"Indexed constant read failed");
    const auto word=[&](int at) {return uint32_t(b[at])<<24|uint32_t(b[at+1])<<16|uint32_t(b[at+2])<<8|b[at+3];};
    const uint32_t pixel_object=word(0);
    next.vertex_shader=word(4);
    next.pixel_shader=pixel_object?pixel_object:pixel_fallback;
    next.vertex_variant.reset();
    next.vertex_defaults=next.pixel_defaults=next.incompatible=false;
}
TitleIndexedConstants prepare_title_indexed_shaders(uint32_t device,ReadUiBytes virtual_read,void* context,uint32_t pixel_fallback) {
    TitleIndexedConstants next;
    set_title_indexed_shaders(next,device,virtual_read,context,pixel_fallback);
    return next;
}
TitleIndexedConstants prepare_title_indexed_constants(uint32_t device,
    TitleShaderConstants previous,ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,uint32_t pixel_fallback) {
    if(!device || uint64_t(device)+12424>uint64_t(UINT32_MAX)+1 || !virtual_read || !physical_read)
        throw Error(ErrorCode::invalid_input,"Indexed constant device or reader");
    const auto read=[&](uint64_t address,void* out,size_t size) {
        if(address>UINT32_MAX || size>uint64_t(UINT32_MAX)+1-address)
            throw Error(ErrorCode::invalid_input,"Indexed constant metadata overflow");
        bool copied=false;
        try {copied=virtual_read(context,uint32_t(address),out,size);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Indexed constant reader threw");}
        if(!copied)throw Error(ErrorCode::invalid_input,"Indexed constant read failed");
    };
    const auto word=[&](uint64_t address) {
        uint8_t b[4];read(address,b,4);
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    const auto wide=[&](uint64_t address) {return uint64_t(word(address))<<32|word(address+4);};
    const auto byte=[&](uint64_t address) {uint8_t b;read(address,&b,1);return b;};
    // A zero pixel object at the draw is taken as "unchanged" when the caller supplies the device's last committed one (pixel_fallback): the
    // emulated build's pipelines for these draws all carry a real pixel program (117ED964325D72C4 with five of them, never a null one), so the
    // GPU keeps drawing with the program bound before. Zero with no fallback keeps the null-pixel reading.
    const uint32_t pixel_object=word(uint64_t(device)+12416);
    TitleIndexedConstants next{std::move(previous),word(uint64_t(device)+12420),pixel_object?pixel_object:pixel_fallback};
    // Order as the draw (823B4710) emits it: the dirty float banks first (823C1B28, vertex then pixel), then the binder (823C28D8) loads the
    // shaders' default constants on top (823C26D8). (823C1788 after the binder uploads registers - the bool/loop bank among them - not floats.)
    next.constants.load_dirty_bank(false,wide(device),device+1792,virtual_read,context);
    next.constants.load_dirty_bank(true,wide(uint64_t(device)+8),device+5888,virtual_read,context);
    // 823B4854 tests context dirty bit1; 823B4864..4878 emits the complete
    // 40-word boolean/loop bank. The sign-extended mask is 40 set MSB bits.
    if(wide(uint64_t(device)+24)&2)
        next.constants.emit_control(0x4900,0xffffffffff000000ull,device+9984,virtual_read,context);
    uint64_t dirty=wide(uint64_t(device)+16);
    if(!(dirty&(uint64_t(15)<<49)))return next;
    if(!next.vertex_shader)throw Error(ErrorCode::unsupported,"Indexed shader update without vertex object");
    const uint64_t vs=next.vertex_shader,ps=next.pixel_shader;
    const uint32_t variant=!ps && (word(vs+872)&0x20)?1:0;
    next.vertex_variant=variant;
    const auto metadata=[&](uint64_t object,uint32_t common,uint32_t table) {
        const auto relative=word(object+table);
        if(relative>65536 || (relative&3))
            throw Error(ErrorCode::invalid_input,"Indexed shader variant metadata bounds");
        return object+common+relative;
    };
    const auto vertex_metadata=metadata(vs,872,896+variant*8);
    const auto defaults=[&](uint64_t common,uint32_t source) {
        const auto relative=word(common+20);
        if(!relative)return;
        const uint64_t block=common+relative;
        const auto size=word(block+24);
        if(size>65536)throw Error(ErrorCode::invalid_input,"Indexed shader defaults exceed budget");
        thread_local std::vector<uint8_t> records;   // kept per thread: a fresh zero-filled vector a draw was an allocation on the guest's hook
        records.resize(size);
        if(size)read(block+32,records.data(),size);
        next.constants.load_defaults(std::span<const uint8_t>(records.data(),size),source,physical_read,context);
    };
    uint32_t compatibility;
    if(ps) {
        const auto pixel_metadata=metadata(ps,40,64);
        if(dirty&(uint64_t(1)<<52)) {
            next.pixel_defaults=true;
            defaults(ps+40,word(ps+24));
            if((word(uint64_t(device)+10452)&7)!=4)dirty|=uint64_t(1)<<51;
        }
        compatibility=(word(vertex_metadata+20)^word(pixel_metadata+20))&0x7ffff;
    } else {
        // The title selects mode 5 without loading any pixel defaults. The
        // retained GPU pixel program is not a selected CPU pixel object.
        if((word(uint64_t(device)+10452)&7)!=5)dirty|=uint64_t(1)<<51;
        compatibility=word(vertex_metadata+20)&31;
    }
    next.incompatible=(byte(uint64_t(device)+10810)&0x80) || compatibility;
    const uint64_t vertex_mask=uint64_t(next.incompatible?3:1)<<51;
    if(dirty&vertex_mask) {
        next.vertex_defaults=true;
        // Defaults use the common metadata, even for selected variant 1.
        defaults(vs+872,word(vs+28));
    }
    return next;
}
}
