#include "native_renderer/title_texture.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <source_location>
#include <iostream>
using namespace thps::native_renderer;
int main() {
    int failures=0;
    auto check=[&](bool ok,std::source_location at=std::source_location::current()) {if(!ok){++failures;std::cout<<"check failed line "<<at.line()<<"\n";}};
    auto reject=[&](auto action,std::source_location at=std::source_location::current()) {try {action();++failures;std::cout<<"reject failed line "<<at.line()<<"\n";} catch(const Error&) {}};
    std::array<uint32_t,6> fetch{0x81024802,0x1052,(7u<<13)|7,1672u<<1,3,0xa00};
    auto layout=decode_title_texture(fetch);
    check(layout.source_bytes==288 && layout.offset_x==4 && layout.offset_y==0);
    std::vector<uint8_t> bytes(288,0xcd),expected;
    // Independent known addresses: x4/y0=256, x5/y0=264, x4/y1=272, x5/y1=280.
    for(unsigned i=0;i<32;++i) {bytes[256+(i^1)]=uint8_t(i);expected.push_back(uint8_t(i));}
    auto texture=convert_title_texture(layout,bytes);
    check(texture.rgba==expected && texture.row_bytes==16);
    struct Source {std::vector<uint8_t> bytes;int calls=0;} source{bytes};
    auto reader=[](void* context,uint32_t address,void* out,size_t size) {
        auto& s=*static_cast<Source*>(context);++s.calls;
        if(address!=0x1000 || size!=s.bytes.size()) return false;
        std::memcpy(out,s.bytes.data(),size);return true;
    };
    auto owned=copy_title_texture(fetch,reader,&source);
    source.bytes.assign(288,0);check(source.calls==1 && owned.rgba==expected);
    reject([&]{convert_title_texture(layout,std::span(bytes).first(287));});
    auto forged=layout;forged.offset_x=0xffffffff;reject([&]{convert_title_texture(forged,bytes);});
    forged=layout;forged.block_bytes=16;reject([&]{convert_title_texture(forged,bytes);});
    // Linear RGBA8 with padded 256-byte rows and every supported endian mode.
    for(unsigned endian=0;endian<4;++endian) {
        auto f=fetch;f[0]=0x00804802;f[1]=0x1006|(endian<<6);f[2]=(1u<<13)|1;f[5]=0x200;
        auto l=decode_title_texture(f);check(l.source_bytes==264 && l.texture.row_bytes==8);
        std::vector<uint8_t> raw(264,0xcc),wanted;
        const unsigned swaps[]={0,1,3,2};
        for(unsigned y=0;y<2;++y) for(unsigned x=0;x<8;++x) {
            raw[y*256+(x^swaps[endian])]=uint8_t(y*8+x);wanted.push_back(uint8_t(y*8+x));
        }
        check(convert_title_texture(l,raw).rgba==wanted);
    }
    // BC3 linear partial block dimensions retain complete encoded blocks.
    auto bc3=fetch;bc3[0]=0x01024802;bc3[1]=0x1014;bc3[2]=(4u<<13)|4;bc3[5]=0x200;
    auto b=decode_title_texture(bc3);check(b.source_bytes==544 && b.texture.row_bytes==32);
    std::vector<uint8_t> raw(544,0);raw[512]=73;
    check(convert_title_texture(b,raw).rgba[32]==73);
    auto dxn=bc3;dxn[1]=(dxn[1]&~63u)|49;
    auto n=decode_title_texture(dxn);
    check(n.texture.format==TexturePacket::Format::bc5_unorm && n.block_width==4 && n.block_bytes==16);
    auto depth=fetch;depth[0]=0x00804802;depth[1]=(depth[1]&~0xfffu)|23|(2u<<6);depth[2]=(1u<<13)|1;depth[5]=0x200;
    auto d=decode_title_texture(depth);
    check(d.texture.format==TexturePacket::Format::d24fs8_bits && d.block_width==1 && d.block_bytes==4 && d.texture.row_bytes==8);
    depth[5]|=1;check(decode_title_texture(depth).texture.format==TexturePacket::Format::d24fs8_bits);
    // Xenia converts k_24_8 with (n + (n >> 23)) / 2^24. A direct float
    // division by 16777215 incorrectly raises this exact quarter value by 1 ULP.
    auto unorm_depth=depth;unorm_depth[1]=(unorm_depth[1]&~63u)|22;
    unorm_depth[3]=(unorm_depth[3]&~(4095u<<1))|(2888u<<1);
    const auto unorm_layout=decode_title_texture(unorm_depth);
    std::vector<uint8_t> unorm_source(unorm_layout.source_bytes);
    unorm_source[1]=0x40; // swap32 source for packed D24S8 0x00400000.
    const auto unorm_texture=convert_title_texture(unorm_layout,unorm_source);
    uint32_t unorm_bits=0;std::memcpy(&unorm_bits,unorm_texture.rgba.data(),4);
    check(unorm_bits==0x3e800000u);
    auto wide=fetch;wide[2]=(3u<<13)|31;
    auto w=decode_title_texture(wide);check(w.offset_x==0 && w.offset_y==4);
    auto mipmapped=fetch;mipmapped[4]=0x103;
    check(decode_title_texture(mipmapped).source_bytes==layout.source_bytes);
    // Reblue learning: levels 1..N live under the separate mip address, and
    // <=16-texel levels share one packed tail. Retain every normalized level.
    std::array<uint32_t,6> mipped{0x80800002,0x1012,(63u<<13)|63,
        (1672u<<1)|(1u<<21)|(1u<<23),6u<<6,0x00300a00};
    auto ml=decode_title_texture(mipped);
    check(ml.mip_address==0x00300000 && ml.mips.size()==6 && ml.mips[0].width==32 &&
        ml.mips[1].width==16 && ml.mips[1].source_offset==ml.mips.back().source_offset &&
        ml.mip_source_bytes>0 && ml.texture.mip_filter==TexturePacket::Filter::linear);
    std::vector<uint8_t> mbase(ml.source_bytes,0x31),mchain(ml.mip_source_bytes,0x72);
    auto mt=convert_title_texture(ml,mbase,mchain);
    check(mt.mips.size()==6 && mt.mips[0]==TexturePacket::MipLevel{32,32,64,2048} &&
        mt.mips.back().width==1 && mt.rgba.size()==2744 && mt.rgba[2048]==0x72);
    // SDK default 3 forces 4x for this DE49-style trilinear mip chain.
    auto linear_mipped=mipped;linear_mipped[3]|=1u<<19;
    auto overridden=mt;
    apply_title_texture_anisotropy_override(overridden,linear_mipped,3);
    check(overridden.max_anisotropy==4 && overridden.mip_filter==TexturePacket::Filter::linear);
    auto disabled=mt;
    apply_title_texture_anisotropy_override(disabled,linear_mipped,0);
    check(disabled.max_anisotropy==1 && disabled.mip_filter==mt.mip_filter);
    auto preserved=mt;
    apply_title_texture_anisotropy_override(preserved,linear_mipped,-1);
    check(preserved.max_anisotropy==mt.max_anisotropy);
    auto unsupported_filter=mt;
    apply_title_texture_anisotropy_override(unsupported_filter,mipped,3);
    check(unsupported_filter.max_anisotropy==mt.max_anisotropy);
    auto no_mips=mt;no_mips.mips.clear();
    apply_title_texture_anisotropy_override(no_mips,linear_mipped,3);
    check(no_mips.max_anisotropy==mt.max_anisotropy);
    reject([&]{convert_title_texture(ml,mbase,std::span(mchain).first(mchain.size()-1));});
    // Captured 64x64 BC5 fetch: mip 1's used blocks end within the first 4 KiB,
    // but its 32x32-block guest slice reserves 16 KiB before the packed tail.
    const std::array<uint32_t,6> normal_fetch{0x81000002,0x138FB071,0x0007E03F,
        0x06A80D10,0x00000D43,0x138FFA00};
    const auto normal_layout=decode_title_texture(normal_fetch);
    check(normal_layout.mips.size()==5 && normal_layout.mips[0].source_offset==0 &&
          normal_layout.mips[1].source_offset==16384 &&
          normal_layout.mips.back().source_offset==16384 &&
          normal_layout.mips.back().offset_y==2);
    std::vector<uint8_t> normal_base(normal_layout.source_bytes);
    std::vector<uint8_t> normal_chain(normal_layout.mip_source_bytes,0);
    // Tiled block (0, 2) is 1024 bytes into the packed tail. Endian 1 swaps
    // adjacent bytes within the BC5 block during normalization.
    for(unsigned i=0;i<16;++i)normal_chain[16384+1024+(i^1)]=uint8_t(0x80+i);
    const auto normal_texture=convert_title_texture(normal_layout,normal_base,normal_chain);
    const auto last=normal_texture.mips.back().offset;
    for(unsigned i=0;i<16;++i)check(normal_texture.rgba[last+i]==uint8_t(0x80+i));
    // Captured title atmosphere map requests 4x anisotropy and both anisotropic walks.
    const std::array<uint32_t,6> atmosphere{0x84000002,0x0d074054,0x001fe1ff,0x06a80d10,0x0c03,0x0a00};
    const auto atmosphere_layout=decode_title_texture(atmosphere);
    check(atmosphere_layout.texture.format==TexturePacket::Format::bc3_rgba &&
          atmosphere_layout.texture.min_filter==TexturePacket::Filter::linear &&
          atmosphere_layout.texture.mag_filter==TexturePacket::Filter::linear &&
          atmosphere_layout.texture.max_anisotropy==4);
    auto isotropic=atmosphere;isotropic[3]&=~(7u<<25);
    check(decode_title_texture(isotropic).texture.max_anisotropy==1);
    // Resolved postfx surfaces use the BGRA component map and are normalized
    // to the renderer's RGBA byte contract.
    const std::array<uint32_t,6> postfx{0x88424802,0x070a6086,0x0048e40f,0x00880c14,1,0x0200};
    auto postfx_layout=decode_title_texture(postfx);check(postfx_layout.bgra);
    std::vector<uint8_t> postfx_source(postfx_layout.source_bytes);
    postfx_source[0]=1;postfx_source[1]=2;postfx_source[2]=3;postfx_source[3]=4;
    auto postfx_texture=convert_title_texture(postfx_layout,postfx_source);
    check(postfx_texture.rgba[0]==2 && postfx_texture.rgba[1]==3 &&
          postfx_texture.rgba[2]==4 && postfx_texture.rgba[3]==1);
    // Order 158 samples the full-resolution color resolve through B,G,R,1.
    const std::array<uint32_t,6> postfx_color{0x88424802,0x06085006,0x0048e40f,0x00a81414,3,0x0200};
    auto color_layout=decode_title_texture(postfx_color);
    check(color_layout.bgra && color_layout.opaque_alpha);
    std::vector<uint8_t> color_source(color_layout.source_bytes);
    color_source[0]=1;color_source[1]=2;color_source[2]=3;color_source[3]=4;
    auto color_texture=convert_title_texture(color_layout,color_source);
    check(color_texture.rgba[0]==3 && color_texture.rgba[1]==2 &&
          color_texture.rgba[2]==1 && color_texture.rgba[3]==255);
    for(auto word:{0u,1u,3u,4u,5u}) {
        auto bad=fetch;
        if(word==0) bad[0]|=4;else if(word==1) bad[1]=(bad[1]&~63u)|63;
        else if(word==3) bad[3]^=2;else if(word==4) bad[4]|=4;else bad[5]|=4;
        reject([&]{decode_title_texture(bad);});
    }
    reject([&]{copy_title_texture(fetch,nullptr,nullptr);});
    auto throwing=[](void*,uint32_t,void*,size_t)->bool {throw 1;};
    reject([&]{copy_title_texture(fetch,throwing,nullptr);});
    // Immutable snapshots are reused only after a full fresh read. Padding
    // changes are significant even when normalized pixels happen to match.
    source.bytes=bytes;source.calls=0;
    TitleTextureCache cache(960,3); // three 288-byte sources + 32-byte images
    auto first=cache.prepare(fetch,reader,&source);
    auto again=cache.prepare(fetch,reader,&source);
    check(first==again && source.calls==2 && cache.bytes()==320 && cache.hits()==1);
    check(consume_title_texture(*first,fetch,reader,&source).rgba==expected);
    source.bytes[0]^=1;
    reject([&]{consume_title_texture(*first,fetch,reader,&source);});
    auto padding=cache.prepare(fetch,reader,&source);
    check(padding!=first && padding->texture.rgba==first->texture.rgba && cache.bytes()==640);
    source.bytes[257]^=7;
    auto changed=cache.prepare(fetch,reader,&source);
    check(changed!=padding && changed->texture.rgba!=expected && first->texture.rgba==expected);
    auto copied=changed->texture;copied.rgba[0]^=13;
    check(copied.rgba!=changed->texture.rgba);
    source.bytes[257]^=8;
    reject([&]{cache.prepare(fetch,reader,&source);}); // all three versions held
    check(cache.bytes()==960 && cache.misses()==3 && first->texture.rgba==expected);
    again.reset();first.reset();
    auto latest=cache.prepare(fetch,reader,&source);
    check(cache.bytes()==960 && cache.misses()==4 && latest!=changed);
    auto descriptor=fetch;descriptor[4]^=0x100;
    reject([&]{consume_title_texture(*latest,descriptor,reader,&source);});
    // Descriptor-only mutation still needs a distinct version, even though its
    // mip-zero bytes normalize identically.
    padding.reset();
    auto mip_version=cache.prepare(descriptor,reader,&source);
    check(mip_version!=latest && mip_version->texture.rgba==latest->texture.rgba);
    // touch (native_engine_mesh_carry & 4): a touched entry is the most recently used, so the eviction takes the other one.
    for(const bool touched:{true,false}) {
        const auto saved=source.bytes;
        TitleTextureCache small(960,2);
        auto a=small.prepare(fetch,reader,&source);
        auto b=small.prepare(descriptor,reader,&source);
        check(!small.touch(fetch,b.get()) && !small.touch(descriptor,a.get()));   // another descriptor's entry is not this one
        const auto* a_at=a.get();
        a.reset();b.reset();
        if(touched)check(small.touch(fetch,a_at));
        source.bytes[0]^=1;
        auto c=small.prepare(fetch,reader,&source);   // a miss: the least recently used unreferenced entry goes
        source.bytes=saved;
        const uint64_t hits=small.hits();
        auto again_a=small.prepare(fetch,reader,&source);(void)again_a;(void)c;
        check(touched?small.hits()==hits+1:small.hits()==hits);
    }
    // mark_used (section 32): the same outcome as touch, as a stamp the eviction reads - a marked entry is moved to the most recent end
    // when the eviction reaches it, and the other goes.
    for(const bool marked:{true,false}) {
        const auto saved=source.bytes;
        TitleTextureCache small(960,2);
        auto a=small.prepare(fetch,reader,&source);
        auto b=small.prepare(descriptor,reader,&source);
        const auto* a_at=a.get();
        a.reset();b.reset();
        if(marked)small.mark_used(*a_at);
        source.bytes[0]^=1;
        auto c=small.prepare(fetch,reader,&source);
        source.bytes=saved;
        const uint64_t hits=small.hits();
        auto again_a=small.prepare(fetch,reader,&source);(void)again_a;(void)c;
        check(marked?small.hits()==hits+1 && small.marked_promotions()==1:small.hits()==hits && small.marked_promotions()==0);
    }
    {
        // A marked entry that is the last one the eviction reaches is promoted, then taken (not a refusal); a use after the mark (a hit
        // places it again) leaves nothing to promote.
        TitleTextureCache one(960,1);
        auto a=one.prepare(fetch,reader,&source);
        const auto* a_at=a.get();
        a.reset();
        one.mark_used(*a_at);
        auto d=one.prepare(descriptor,reader,&source);
        check(d && one.marked_promotions()==1 && one.misses()==2);
        TitleTextureCache two(960,2);
        auto x=two.prepare(fetch,reader,&source);
        auto y=two.prepare(descriptor,reader,&source);
        two.mark_used(*x);
        check(two.prepare(fetch,reader,&source)==x);   // a hit after the mark: placed since
        const auto* x_at=x.get();
        x.reset();y.reset();(void)x_at;
        const auto saved=source.bytes;
        source.bytes[0]^=1;
        auto z=two.prepare(fetch,reader,&source);   // y is the least recent now (x was hit after it): y goes, x stays
        source.bytes=saved;
        check(two.marked_promotions()==0 && two.prepare(fetch,reader,&source).get()==x_at);(void)z;
    }
    reject([&]{cache.prepare(fetch,nullptr,&source);});
    reject([&]{cache.prepare(fetch,throwing,&source);});
    auto failed_reader=[](void*,uint32_t,void*,size_t){return false;};
    reject([&]{consume_title_texture(*latest,fetch,failed_reader,nullptr);});
    reject([&]{TitleTextureCache tiny(319);tiny.prepare(fetch,reader,&source);});
    reject([&]{TitleTextureCache zero(0);});
    reject([&]{TitleTextureCache huge(size_t(1024)*1024*1024+1);});   // the cap since c4fa1d10c (native_texture_cache_mb)
    reject([&]{TitleTextureCache zero_entries(320,0);});
    check(title_texture_fingerprint({})==1469598103934665603ull);
    check(latest->fingerprint==title_texture_fingerprint(latest->texture.rgba));
    // Cache destruction does not invalidate outstanding CPU input ownership.
    std::shared_ptr<const TitleTextureSnapshot> survivor;
    {TitleTextureCache short_lived;survivor=short_lived.prepare(fetch,reader,&source);}
    check(consume_title_texture(*survivor,fetch,reader,&source).rgba==latest->texture.rgba);
    // Six-face storage uses 4 KiB subresource alignment even for linear or
    // packed mip-zero images. Each face/block/endian lane has distinct bytes.
    for(unsigned format:{6u,18u,20u,49u})for(unsigned tiled:{0u,1u})
    for(unsigned size:{8u,32u})for(unsigned endian=0;endian<4;++endian) {
        const unsigned block_width=format==6?1:4,block_bytes=format==6?4:format==18?8:16;
        const unsigned rows=size/block_width,row=size/block_width*block_bytes;
        // RGBA linear rows require 256-byte pitch; compressed rows already fit.
        const unsigned pitch=(format==6 && !tiled)?64:32;
        const unsigned stride=((pitch/block_width+31)/32*32*block_bytes*32+4095)/4096*4096;
        std::array<uint32_t,6> cube{(tiled<<31)|((pitch/32)<<22)|0x24802,
            0x1000|format|(endian<<6),5u<<26|(size-1)<<13|(size-1),1672u<<1,3,0xe00};
        auto l=decode_title_texture(cube);
        check(l.texture.dimension==TexturePacket::Dimension::cube && l.texture.array_layers()==6 &&
            l.texture.row_bytes==row && l.face_stride_bytes==stride && l.source_bytes>5*stride && l.source_bytes<=6*stride);
        std::vector<uint8_t> input(l.source_bytes),wanted(size_t(row)*rows*6);
        const unsigned swaps[]={0,1,3,2};
        for(unsigned face=0;face<6;++face) {
            for(size_t i=face*stride;i<std::min(input.size(),size_t(face+1)*stride);++i)
                input[i]=uint8_t(face*32+((i%block_bytes)^swaps[endian]));
            for(unsigned i=0;i<row*rows;++i)wanted[face*row*rows+i]=uint8_t(face*32+i%block_bytes);
        }
        check(convert_title_texture(l,input).rgba==wanted);
        auto broken=l;broken.face_stride_bytes+=4096;
        reject([&]{convert_title_texture(broken,input);});
        reject([&]{convert_title_texture(l,std::span(input).first(input.size()-1));});
    }
    // Owner V1170 frame1060 orders558/559, tf3: square tiled BGRA8, six
    // 32x32 faces, swap32, linear filtering. Descriptor facts only.
    const std::array<uint32_t,6> cube_fetch{0x80424802,0x15bca086,0x1403e01f,0x01280c14,0x103,0x15bd6e00};
    auto cube_layout=decode_title_texture(cube_fetch);
    check(cube_layout.texture.width==32 && cube_layout.texture.height==32 && cube_layout.bgra &&
        cube_layout.face_stride_bytes==4096 && cube_layout.source_bytes==24576);
    // Owner V1289 frame1120 orders603/604, tf2: the title leaves cube U/V
    // address modes at repeat. Cube sampling ignores those 2D wrap modes.
    const std::array<uint32_t,6> repeat_cube_fetch{0x80400002,0x111b5086,0x1401e00f,0x00a80c14,0x3,0xe00};
    const auto repeat_cube=decode_title_texture(repeat_cube_fetch);
    check(repeat_cube.texture.dimension==TexturePacket::Dimension::cube && repeat_cube.texture.width==16 &&
        repeat_cube.texture.height==16 && repeat_cube.texture.address_u==TexturePacket::Address::clamp &&
        repeat_cube.texture.address_v==TexturePacket::Address::clamp);
    std::vector<uint8_t> cube_source(cube_layout.source_bytes,3);
    auto cube_read=[](void* data,uint32_t address,void* out,size_t size) {
        auto& bytes=*static_cast<std::vector<uint8_t>*>(data);
        if(address!=0x15bca000 || size!=bytes.size())return false;
        std::memcpy(out,bytes.data(),size);return true;
    };
    TitleTextureCache cubes(98304,2);
    auto cube_first=cubes.prepare(cube_fetch,cube_read,&cube_source);
    check(cubes.bytes()==49152 && cube_first==cubes.prepare(cube_fetch,cube_read,&cube_source));
    cube_source[5*4096]^=31;
    reject([&]{consume_title_texture(*cube_first,cube_fetch,cube_read,&cube_source);});
    auto cube_second=cubes.prepare(cube_fetch,cube_read,&cube_source);
    check(cubes.bytes()==98304 && cube_second!=cube_first && cube_first->texture.rgba.back()==3 &&
        cube_second->texture.rgba[5*4096+3]!=3);
    cube_source[4*4096]^=17;
    reject([&]{cubes.prepare(cube_fetch,cube_read,&cube_source);});
    check(cubes.bytes()==98304 && cube_first->texture.rgba[4*4096]==3);
    for(unsigned change=0;change<8;++change) {
        auto bad=cube_fetch;
        switch(change) {
        case 0:bad[2]-=1u<<26;break; // five faces
        case 1:bad[2]-=1;break; // non-square
        case 2:bad[1]|=0x400;break; // stacked
        case 3:bad[0]&=~(7u<<16);break; // ignored cube W edge mode
        case 4:bad[0]&=~(7u<<10);break; // ignored cube U edge mode
        case 5:bad[5]&=~(3u<<9);break; // 1D
        case 6:bad[1]=0x1ffff086;break; // last face outside physical memory
        case 7:bad[0]=0xa0024802;bad[2]=5u<<26|4095u<<13|4095;break; // total face budget
        }
        if(change==3||change==4) {
            const auto accepted=decode_title_texture(bad);
            check(accepted.texture.address_u==TexturePacket::Address::clamp&&accepted.texture.address_v==TexturePacket::Address::clamp);
            continue;
        }
        reject([&]{decode_title_texture(bad);});
    }
#define CHK(x) do{if(!(x)){++failures;std::cout<<"source-free check failed line "<<__LINE__<<" mode "<<mode<<"\n";}}while(0)
    // native_texture_source_free: entries keep no source copy (mode 1) and charge only their 32 normalized bytes; hits are found by the watch
    // or the hash, a miss under an armed watch converts in place, and a write during or before a lookup is never a hit.
    {
        static std::vector<uint8_t>* guest=nullptr;
        static uint64_t clock=1,last_write=0;
        const TextureSourceWatch watch{
            [](uint32_t,uint32_t)->uint64_t {return ++clock;},
            [](uint32_t,uint32_t,uint64_t stamp) {return last_write<=stamp;}};
        auto view=[](void*,uint32_t address,size_t size)->const uint8_t* {
            return address==0x1000 && guest && size==guest->size()?guest->data():nullptr;
        };
        title_texture_source_hash().store([](const uint8_t* p,size_t n) {
            uint64_t h=1469598103934665603ull;for(size_t i=0;i<n;++i)h=(h^p[i])*1099511628211ull;return h;});
        for(uint32_t mode:{1u,2u}) {
            source.bytes=bytes;source.calls=0;guest=&source.bytes;last_write=0;
            title_texture_source_watch().store(&watch);
            TitleTextureCache lean(64,8);lean.set_source_free(mode);
            auto a=lean.prepare(fetch,reader,&source,view);
            CHK(a->texture.rgba==expected && a->hashed && lean.bytes()==32 && a->charged==32);
            CHK(mode==1?(a->source.empty() && source.calls==0):(a->source==source.bytes && source.calls==1));
            const int calls=source.calls;
            auto b=lean.prepare(fetch,reader,&source,view);   // watched and unwritten
            CHK(b==a && source.calls==calls && lean.hits()==1);   // mode 2 compares through the view
            last_write=++clock;   // written, same bytes: the hash finds it
            CHK(lean.prepare(fetch,reader,&source,view)==a && lean.hits()==2);
            source.bytes[0]^=1;last_write=++clock;   // padding changed: a new version
            auto c=lean.prepare(fetch,reader,&source,view);
            CHK(c!=a && c->texture.rgba==expected && lean.bytes()==64 && lean.misses()==2);
            source.bytes[257]^=7;last_write=++clock;
            {const int f0=failures;reject([&]{lean.prepare(fetch,reader,&source,view);});if(failures!=f0)std::cout<<"reject failed line "<<__LINE__<<" mode "<<mode<<"\n";}   // both versions held: 64 bytes live
            a.reset();b.reset();
            auto d=lean.prepare(fetch,reader,&source,view);   // evicts the unreferenced first version
            CHK(d!=c && d->texture.rgba!=expected && lean.bytes()==64 && lean.misses()==3);
            // No watch: a miss converts from a copy; a hit is found by the hash alone.
            title_texture_source_watch().store(nullptr);
            source.bytes[257]^=7;source.bytes[1]^=1;last_write=++clock;   // a fourth version (padding only): the watchless miss
            c.reset();d.reset();
            const int before=source.calls;
            auto e=lean.prepare(fetch,reader,&source,view);
            CHK(e->texture.rgba==expected && source.calls==before+1 && e->watch_stamp.load(std::memory_order_relaxed)==0);
            CHK(lean.prepare(fetch,reader,&source,view)==e);
            // A write the watch did not see: mode 1 trusts the watch as today's path does; mode 2's compare finds it and converts afresh.
            title_texture_source_watch().store(&watch);
            auto f=lean.prepare(fetch,reader,&source,view);   // a hash hit, now watched
            source.bytes[257]^=7;
            auto g=lean.prepare(fetch,reader,&source,view);
            CHK(f==e && (mode==1?g==f:(g!=f && g->texture.rgba!=expected)));
        }
        // rehit (native_engine_mesh_carry & 4, section 32): prepare()'s watch hit for one entry, without the lookup.
        for(uint32_t mode:{1u,2u}) {
            source.bytes=bytes;source.calls=0;guest=&source.bytes;last_write=0;
            title_texture_source_watch().store(&watch);
            TitleTextureCache lean(64,8);lean.set_source_free(mode);
            auto a=lean.prepare(fetch,reader,&source,view);
            const uint64_t h=lean.hits();
            if(mode==2) {CHK(!lean.rehit(fetch,a.get(),true) && lean.hits()==h);continue;}   // mode 2 verifies each hit: prepare() decides
            CHK(lean.rehit(fetch,a.get(),true) && lean.hits()==h+1);
            CHK(!lean.rehit(fetch,a.get(),false) && !lean.rehit(descriptor,a.get(),true) && !lean.rehit(fetch,nullptr,true));
            last_write=++clock;   // written since its stamp: prepare() would hash it, so no watch hit
            CHK(!lean.rehit(fetch,a.get(),true) && lean.hits()==h+1);
            CHK(lean.prepare(fetch,reader,&source,view)==a);   // the hash finds it and stamps it again
            CHK(lean.rehit(fetch,a.get(),true));
            source.bytes[0]^=1;last_write=++clock;
            auto b=lean.prepare(fetch,reader,&source,view);   // a new version, the newest candidate
            CHK(b!=a && !lean.rehit(fetch,a.get(),true) && lean.rehit(fetch,b.get(),true));
            title_texture_source_watch().store(nullptr);
            CHK(!lean.rehit(fetch,b.get(),true));   // no watch: prepare() decides
        }
        title_texture_source_watch().store(nullptr);
        title_texture_source_hash().store(nullptr);
        guest=nullptr;
    }
#undef CHK
    std::cout<<"title texture failures="<<failures<<'\n';return failures?1:0;
}
