// Xenos address mapping adapted from ReXGlue/Xenia texture/util.cpp.
// BSD-3-Clause; see licenses/ReXGlue-Xenia.txt and dependencies.json.
#include "title_texture.h"
#include "title_scene_fingerprint.h"
#include "renderer.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>
#include <optional>
#include <string>
#include <unordered_map>
namespace thps::native_renderer {
namespace {
uint64_t address(bool tiled,uint32_t pitch_blocks,uint32_t block_bytes,uint32_t x,uint32_t y) {
    if(!tiled) return (uint64_t(y)*pitch_blocks+x)*block_bytes;
    const uint32_t log=std::countr_zero(block_bytes);
    const uint64_t macro=(uint64_t(x>>5)+uint64_t(y>>5)*(pitch_blocks>>5))<<(log+7);
    const uint64_t micro=((x&7)+((y&14)<<2))<<log;
    const uint64_t mixed=macro+((micro&~15ull)<<1)+(micro&15)+((y&1)<<4);
    return ((mixed&~511ull)<<3)+((y&16)<<7)+((mixed&448)<<2)+
           (((((y&8)>>2)+(x>>3))&3)<<6)+(mixed&63);
}
uint64_t address(const TitleTextureLayout& l,uint32_t x,uint32_t y) {
    return address(l.tiled,l.pitch_blocks,l.block_bytes,x+l.offset_x,y+l.offset_y);
}
uint32_t log2_ceil(uint32_t value) {return value<=1?0:std::bit_width(value-1);}
uint32_t next_pow2(uint32_t value) {return value<=1?1:1u<<log2_ceil(value);}
uint32_t packed_level(uint32_t width,uint32_t height) {
    const auto size=std::min(log2_ceil(width),log2_ceil(height));return size>4?size-4:0;
}
void packed_offset(uint32_t width,uint32_t height,uint32_t block_width,uint32_t mip,
    uint32_t& x,uint32_t& y) {
    const auto lw=log2_ceil(width),lh=log2_ceil(height),base=packed_level(width,height),relative=mip-base;
    if(relative<3) {
        if(lw>lh){x=0;y=16>>relative;}else{x=16>>relative;y=0;}
    } else {
        const uint32_t offset=(1u<<((lw>lh?lw:lh)-base))>>(relative-2);
        if(lw>lh){x=offset;y=0;}else{x=0;y=offset;}
    }
    x/=block_width;y/=block_width;
}
}
static TitleTextureLayout decode_title_texture_uncached(const std::array<uint32_t,6>& f) {
    const uint32_t format=f[1]&63,dimension=(f[5]>>9)&3;
    const uint32_t aniso_filter=(f[3]>>25)&7;
    const uint32_t swizzle=(f[3]>>1)&4095;
    if((f[0]&3)!=2 || (dimension!=1 && dimension!=3) || (f[1]&0xc00) || ((f[0]>>2)&255) ||
       (swizzle!=(format==22?2888u:format==2?2560u:1672u) &&
        !(format==6 && (swizzle==1546u || swizzle==2570u))) || ((f[3]>>13)&63) ||
       (aniso_filter!=0 && aniso_filter!=3) || (f[3]&0xf0000000) ||
       ((f[4]>>2)&15) || (f[4]&~0xfc3u) || (f[5]&0x1fcu)) {
        // The fetch words of a refused texture, the first eight distinct ones: what a new format or swizzle has to cover.
        static std::mutex logged_mutex;
        static std::vector<std::array<uint32_t,6>> logged;
        {
            std::lock_guard lock(logged_mutex);
            if(logged.size()<8 && std::find(logged.begin(),logged.end(),f)==logged.end()) {
                logged.push_back(f);
                std::fprintf(stderr,"title texture refused: format=%u dimension=%u swizzle=%u fetch=[%08X %08X %08X %08X %08X %08X]\n",
                             format,dimension,swizzle,f[0],f[1],f[2],f[3],f[4],f[5]);
            }
        }
        throw Error(ErrorCode::unsupported,"Unsupported title texture dimension/sign/swizzle/sampling");
    }
    TitleTextureLayout l;auto& t=l.texture;
    if(dimension==3)t.dimension=TexturePacket::Dimension::cube;
    if(dimension==3 && ((f[2]>>26)!=5 || format==22 || format==23))
        throw Error(ErrorCode::unsupported,"Unsupported title texture face count/format/addressing");
    if(format==6) {t.format=TexturePacket::Format::rgba8;l.block_width=1;l.block_bytes=4;}
    // k_8 sampled as (X, X, X, 1) - swizzle 2560, the Bink movie's Y/Cr/Cb planes (run fmv99-1): one guest byte a texel, normalised to RGBA8
    // with the swizzle applied. Recognised downstream by its shape (rgba8 with one-byte source blocks); no mips (the planes have none).
    else if(format==2) {t.format=TexturePacket::Format::rgba8;l.block_width=1;l.block_bytes=1;}
    else if(format==18) {t.format=TexturePacket::Format::bc1_rgba;l.block_width=4;l.block_bytes=8;}
    else if(format==20) {t.format=TexturePacket::Format::bc3_rgba;l.block_width=4;l.block_bytes=16;}
    else if(format==49) {t.format=TexturePacket::Format::bc5_unorm;l.block_width=4;l.block_bytes=16;}
    else if(format==23) {t.format=TexturePacket::Format::d24fs8_bits;l.block_width=1;l.block_bytes=4;}
    else if(format==22) {t.format=TexturePacket::Format::r32_float;l.block_width=1;l.block_bytes=4;}
    else throw Error(ErrorCode::unsupported,"Unsupported title texture format");
    t.width=(f[2]&8191)+1;t.height=((f[2]>>13)&8191)+1;
    if(t.width>4096 || t.height>4096 || (dimension==3 && t.width!=t.height)) throw Error(ErrorCode::invalid_input,"Title texture extent exceeds budget");
    l.address=f[1]&0xfffff000;l.endian=(f[1]>>6)&3;l.tiled=f[0]>>31;
    l.bgra=swizzle==1546 || swizzle==2570;l.opaque_alpha=swizzle==2570;
    const uint32_t pitch=((f[0]>>22)&511)*32;
    if(!pitch || l.address>=0x20000000) throw Error(ErrorCode::invalid_input,"Invalid title texture pitch/address");
    l.pitch_blocks=((pitch/l.block_width)+31)&~31u;
    if((f[5]&2048) && std::min(t.width,t.height)<=16) {
        if(std::bit_width(t.width-1)>std::bit_width(t.height-1)) l.offset_y=16/l.block_width;
        else l.offset_x=16/l.block_width;
    }
    const uint32_t columns=(t.width+l.block_width-1)/l.block_width,rows=(t.height+l.block_width-1)/l.block_width;
    if(columns+l.offset_x>l.pitch_blocks || (!l.tiled && (l.pitch_blocks*l.block_bytes)%256))
        throw Error(ErrorCode::unsupported,"Unsupported title texture row pitch");
    t.row_bytes=columns*(format==2?4u:l.block_bytes);
    if(uint64_t(t.row_bytes)*rows*t.array_layers()>64*1024*1024)
        throw Error(ErrorCode::invalid_input,"Title texture normalized byte budget");
    // The base face pitch is the guest row pitch times the tile-aligned height,
    // rounded to a 4 KiB subresource boundary, including for linear storage.
    if(dimension==3)l.face_stride_bytes=(uint64_t(l.pitch_blocks)*l.block_bytes*((rows+31)&~31u)+4095)&~4095ull;
    auto filter=[](uint32_t value) {
        if(value>1) throw Error(ErrorCode::unsupported,"Unsupported title texture filter");
        return TexturePacket::Filter(value);
    };
    auto clamp=[](uint32_t value) {
        if(value==0) return TexturePacket::Address::repeat;
        if(value==2) return TexturePacket::Address::clamp;
        throw Error(ErrorCode::unsupported,"Unsupported title texture address mode");
    };
    t.mag_filter=filter((f[3]>>19)&3);t.min_filter=filter((f[3]>>21)&3);
    const uint32_t mip_filter=(f[3]>>23)&3;
    if(mip_filter>2)throw Error(ErrorCode::unsupported,"Unsupported title mip filter");
    t.mip_filter=mip_filter==1?TexturePacket::Filter::linear:TexturePacket::Filter::nearest;
    t.max_anisotropy=aniso_filter==3?4u:1u;
    t.address_u=clamp((f[0]>>10)&7);t.address_v=clamp((f[0]>>13)&7);
    // Cube lookup selects a face before 2D edge addressing. The retail title
    // leaves U/V/W at repeat for some cube descriptors even though the matched
    // SDK samples them as seamless cubes; Vulkan cube samplers use clamped
    // face coordinates for the same operation.
    if(dimension==3)t.address_u=t.address_v=TexturePacket::Address::clamp;
    for(uint32_t y=0;y<rows;++y) for(uint32_t x=0;x<columns;++x)
        l.source_bytes=std::max(l.source_bytes,address(l,x,y)+l.block_bytes);
    l.source_bytes+=l.face_stride_bytes*(t.array_layers()-1);
    if(format==2)l.source_bytes=(l.source_bytes+3)&~3ull;   // an endian-swapped byte read stays inside its 4-byte word
    if(l.source_bytes>64*1024*1024 || uint64_t(l.address)+l.source_bytes>0x20000000)
        throw Error(ErrorCode::invalid_input,"Title texture source exceeds physical byte budget");
    const uint32_t mip_max=(f[4]>>6)&15;
    l.mip_address=f[5]&0xfffff000;
    if(dimension==1 && mip_filter!=2 && mip_max && l.mip_address && format!=2) {
        const uint32_t maximum=std::min(mip_max,uint32_t(std::bit_width(std::max(t.width,t.height))-1));
        const uint32_t tail=(f[5]&2048)?packed_level(t.width,t.height):UINT32_MAX;
        if(tail!=0) {
            uint64_t next_storage=0,total_end=0;
            for(uint32_t level=1;level<=maximum;++level) {
            const bool packed=tail!=UINT32_MAX && level>=tail;
            const uint32_t storage=packed?tail:level;
            TitleTextureLayout::MipLevel mip;
            mip.width=std::max(t.width>>level,1u);mip.height=std::max(t.height>>level,1u);
            mip.pitch_blocks=std::max(next_pow2(t.width)>>storage,1u);
            mip.pitch_blocks=((mip.pitch_blocks+l.block_width-1)/l.block_width+31)&~31u;
            mip.source_offset=next_storage;
            if(packed)packed_offset(t.width,t.height,l.block_width,level,mip.offset_x,mip.offset_y);
            const uint32_t columns=(mip.width+l.block_width-1)/l.block_width;
            const uint32_t rows=(mip.height+l.block_width-1)/l.block_width;
            uint64_t extent=0;
            for(uint32_t y=0;y<rows;++y)for(uint32_t x=0;x<columns;++x)
                extent=std::max(extent,address(l.tiled,mip.pitch_blocks,l.block_bytes,x+mip.offset_x,y+mip.offset_y)+l.block_bytes);
            mip.source_bytes=extent;
            l.mips.push_back(mip);
            if(!packed || level==maximum) {
                uint64_t storage_extent=0;
                for(auto i=l.mips.rbegin();i!=l.mips.rend() && i->source_offset==next_storage;++i)
                    storage_extent=std::max(storage_extent,i->source_bytes);
                total_end=next_storage+storage_extent;
                if(!packed) {
                    // Separate guest mips advance by their full 32-block-aligned
                    // slice stride, even when the addressed texels occupy only
                    // a small part of that slice. The packed tail starts after
                    // this stride, not after the preceding mip's last block.
                    const uint32_t height_blocks=(std::max(next_pow2(t.height)>>level,1u)+l.block_width-1)/l.block_width;
                    const uint64_t slice_stride=uint64_t(mip.pitch_blocks)*l.block_bytes*((height_blocks+31)&~31u);
                    next_storage+=(slice_stride+4095)&~4095ull;
                }
            }
            }
            l.mip_source_bytes=total_end;
        }
        if(l.mip_source_bytes>64*1024*1024 || uint64_t(l.mip_address)+l.mip_source_bytes>0x20000000)
            throw Error(ErrorCode::invalid_input,"Title mip source exceeds physical byte budget");
    }
    return l;
}
// The layout is a pure function of the six fetch words, and deriving it walks every block of the texture (a 2048x2048 BC1 is 262,144 address
// computations, and the guest's draw hook decoded each used texture of every draw: about 250 us a draw, the largest cost of the hook). Memoised per
// thread (the guest thread and the presenter both call it), refusals included: an exception per draw was the same cost again.
TitleTextureLayout decode_title_texture(const std::array<uint32_t,6>& fetch) {
    struct Key {
        std::array<uint32_t,6> words;
        bool operator==(const Key& other) const {return words==other.words;}
    };
    struct KeyHash {
        size_t operator()(const Key& key) const {
            uint64_t hash=1469598103934665603ull;
            for(const uint32_t word:key.words)hash=(hash^word)*1099511628211ull;
            return size_t(hash^(hash>>32));
        }
    };
    struct Entry {
        std::optional<TitleTextureLayout> layout;
        ErrorCode code=ErrorCode::invalid_input;
        std::string message;
    };
    thread_local std::unordered_map<Key,Entry,KeyHash> memo;
    const Key key{fetch};
    auto found=memo.find(key);
    if(found==memo.end()) {
        if(memo.size()>=4096)memo.clear();   // fetch constants are few; a bound only guards a run that churns descriptors
        Entry entry;
        try {entry.layout=decode_title_texture_uncached(fetch);}
        catch(const Error& error) {entry.code=error.code;entry.message=error.what();}
        found=memo.emplace(key,std::move(entry)).first;
    }
    if(!found->second.layout)throw Error(found->second.code,found->second.message);
    return *found->second.layout;
}
void apply_title_texture_anisotropy_override(TexturePacket& texture,
    const std::array<uint32_t,6>& fetch,int32_t anisotropic_override) {
    // ReXGlue VulkanTextureCache::GetSamplerParameters: -1 preserves the
    // descriptor, 0 disables, and 1..5 select 1x..16x. Its override applies
    // only when the fetch has mip levels and both min/mag are linear.
    const auto filters=fetch[3];
    const auto mip_filter=(filters>>23)&3u;
    if(anisotropic_override<0 || anisotropic_override>5 || texture.mips.empty() ||
       ((filters>>19)&3u)!=1 || ((filters>>21)&3u)!=1 || mip_filter>1)
        return;
    texture.max_anisotropy=anisotropic_override>0?1u<<(anisotropic_override-1):1u;
    if(anisotropic_override>0) {
        texture.min_filter=TexturePacket::Filter::linear;
        texture.mag_filter=TexturePacket::Filter::linear;
        texture.mip_filter=TexturePacket::Filter::linear;
    }
}
TexturePacket convert_title_texture(const TitleTextureLayout& l,std::span<const uint8_t> source,std::span<const uint8_t> mip_source) {
    // A k_8 plane (decode_title_texture's format 2): one byte a texel in, (v, v, v, 255) out.
    if(l.texture.format==TexturePacket::Format::rgba8 && l.block_bytes==1) {
        auto t=l.texture;
        if(source.size()!=l.source_bytes || l.block_width!=1 || l.endian>3 || !l.pitch_blocks || !t.width || !t.height ||
           t.width>4096 || t.height>4096 || (l.pitch_blocks%32) || t.width+l.offset_x>l.pitch_blocks || t.row_bytes!=t.width*4u ||
           t.dimension!=TexturePacket::Dimension::image_2d || !l.mips.empty() || !mip_source.empty())
            throw Error(ErrorCode::invalid_input,"Incomplete title k_8 texture storage");
        const uint32_t swap[]={0,1,3,2};
        t.shared_rgba.reset();t.rgba.resize(size_t(t.row_bytes)*t.height);t.mips.clear();
        for(uint32_t y=0;y<t.height;++y)for(uint32_t x=0;x<t.width;++x) {
            const uint64_t offset=address(l,x,y)^swap[l.endian];
            if(offset>=source.size())throw Error(ErrorCode::invalid_input,"Tiled texture address outside owned bytes");
            uint8_t* out=t.rgba.data()+size_t(y)*t.row_bytes+size_t(x)*4u;
            out[0]=out[1]=out[2]=source[offset];out[3]=255;
        }
        return t;
    }
    if(source.size()!=l.source_bytes || (l.block_bytes!=4 && l.block_bytes!=8 && l.block_bytes!=16) ||
       (l.block_width!=1 && l.block_width!=4) || l.endian>3 || !l.pitch_blocks ||
       !l.texture.width || !l.texture.height || l.texture.width>4096 || l.texture.height>4096 ||
       l.source_bytes>64*1024*1024 || l.pitch_blocks>16384 || (l.pitch_blocks%32) ||
       l.offset_x>16 || l.offset_y>16 ||
       (l.texture.format==TexturePacket::Format::rgba8 ? (l.block_width!=1 || l.block_bytes!=4) :
        l.texture.format==TexturePacket::Format::bc1_rgba ? (l.block_width!=4 || l.block_bytes!=8) :
        l.texture.format==TexturePacket::Format::bc3_rgba || l.texture.format==TexturePacket::Format::bc5_unorm ?
            (l.block_width!=4 || l.block_bytes!=16) :
        l.texture.format==TexturePacket::Format::d24fs8_bits || l.texture.format==TexturePacket::Format::r32_float ?
            (l.block_width!=1 || l.block_bytes!=4) : true))
        throw Error(ErrorCode::invalid_input,"Incomplete title texture storage");
    auto t=l.texture;const uint32_t columns=(t.width+l.block_width-1)/l.block_width,rows=(t.height+l.block_width-1)/l.block_width;
    if(t.row_bytes!=columns*l.block_bytes || columns+l.offset_x>l.pitch_blocks) throw Error(ErrorCode::invalid_input,"Invalid normalized texture row");
    const bool cube=t.dimension==TexturePacket::Dimension::cube;
    const auto face_stride=cube?(uint64_t(l.pitch_blocks)*l.block_bytes*((rows+31)&~31u)+4095)&~4095ull:0;
    const auto face_bytes=uint64_t(t.row_bytes)*rows;
    if((!cube && t.dimension!=TexturePacket::Dimension::image_2d) ||
       (cube && (t.width!=t.height || uint32_t(t.format)>uint32_t(TexturePacket::Format::bc5_unorm) ||
                 t.address_u!=TexturePacket::Address::clamp || t.address_v!=TexturePacket::Address::clamp)) ||
       l.face_stride_bytes!=face_stride || face_bytes*t.array_layers()>64*1024*1024)
        throw Error(ErrorCode::invalid_input,"Invalid normalized texture faces");
    if(mip_source.size()!=l.mip_source_bytes)throw Error(ErrorCode::invalid_input,"Incomplete title mip storage");
    t.shared_rgba.reset();t.rgba.resize(face_bytes*t.array_layers());t.mips.clear();
    const uint32_t swap[]={0,1,3,2};
    for(uint32_t face=0;face<t.array_layers();++face)
    for(uint32_t y=0;y<rows;++y) for(uint32_t x=0;x<columns;++x) {
        const uint64_t offset=face*l.face_stride_bytes+address(l,x,y);
        if(offset>source.size() || l.block_bytes>source.size()-offset) throw Error(ErrorCode::invalid_input,"Tiled texture address outside owned bytes");
        for(uint32_t byte=0;byte<l.block_bytes;++byte)
            t.rgba[face*face_bytes+size_t(y)*t.row_bytes+x*l.block_bytes+byte]=source[offset+(byte^swap[l.endian])];
    }
    if(t.format==TexturePacket::Format::r32_float) for(size_t offset=0;offset<t.rgba.size();offset+=4) {
        uint32_t packed;std::memcpy(&packed,t.rgba.data()+offset,4);
        const uint32_t depth24=packed&0x00ffffffu;
        // Xenia's k_24_8 loader uses an exact power-of-two scale. A direct
        // float division by 16777215 rounds the lower half of D24 differently.
        const float depth=float(depth24+(depth24>>23))*(1.0f/16777216.0f);
        std::memcpy(t.rgba.data()+offset,&depth,4);
    }
    if(l.bgra) for(size_t offset=0;offset<t.rgba.size();offset+=4)
        std::swap(t.rgba[offset],t.rgba[offset+2]);
    if(l.opaque_alpha) for(size_t offset=3;offset<t.rgba.size();offset+=4)
        t.rgba[offset]=255;
    for(const auto& mip:l.mips) {
        const uint32_t columns=(mip.width+l.block_width-1)/l.block_width;
        const uint32_t rows=(mip.height+l.block_width-1)/l.block_width;
        TexturePacket::MipLevel out{mip.width,mip.height,columns*l.block_bytes,uint32_t(t.rgba.size())};
        const uint64_t bytes=uint64_t(out.row_bytes)*rows;
        if(bytes>64*1024*1024-t.rgba.size())throw Error(ErrorCode::invalid_input,"Title mip normalized byte budget");
        t.rgba.resize(t.rgba.size()+bytes);
        for(uint32_t y=0;y<rows;++y)for(uint32_t x=0;x<columns;++x)for(uint32_t byte=0;byte<l.block_bytes;++byte) {
            const uint64_t local=address(l.tiled,mip.pitch_blocks,l.block_bytes,x+mip.offset_x,y+mip.offset_y);
            const uint64_t offset=mip.source_offset+local;
            if(offset>=mip_source.size() || l.block_bytes>mip_source.size()-offset)
                throw Error(ErrorCode::invalid_input,"Tiled mip address outside owned bytes");
            t.rgba[out.offset+size_t(y)*out.row_bytes+x*l.block_bytes+byte]=mip_source[offset+(byte^swap[l.endian])];
        }
        if(l.bgra)for(size_t offset=out.offset;offset<t.rgba.size();offset+=4)std::swap(t.rgba[offset],t.rgba[offset+2]);
        if(l.opaque_alpha)for(size_t offset=out.offset+3;offset<t.rgba.size();offset+=4)t.rgba[offset]=255;
        t.mips.push_back(out);
    }
    return t;
}
TexturePacket copy_title_texture(const std::array<uint32_t,6>& fetch,ReadUiBytes read,void* context) {
    const auto layout=decode_title_texture(fetch);
    if(!read) throw Error(ErrorCode::invalid_input,"Missing title texture reader");
    std::vector<uint8_t> bytes(layout.source_bytes);bool copied=false;
    try {copied=read(context,layout.address,bytes.data(),bytes.size());}
    catch(...) {throw Error(ErrorCode::invalid_input,"Title texture reader threw");}
    if(!copied) throw Error(ErrorCode::invalid_input,"Title texture read failed");
    std::vector<uint8_t> mip_bytes(layout.mip_source_bytes);
    if(!mip_bytes.empty()) {
        try {copied=read(context,layout.mip_address,mip_bytes.data(),mip_bytes.size());}
        catch(...) {throw Error(ErrorCode::invalid_input,"Title texture reader threw");}
        if(!copied)throw Error(ErrorCode::invalid_input,"Title mip read failed");
    }
    TexturePacket packet=convert_title_texture(layout,bytes,mip_bytes);
    packet.guest_address=layout.address;
    return packet;
}
namespace {
std::vector<uint8_t> read_texture(uint32_t address,uint64_t byte_count,ReadUiBytes read,void* context) {
    if(!read || !byte_count || byte_count>64*1024*1024)
        throw Error(ErrorCode::invalid_input,"Scene texture reader/byte bound");
    std::vector<uint8_t> bytes(byte_count);bool ok=false;
    try {ok=read(context,address,bytes.data(),bytes.size());}
    catch(...) {throw Error(ErrorCode::invalid_input,"Scene texture reader threw");}
    if(!ok)throw Error(ErrorCode::invalid_input,"Scene texture read failed");
    return bytes;
}
}
// Whether guest memory at `address` still holds `cached`: read through a bounded buffer and compared chunk by chunk, so nothing the size of the texture is
// allocated and a changed texture stops at its first differing chunk.
static bool texture_source_unchanged(uint32_t address,const std::vector<uint8_t>& cached,ReadUiBytes read,void* context,
                                     TitleTextureCache::ViewBytes view) {
    if(!read || cached.empty() || cached.size()>64*1024*1024)
        throw Error(ErrorCode::invalid_input,"Scene texture reader/byte bound");
    constexpr size_t chunk=256*1024;
    if(const uint8_t* guest=view?view(context,address,cached.size()):nullptr) {
        for(size_t offset=0;offset<cached.size();offset+=chunk)
            if(std::memcmp(guest+offset,cached.data()+offset,std::min(chunk,cached.size()-offset))!=0)return false;
        return true;
    }
    thread_local std::vector<uint8_t> scratch(chunk);
    for(size_t offset=0;offset<cached.size();offset+=chunk) {
        const size_t count=std::min(chunk,cached.size()-offset);
        bool ok=false;
        try {ok=read(context,uint32_t(address+offset),scratch.data(),count);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Scene texture reader threw");}
        if(!ok)throw Error(ErrorCode::invalid_input,"Scene texture read failed");
        if(std::memcmp(scratch.data(),cached.data()+offset,count)!=0)return false;
    }
    return true;
}
TitleTextureCache::TitleTextureCache(size_t budget,size_t entries):budget_(budget),entries_(entries) {
    if(!budget || budget>size_t(1024)*1024*1024 || !entries || entries>8192)
        throw Error(ErrorCode::invalid_input,"Scene texture cache bounds");
}
namespace {
// native_texture_source_free mode 2: whether two conversions gave the same texels and the same normalized shape.
bool same_texels(const TexturePacket& a,const TexturePacket& b) {
    const auto x=a.bytes(),y=b.bytes();
    if(x.size()!=y.size() || std::memcmp(x.data(),y.data(),x.size())!=0)return false;
    if(a.width!=b.width || a.height!=b.height || a.row_bytes!=b.row_bytes || a.format!=b.format)return false;
    return static_cast<const std::vector<TexturePacket::MipLevel>&>(a.mips)==static_cast<const std::vector<TexturePacket::MipLevel>&>(b.mips);
}
// A miss's copy of a guest range, for native_texture_source_free: into the converting thread's scratch (no allocation, no zero fill of a
// fresh vector per miss) up to 8 MB; a larger one into `local`, freed with the miss.
std::span<const uint8_t> read_scratch(std::vector<uint8_t>& scratch,std::vector<uint8_t>& local,uint32_t address,uint64_t byte_count,
                                      ReadUiBytes read,void* context) {
    if(!read || !byte_count || byte_count>64*1024*1024)
        throw Error(ErrorCode::invalid_input,"Scene texture reader/byte bound");
    std::vector<uint8_t>& into=byte_count<=8*1024*1024?scratch:local;
    if(into.size()<byte_count)into.resize(byte_count);
    bool ok=false;
    try {ok=read(context,address,into.data(),size_t(byte_count));}
    catch(...) {throw Error(ErrorCode::invalid_input,"Scene texture reader threw");}
    if(!ok)throw Error(ErrorCode::invalid_input,"Scene texture read failed");
    return {into.data(),size_t(byte_count)};
}
}
void TitleTextureCache::source_free_log(const char* why) {
    const auto& c=free_counters_;
    std::fprintf(stderr,"native texture source free: %s mode=%u cache_MB=%.1f budget_MB=%.0f entries=%zu hits=%llu misses=%llu evicted=%llu "
                 "(%.0f MB) refused=%llu | misses in place=%llu written_during=%llu copied=%llu | unverifiable=%llu | verify hits=%llu "
                 "differ=%llu reconverted=%llu differ=%llu in_place_checked=%llu differ=%llu\n",why,source_free_,double(bytes_)/1048576.0,
                 double(budget_)/1048576.0,cache_.size(),(unsigned long long)c.hits,(unsigned long long)c.misses,(unsigned long long)c.evicted,
                 double(c.evicted_bytes)/1048576.0,(unsigned long long)c.refused,(unsigned long long)c.inplace,
                 (unsigned long long)c.inplace_written,(unsigned long long)c.copied,(unsigned long long)c.unverifiable,
                 (unsigned long long)c.verified,(unsigned long long)c.verify_differ,(unsigned long long)c.reconverted,
                 (unsigned long long)c.reconvert_differ,(unsigned long long)c.inplace_checked,(unsigned long long)c.inplace_differ);
}
bool TitleTextureCache::touch(const std::array<uint32_t,6>& fetch,const TitleTextureSnapshot* snapshot) {
    std::lock_guard lock(mutex_);
    const auto bucket=index_.find(fetch);
    if(bucket==index_.end())return false;
    auto& entries=bucket->second;
    for(auto at=entries.begin();at!=entries.end();++at) {
        if(at->operator*().get()!=snapshot)continue;
        if(std::next(*at)!=cache_.end())cache_.splice(cache_.end(),cache_,*at);
        std::rotate(at,at+1,entries.end());
        placed_locked(*snapshot);
        return true;
    }
    return false;
}
bool TitleTextureCache::promote_marked_locked(Snapshots::iterator at) {
    const TitleTextureSnapshot& entry=**at;
    if(entry.recency_marked.load(std::memory_order_relaxed)<=entry.recency_placed)return false;
    // As touch(): the most recent, in the list and in its descriptor's vector.
    if(std::next(at)!=cache_.end())cache_.splice(cache_.end(),cache_,at);
    if(const auto bucket=index_.find(entry.fetch);bucket!=index_.end()) {
        auto& entries=bucket->second;
        if(const auto found=std::find(entries.begin(),entries.end(),at);found!=entries.end())std::rotate(found,found+1,entries.end());
    }
    placed_locked(entry);
    marked_promotions_.fetch_add(1,std::memory_order_relaxed);
    return true;
}
bool TitleTextureCache::rehit(const std::array<uint32_t,6>& fetch,const TitleTextureSnapshot* snapshot,bool view) {
    // prepare()'s watch loop, under the lock: the same candidates (the descriptor's entries, newest first), the same layout (the newest's),
    // the same size test and the same watch test, so the first that passes is the entry prepare() would accept now.
    const TextureSourceHash hash=title_texture_source_hash().load(std::memory_order_relaxed);
    const TextureSourceWatch* watch=hash && view?title_texture_source_watch().load(std::memory_order_relaxed):nullptr;
    if(!watch || source_free_==2 || !snapshot)return false;   // mode 2 verifies each watch hit against its copy: prepare() decides
    const bool lean=source_free_!=0;
    std::lock_guard lock(mutex_);
    const auto bucket=index_.find(fetch);
    if(bucket==index_.end() || bucket->second.empty())return false;
    auto& entries=bucket->second;
    const TitleTextureLayout& layout=(*entries.back())->layout;
    for(size_t k=entries.size();k-- >0;) {
        const TitleTextureSnapshot& entry=**entries[k];
        const bool sizes=lean?entry.layout.source_bytes==layout.source_bytes && entry.layout.mip_source_bytes==layout.mip_source_bytes:
                              entry.source.size()==layout.source_bytes && entry.mip_source.size()==layout.mip_source_bytes;
        if(!sizes)continue;
        const uint64_t stamp=entry.watch_stamp.load(std::memory_order_relaxed);
        if(!(stamp && watch->unwritten(layout.address,uint32_t(layout.source_bytes),stamp) &&
             (!layout.mip_source_bytes || watch->unwritten(layout.mip_address,uint32_t(layout.mip_source_bytes),stamp))))continue;
        if(&entry!=snapshot)return false;   // prepare() would answer another entry
        // accept()'s effects.
        last_prepare_missed=false;
        if(lean)++free_counters_.hits;
        const auto position=entries[k];
        if(std::next(position)!=cache_.end()) {
            cache_.splice(cache_.end(),cache_,position);
            std::rotate(entries.begin()+std::ptrdiff_t(k),entries.begin()+std::ptrdiff_t(k)+1,entries.end());
        }
        placed_locked(entry);
        ++hits_;
        return true;
    }
    return false;
}
std::shared_ptr<const TitleTextureSnapshot> TitleTextureCache::prepare(
    const std::array<uint32_t,6>& fetch,ReadUiBytes read,void* context,ViewBytes view) {
    // The entries of this descriptor, newest first, and the layout one of them holds (a copy: the layout is read after the lock is gone, and an entry the
    // caller does not reference can be evicted; the candidates below are referenced, so they cannot be). The decode is reused only for a complete
    // descriptor match; contents are still checked against guest memory on every lookup.
    struct Candidate {
        Snapshots::iterator position;
        std::shared_ptr<const TitleTextureSnapshot> snapshot;
    };
    last_prepare_missed=false;
    std::vector<Candidate> candidates;
    {
        std::lock_guard lock(mutex_);
        if(const auto bucket=index_.find(fetch);bucket!=index_.end() && !bucket->second.empty()) {
            const auto& entries=bucket->second;
            candidates.reserve(entries.size());
            for(size_t k=entries.size();k-- >0;)candidates.push_back({entries[k],*entries[k]});
        }
    }
    // A hit reads the layout of a candidate it holds (every entry of a descriptor has the same one): copying it out under the lock for every
    // lookup was ~3.3 cpu-s of the Deck's stream workers (dk338-cpu). A miss copies it before it releases the candidates.
    std::optional<TitleTextureLayout> decoded;
    if(candidates.empty())decoded=decode_title_texture(fetch);
    const TitleTextureLayout& layout=decoded?*decoded:candidates.front().snapshot->layout;
    // A hit is found by comparing guest memory with each candidate, newest first, through a small buffer (outside the lock): the texture's whole source
    // used to be copied into a fresh vector and compared with a second one on every lookup (about 4 ms a present of a 114 ms one).
    // With a hash function and an in-place view, the guest's sources are hashed once for all candidates (lazily: no candidate, no hash).
    const TextureSourceHash hash=title_texture_source_hash().load(std::memory_order_relaxed);
    std::optional<std::pair<uint64_t,uint64_t>> guest_hash;
    const auto hashes_match=[&](const TitleTextureSnapshot& entry) -> std::optional<bool> {
        if(!hash || !view || !entry.hashed)return std::nullopt;
        if(!guest_hash) {
            const uint8_t* source=view(context,layout.address,layout.source_bytes);
            const uint8_t* mip=layout.mip_source_bytes?view(context,layout.mip_address,layout.mip_source_bytes):nullptr;
            if(!source || (layout.mip_source_bytes && !mip))return std::nullopt;
            guest_hash={hash(source,layout.source_bytes),mip?hash(mip,layout.mip_source_bytes):0};
        }
        return guest_hash->first==entry.source_hash && guest_hash->second==entry.mip_source_hash;
    };
    // native_texture_watch: a candidate whose source pages have not been written since it was last verified is a hit without reading them. Any
    // other lookup arms the watch first (its stamp), then verifies as before; whatever it finds is then watched under that stamp.
    const TextureSourceWatch* watch=hash && view?title_texture_source_watch().load(std::memory_order_relaxed):nullptr;
    // native_texture_source_free: only where today's live path never reads an entry's copy (a hash and an in-place view).
    const uint32_t free_mode=source_free_;
    const bool lean=free_mode!=0 && hash && view;
    const auto sizes_match=[&](const TitleTextureSnapshot& entry) {
        if(!lean)return entry.source.size()==layout.source_bytes && entry.mip_source.size()==layout.mip_source_bytes;
        return entry.layout.source_bytes==layout.source_bytes && entry.layout.mip_source_bytes==layout.mip_source_bytes;
    };
    // Mode 2: an accepted candidate's kept copy against guest memory now (and 1 in 256 re-converted from it and compared). False skips it.
    const auto verify_hit=[&](const TitleTextureSnapshot& entry) {
        if(entry.source.size()!=layout.source_bytes || entry.mip_source.size()!=layout.mip_source_bytes)return true;   // made without a copy
        bool same=texture_source_unchanged(layout.address,entry.source,read,context,view) &&
                  (!layout.mip_source_bytes || texture_source_unchanged(layout.mip_address,entry.mip_source,read,context,view));
        bool reconvert=false,texels=true;
        {
            std::lock_guard lock(mutex_);
            ++free_counters_.verified;
            reconvert=same && (free_counters_.verified&255u)==0u;
        }
        if(reconvert)texels=same_texels(convert_title_texture(entry.layout,entry.source,entry.mip_source),entry.texture);
        std::lock_guard lock(mutex_);
        if(reconvert)++free_counters_.reconverted;
        if(!same || !texels) {
            const uint64_t n=same?++free_counters_.reconvert_differ:++free_counters_.verify_differ;
            if(free_counters_.verify_differ+free_counters_.reconvert_differ<=8)
                std::fprintf(stderr,"native texture source free: MISMATCH %s %08X %llu bytes %ux%u (#%llu)\n",same?"re-conversion":"source",
                             layout.address,(unsigned long long)layout.source_bytes,layout.texture.width,layout.texture.height,(unsigned long long)n);
            return false;
        }
        return true;
    };
    const auto unwritten=[&](uint64_t stamp) {
        return stamp && watch->unwritten(layout.address,layout.source_bytes,stamp) &&
               (!layout.mip_source_bytes || watch->unwritten(layout.mip_address,layout.mip_source_bytes,stamp));
    };
    const auto accept=[&](const Candidate& candidate) {
        std::lock_guard lock(mutex_);
        if(lean)++free_counters_.hits;
        placed_locked(*candidate.snapshot);
        if(std::next(candidate.position)==cache_.end()) {++hits_;return;}   // already the most recent: nothing to move
        cache_.splice(cache_.end(),cache_,candidate.position);   // most recently used last, in the list and in the descriptor's vector
        if(const auto bucket=index_.find(fetch);bucket!=index_.end()) {
            auto& entries=bucket->second;
            if(const auto at=std::find(entries.begin(),entries.end(),candidate.position);at!=entries.end())std::rotate(at,at+1,entries.end());
        }
        ++hits_;
    };
    if(watch)
        for(const auto& candidate:candidates) {
            const auto& entry=*candidate.snapshot;
            if(!sizes_match(entry))continue;
            if(!unwritten(entry.watch_stamp.load(std::memory_order_relaxed)))continue;
            if(free_mode==2 && lean && !verify_hit(entry))continue;
            accept(candidate);
            return candidate.snapshot;
        }
    uint64_t armed=0;
    if(watch) {
        armed=watch->arm(layout.address,layout.source_bytes);
        if(armed && layout.mip_source_bytes && !watch->arm(layout.mip_address,layout.mip_source_bytes))armed=0;
    }
    for(const auto& candidate:candidates) {
        const auto& entry=*candidate.snapshot;
        if(!sizes_match(entry))continue;
        if(const auto matched=hashes_match(entry)) {
            if(!*matched)continue;
        } else {
            if(lean && entry.source.size()!=layout.source_bytes) {   // a source-free entry cannot be compared byte for byte: convert afresh
                std::lock_guard lock(mutex_);
                ++free_counters_.unverifiable;
                continue;
            }
            if(!texture_source_unchanged(layout.address,entry.source,read,context,view))continue;
            if(layout.mip_source_bytes && !texture_source_unchanged(layout.mip_address,entry.mip_source,read,context,view))continue;
        }
        if(free_mode==2 && lean && !verify_hit(entry))continue;
        accept(candidate);
        if(armed)entry.watch_stamp.store(armed,std::memory_order_relaxed);
        return candidate.snapshot;
    }
    {
        // Measurement: which textures are converted again and again (dk338-cpu: conversions ~9 cpu-s of the stream workers). Every 4,096 misses
        // the ten most converted sources are logged with their shape and whether a candidate of the descriptor existed (a changed source).
        static std::mutex census_mutex;
        static std::map<std::pair<uint32_t,uint32_t>,std::array<uint32_t,4>> census;   // (address, bytes) -> count, width, height, with candidate
        static uint64_t misses=0;
        std::lock_guard census_lock(census_mutex);
        auto& row=census[{layout.address,uint32_t(layout.source_bytes)}];
        ++row[0];row[1]=layout.texture.width;row[2]=layout.texture.height;row[3]+=candidates.empty()?0u:1u;
        if((++misses&4095u)==0u) {
            std::vector<std::pair<std::pair<uint32_t,uint32_t>,std::array<uint32_t,4>>> top(census.begin(),census.end());
            std::sort(top.begin(),top.end(),[](const auto& a,const auto& b){return a.second[0]>b.second[0];});
            std::fprintf(stderr,"native texture census: %llu misses, %zu sources\n",(unsigned long long)misses,census.size());
            for(size_t i=0;i<top.size() && i<10;++i)
                std::fprintf(stderr,"native texture census: %08X %u bytes %ux%u converted %u (%u with an earlier copy)\n",top[i].first.first,
                             top[i].first.second,top[i].second[1],top[i].second[2],top[i].second[0],top[i].second[3]);
        }
    }
    last_prepare_missed=true;
    if(!decoded)decoded=layout;   // the miss's own copy: `layout` names a candidate's, released below
    const TitleTextureLayout& miss_layout=*decoded;
    candidates.clear();   // a miss: release them, or the eviction below could not take the oldest entry of this descriptor (the test holds three and expects it to go)
    if(lean) {
        // native_texture_source_free: the entry charges its normalized texels alone and keeps no source copy (mode 2 keeps one, uncharged).
        const auto rows=(miss_layout.texture.height+miss_layout.block_width-1)/miss_layout.block_width;
        size_t normalized=size_t(rows)*miss_layout.texture.row_bytes*miss_layout.texture.array_layers();
        for(const auto& mip:miss_layout.mips)normalized+=size_t((mip.height+miss_layout.block_width-1)/miss_layout.block_width)*
            size_t((mip.width+miss_layout.block_width-1)/miss_layout.block_width)*miss_layout.block_bytes;
        if(normalized>budget_ || miss_layout.source_bytes>64*1024*1024 || miss_layout.mip_source_bytes>64*1024*1024)
            throw Error(ErrorCode::backpressure,"Scene texture exceeds cache budget");
        {
            std::lock_guard lock(mutex_);
            for(auto i=cache_.begin();i!=cache_.end() &&
                (normalized>budget_-bytes_ || cache_.size()+reserved_>=entries_);) {
                if(i->use_count()==1){
                    if(const auto next=std::next(i);promote_marked_locked(i)) {if(next!=cache_.end())i=next;continue;}   // marked since placed: now the most recent (section 32); the last is retried
                    const size_t charged=(*i)->charged_size();
                    bytes_-=charged;
                    ++free_counters_.evicted;free_counters_.evicted_bytes+=charged;
                    if(const auto found=index_.find((*i)->fetch);found!=index_.end()) {
                        auto& entries=found->second;
                        entries.erase(std::remove(entries.begin(),entries.end(),i),entries.end());
                        if(entries.empty())index_.erase(found);
                    }
                    i=cache_.erase(i);
                } else ++i;
            }
            if(normalized>budget_-bytes_ || cache_.size()+reserved_>=entries_) {
                ++free_counters_.refused;
                throw Error(ErrorCode::backpressure,"Scene texture live ownership exceeds cache budget");
            }
            bytes_+=normalized;++reserved_;
        }
        std::shared_ptr<TitleTextureSnapshot> snapshot;
        try {
            snapshot=std::make_shared<TitleTextureSnapshot>();snapshot->fetch=fetch;snapshot->layout=miss_layout;
            // In place: the conversion reads guest memory directly. The sources were watched (armed) before anything here read them, so when
            // no byte of them was written by the end of the conversion, the texels are those of the bytes the hash was taken of.
            std::optional<TexturePacket> in_place;
            uint64_t in_place_hash=0,in_place_mip_hash=0;
            bool written_during=false;
            if(armed && watch) {
                const uint8_t* source=view(context,miss_layout.address,miss_layout.source_bytes);
                const uint8_t* mip=miss_layout.mip_source_bytes?view(context,miss_layout.mip_address,miss_layout.mip_source_bytes):nullptr;
                if(source && (!miss_layout.mip_source_bytes || mip)) {
                    if(guest_hash) {   // taken after the arm, by the candidates' check
                        in_place_hash=guest_hash->first;in_place_mip_hash=guest_hash->second;
                    } else {
                        in_place_hash=hash(source,miss_layout.source_bytes);
                        in_place_mip_hash=mip?hash(mip,miss_layout.mip_source_bytes):0;
                    }
                    TexturePacket converted=convert_title_texture(miss_layout,{source,size_t(miss_layout.source_bytes)},
                        mip?std::span<const uint8_t>(mip,size_t(miss_layout.mip_source_bytes)):std::span<const uint8_t>{});
                    if(watch->unwritten(miss_layout.address,uint32_t(miss_layout.source_bytes),armed) &&
                       (!miss_layout.mip_source_bytes || watch->unwritten(miss_layout.mip_address,uint32_t(miss_layout.mip_source_bytes),armed)))
                        in_place=std::move(converted);
                    else written_during=true;
                }
            }
            snapshot->watch_stamp.store(armed,std::memory_order_relaxed);   // its sources were read after the watch was armed
            if(free_mode==1 && in_place) {
                snapshot->texture=std::move(*in_place);
                snapshot->source_hash=in_place_hash;snapshot->mip_source_hash=in_place_mip_hash;snapshot->hashed=true;
            } else {
                thread_local std::vector<uint8_t> scratch,mip_scratch;
                std::vector<uint8_t> local,mip_local;
                const auto source=read_scratch(scratch,local,miss_layout.address,miss_layout.source_bytes,read,context);
                const auto mip=miss_layout.mip_source_bytes?read_scratch(mip_scratch,mip_local,miss_layout.mip_address,
                                                                          miss_layout.mip_source_bytes,read,context):std::span<const uint8_t>{};
                snapshot->source_hash=hash(source.data(),source.size());
                snapshot->mip_source_hash=mip.empty()?0:hash(mip.data(),mip.size());
                snapshot->hashed=true;
                snapshot->texture=convert_title_texture(miss_layout,source,mip);
                if(free_mode==2) {
                    snapshot->source.assign(source.begin(),source.end());   // kept to verify the hits against, uncharged
                    snapshot->mip_source.assign(mip.begin(),mip.end());
                    if(in_place) {
                        // The in-place conversion against this copy's, when both saw the same bytes (a write after the in-place check is not a
                        // difference).
                        const bool comparable=in_place_hash==snapshot->source_hash && in_place_mip_hash==snapshot->mip_source_hash;
                        const bool differ=comparable && !same_texels(*in_place,snapshot->texture);
                        std::lock_guard lock(mutex_);
                        if(comparable)++free_counters_.inplace_checked;
                        if(differ && ++free_counters_.inplace_differ<=8)
                            std::fprintf(stderr,"native texture source free: MISMATCH in-place %08X %llu bytes %ux%u\n",miss_layout.address,
                                         (unsigned long long)miss_layout.source_bytes,miss_layout.texture.width,miss_layout.texture.height);
                    }
                }
            }
            if(snapshot->texture.bytes().size()!=normalized)throw Error(ErrorCode::invalid_input,"Scene texture storage accounting");
            snapshot->charged=normalized;
            if(title_scene_fingerprints().load(std::memory_order_relaxed))snapshot->fingerprint=title_texture_fingerprint(snapshot->texture.bytes());
            std::lock_guard lock(mutex_);
            if(free_mode==1 && in_place)++free_counters_.inplace;
            else ++free_counters_.copied;
            if(written_during)++free_counters_.inplace_written;
        } catch(...) {
            std::lock_guard lock(mutex_);
            bytes_-=normalized;--reserved_;   // the reservation goes back; nothing was inserted
            throw;
        }
        std::lock_guard lock(mutex_);
        --reserved_;
        cache_.push_back(snapshot);index_[fetch].push_back(std::prev(cache_.end()));placed_locked(*snapshot);++misses_;
        if((++free_counters_.misses&4095u)==0u)source_free_log("every 4096 misses");
        return snapshot;
    }
    auto source=read_texture(miss_layout.address,miss_layout.source_bytes,read,context);
    auto mip_source=miss_layout.mip_source_bytes?read_texture(miss_layout.mip_address,miss_layout.mip_source_bytes,read,context):std::vector<uint8_t>{};
    const auto rows=(miss_layout.texture.height+miss_layout.block_width-1)/miss_layout.block_width;
    size_t normalized=size_t(rows)*miss_layout.texture.row_bytes*miss_layout.texture.array_layers();
    for(const auto& mip:miss_layout.mips)normalized+=size_t((mip.height+miss_layout.block_width-1)/miss_layout.block_width)*
        size_t((mip.width+miss_layout.block_width-1)/miss_layout.block_width)*miss_layout.block_bytes;
    const size_t size=source.size()+mip_source.size()+normalized;
    if(size>budget_)throw Error(ErrorCode::backpressure,"Scene texture exceeds cache budget");
    {
        // Make room and reserve it: the bytes and the entry are charged now, so a second thread's budget check sees them while this one converts.
        std::lock_guard lock(mutex_);
        for(auto i=cache_.begin();i!=cache_.end() &&
            (size>budget_-bytes_ || cache_.size()+reserved_>=entries_);) {
            if(i->use_count()==1){
                if(const auto next=std::next(i);promote_marked_locked(i)) {if(next!=cache_.end())i=next;continue;}   // marked since placed: now the most recent (section 32); the last is retried
                bytes_-=(*i)->charged_size();   // byte_size() unless native_texture_source_free made the entry
                if(const auto found=index_.find((*i)->fetch);found!=index_.end()) {
                    auto& entries=found->second;
                    entries.erase(std::remove(entries.begin(),entries.end(),i),entries.end());
                    if(entries.empty())index_.erase(found);
                }
                i=cache_.erase(i);
            } else ++i;
        }
        if(size>budget_-bytes_ || cache_.size()+reserved_>=entries_)
            throw Error(ErrorCode::backpressure,"Scene texture live ownership exceeds cache budget");
        bytes_+=size;++reserved_;
    }
    std::shared_ptr<TitleTextureSnapshot> snapshot;
    try {
        snapshot=std::make_shared<TitleTextureSnapshot>();snapshot->fetch=fetch;snapshot->layout=miss_layout;
        snapshot->source=std::move(source);snapshot->mip_source=std::move(mip_source);
        if(hash) {
            snapshot->source_hash=hash(snapshot->source.data(),snapshot->source.size());
            snapshot->mip_source_hash=snapshot->mip_source.empty()?0:hash(snapshot->mip_source.data(),snapshot->mip_source.size());
            snapshot->hashed=true;
        }
        snapshot->watch_stamp.store(armed,std::memory_order_relaxed);   // its sources were read after the watch was armed
        snapshot->texture=convert_title_texture(miss_layout,snapshot->source,snapshot->mip_source);
        if(snapshot->byte_size()!=size)throw Error(ErrorCode::invalid_input,"Scene texture storage accounting");
        // See title_scene_fingerprint.h: only the archive verifier and the prepare profile read it, and the byte-serial pass over every converted texture
        // was 14% of the conversion pool's CPU on the centre roam (ctr-prof2). The live scene path leaves it at zero.
        if(title_scene_fingerprints().load(std::memory_order_relaxed))snapshot->fingerprint=title_texture_fingerprint(snapshot->texture.bytes());
    } catch(...) {
        std::lock_guard lock(mutex_);
        bytes_-=size;--reserved_;   // the reservation goes back; nothing was inserted
        throw;
    }
    std::lock_guard lock(mutex_);
    --reserved_;
    cache_.push_back(snapshot);index_[fetch].push_back(std::prev(cache_.end()));placed_locked(*snapshot);++misses_;
    return snapshot;
}
uint64_t title_texture_fingerprint(std::span<const uint8_t> bytes) {
    uint64_t hash=1469598103934665603ull;
    for(uint8_t byte:bytes)hash=(hash^byte)*1099511628211ull;
    return hash;
}
TexturePacket consume_title_texture(const TitleTextureSnapshot& snapshot,const std::array<uint32_t,6>& fetch,
    ReadUiBytes read,void* context) {
    if(snapshot.fetch!=fetch)throw Error(ErrorCode::invalid_input,"Scene texture descriptor changed at consumption");
    if(read_texture(snapshot.layout.address,snapshot.layout.source_bytes,read,context)!=snapshot.source ||
       (snapshot.layout.mip_source_bytes && read_texture(snapshot.layout.mip_address,snapshot.layout.mip_source_bytes,read,context)!=snapshot.mip_source))
        throw Error(ErrorCode::invalid_input,"Scene texture source changed at consumption");
    return snapshot.texture;
}
}
