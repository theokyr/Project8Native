// CPU-only saved-input stage profiler. No renderer/session/window is created.
// Usage: frame.ntf original-scene-inputs witnesses.thp8scene1 consume.txt
//        scene-sources native-shaders fallback-shaders existing-empty-output-dir [0|1]
// The optional flag controls stage clocks only; all rebuilding/checks still run.
// consume.txt: THP8CONSUME1 <frame> <count>\n followed by seven decimal columns:
// order consumed_mask reads base_source_bytes unavailable_mask asset_mask shader_loads.
// Derive both witness tables from the independently retained join receipts.
#include "title_scene_archive_verify.h"
#include "title_frame_archive.h"
#include "title_scene_packet.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace thps::native_renderer;
namespace {
using Clock=std::chrono::steady_clock;
void require(bool ok,std::string_view message) {
    if(!ok)throw std::runtime_error(std::string(message));
}
uint64_t ns(Clock::duration duration) {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
}
void deadline(Clock::time_point limit) {
    require(Clock::now()<limit,"CPU preparation profiler deadline expired");
}
template<class Function> void timed(bool enabled,uint64_t& total,Function&& function) {
    if(!enabled){function();return;}
    const auto begin=Clock::now();function();total+=ns(Clock::now()-begin);
}
std::string quoted(std::string_view value) {
    constexpr char hex[]="0123456789abcdef";std::string out="\"";
    for(unsigned char c:value) {
        if(c=='\"' || c=='\\'){out+='\\';out+=char(c);}
        else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}
        else out+=char(c);
    }
    return out+'\"';
}
std::vector<uint64_t> numbers(std::string_view text,size_t count) {
    std::istringstream input{std::string(text)};std::vector<uint64_t> values;std::string word;
    while(input>>word) {
        require(values.size()<count,"Witness has extra fields");uint64_t value=0;
        const auto parsed=std::from_chars(word.data(),word.data()+word.size(),value,10);
        require(!word.empty() && word.front()>='0' && word.front()<='9' &&
            parsed.ec==std::errc{} && parsed.ptr==word.data()+word.size(),"Witness is not unsigned decimal");
        values.push_back(value);
    }
    require(values.size()==count,"Witness has missing fields");return values;
}
struct Table {
    uint64_t frame=0;
    std::vector<std::vector<uint64_t>> rows;
};
Table table(const std::filesystem::path& path,std::string_view magic,size_t columns) {
    require(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path)<=4*1024*1024,
        "Witness file type/size bound");
    std::ifstream input(path);require(bool(input),"Cannot open witness");std::string line;
    require(bool(std::getline(input,line)) && line.starts_with(std::string(magic)+' '),"Witness schema");
    const auto header=numbers(std::string_view(line).substr(magic.size()+1),2);
    require(header[0] && header[1] && header[1]<=4096,"Witness frame/count bound");
    Table result{header[0],{}};result.rows.reserve(header[1]);
    for(uint64_t i=0;i<header[1];++i) {
        require(bool(std::getline(input,line)) && !input.eof(),"Witness row is truncated or lacks newline");
        result.rows.push_back(numbers(line,columns));
    }
    require(input.peek()==std::char_traits<char>::eof(),"Witness has trailing rows");
    require(input.eof(),"Witness read failed");return result;
}
struct Consumption {
    uint64_t order=0,reads=0,base_bytes=0,shader_loads=0;
    uint32_t mask=0,unavailable=0,assets=0;
};
struct Witnesses {
    uint64_t frame=0;
    std::vector<TitleSceneArchiveWitness> scene;
    std::vector<Consumption> consume;
};
Witnesses read_witnesses(const std::filesystem::path& scene_path,const std::filesystem::path& consume_path) {
    const auto scene=table(scene_path,"THP8SCENE1",19),consume=table(consume_path,"THP8CONSUME1",7);
    require(scene.frame==consume.frame && scene.rows.size()==consume.rows.size(),"Witness tables disagree");
    Witnesses result;result.frame=scene.frame;uint64_t previous=0,previous_call=0;
    std::set<uint32_t> tokens;
    for(size_t i=0;i<scene.rows.size();++i) {
        const auto& r=scene.rows[i];const auto& c=consume.rows[i];
        for(auto index:{1,2,3,8,9,10,11,12,13})require(r[index]<=UINT32_MAX,"Scene witness overflow");
        require(r[0]>previous && r[0]<=4096 && r[5]==r[0] && r[4]>previous_call &&
            r[1] && r[2] && tokens.insert(uint32_t(r[1])).second && r[8]<=3 && r[9]<=1 &&
            (r[9]?(r[8]==0):(r[8]!=0)),"Scene witness identity/order/outcome");
        previous=r[0];previous_call=r[4];
        result.scene.push_back({r[0],uint32_t(r[1]),{uint32_t(r[2]),uint32_t(r[3])},r[4],r[5],r[6],r[7],
            uint32_t(r[8]),uint32_t(r[9]),uint32_t(r[10]),uint32_t(r[11]),uint32_t(r[12]),uint32_t(r[13]),
            r[14],r[15],r[16],r[17],r[18]});
        require(result.scene.back().cpu_frame==result.scene.front().cpu_frame,"Witness spans CPU frames");
        require(c[0]==r[0] && c[1]<=0x3fff && c[4]<=0x3fff && c[5]<=0x3fff && c[2]<=64 && c[6]==2,
            "Consumption witness identity/mask/load bound");
        const auto slots=uint64_t(std::popcount(uint32_t(c[1])));
        // A repeated single slot is unambiguous (V2049 order224 reads slot0 twice).
        // A multi-slot receipt has no per-slot multiplicity, so reject ambiguity.
        require((!slots && !c[2] && !c[3]) || (slots==1 && c[2]>=1) || (slots>1 && c[2]==slots),
            "Consumption receipt has ambiguous per-slot read multiplicity");
        require(!(c[1]&~c[5]) && !(c[1]&c[4]),"Consumption receipt uses unavailable/unprepared slots");
        result.consume.push_back({c[0],c[2],c[3],c[6],uint32_t(c[1]),uint32_t(c[4]),uint32_t(c[5])});
    }
    return result;
}
bool same_bytes(std::span<const uint8_t> a,std::span<const uint8_t> b) {
    return a.size()==b.size() && (a.empty() || std::memcmp(a.data(),b.data(),a.size())==0);
}
template<class T> bool same_values(const std::vector<T>& a,const std::vector<T>& b) {
    return a.size()==b.size() && (a.empty() || std::memcmp(a.data(),b.data(),a.size()*sizeof(T))==0);
}
bool same_texture(const TexturePacket& a,const TexturePacket& b) {
    return std::tie(a.width,a.height,a.row_bytes,a.format,a.dimension,a.min_filter,a.mag_filter,a.mip_filter,
        a.max_anisotropy,a.mips,a.address_u,a.address_v)==
        std::tie(b.width,b.height,b.row_bytes,b.format,b.dimension,b.min_filter,b.mag_filter,b.mip_filter,
        b.max_anisotropy,b.mips,b.address_u,b.address_v) && same_bytes(a.bytes(),b.bytes());
}
bool same_layout(const TitleTextureLayout& a,const TitleTextureLayout& b) {
    if(!same_texture(a.texture,b.texture) ||
       std::tie(a.address,a.mip_address,a.pitch_blocks,a.block_width,a.block_bytes,a.offset_x,a.offset_y,a.endian,
           a.tiled,a.bgra,a.opaque_alpha,a.source_bytes,a.face_stride_bytes,a.mip_source_bytes)!=
       std::tie(b.address,b.mip_address,b.pitch_blocks,b.block_width,b.block_bytes,b.offset_x,b.offset_y,b.endian,
           b.tiled,b.bgra,b.opaque_alpha,b.source_bytes,b.face_stride_bytes,b.mip_source_bytes) || a.mips.size()!=b.mips.size())return false;
    for(size_t i=0;i<a.mips.size();++i) {
        const auto& x=a.mips[i];const auto& y=b.mips[i];
        if(std::tie(x.width,x.height,x.pitch_blocks,x.offset_x,x.offset_y,x.source_offset,x.source_bytes)!=
           std::tie(y.width,y.height,y.pitch_blocks,y.offset_x,y.offset_y,y.source_offset,y.source_bytes))return false;
    }
    return true;
}
bool same_snapshot(const TitleTextureSnapshot& a,const TitleTextureSnapshot& b) {
    return a.fetch==b.fetch && a.fingerprint==b.fingerprint && same_layout(a.layout,b.layout) &&
        a.source==b.source && a.mip_source==b.mip_source && same_texture(a.texture,b.texture);
}
bool same_shader(const ShaderArtifact& a,const ShaderArtifact& b) {
    if(a.source_hash!=b.source_hash || a.source_words!=b.source_words || a.spirv!=b.spirv ||
        a.specialization.size()!=b.specialization.size())return false;
    for(size_t i=0;i<a.specialization.size();++i)
        if(a.specialization[i].id!=b.specialization[i].id || a.specialization[i].value!=b.specialization[i].value)return false;
    return true;
}
bool same_pair(const TitleSceneShaderPair& a,const TitleSceneShaderPair& b) {
    return a.vertex_file==b.vertex_file && a.pixel_file==b.pixel_file && a.asset_mask==b.asset_mask &&
        a.optional_asset_mask==b.optional_asset_mask && same_shader(a.vertex,b.vertex) && same_shader(a.pixel,b.pixel) &&
        same_shader(a.pixel_fetch0_unsigned,b.pixel_fetch0_unsigned);
}
bool same_indices(const TitleSceneIndices& a,const TitleSceneIndices& b) {
    return std::tie(a.primitive,a.element_bytes,a.endian,a.reset_register,a.raster_control,a.index_offset,a.min_index,
        a.max_index,a.restart_count,a.source,a.triangles,a.fingerprint)==
        std::tie(b.primitive,b.element_bytes,b.endian,b.reset_register,b.raster_control,b.index_offset,b.min_index,
        b.max_index,b.restart_count,b.source,b.triangles,b.fingerprint);
}
bool same_positions(const TitleScenePositions& a,const TitleScenePositions& b) {
    return a.declaration==b.declaration && a.endian==b.endian && a.stride==b.stride &&
        a.fingerprint==b.fingerprint && same_values(a.values,b.values);
}
bool same_attributes(const TitleSceneAttributes& a,const TitleSceneAttributes& b) {
    if(a.strides!=b.strides || a.counts!=b.counts || a.fingerprint!=b.fingerprint || a.fields.size()!=b.fields.size())return false;
    for(size_t i=0;i<a.fields.size();++i) {
        const auto& x=a.fields[i];const auto& y=b.fields[i];
        if(x.declaration!=y.declaration || x.endian!=y.endian || !same_values(x.values,y.values))return false;
    }
    return true;
}
struct Reads {uint64_t calls=0,bytes=0,base_calls=0,base_bytes=0,mip_calls=0,mip_bytes=0;};
struct Memory {
    const TitleTextureSnapshot& snapshot;
    Reads& counts;
    static bool read(void* opaque,uint32_t address,void* output,size_t size) {
        auto& memory=*static_cast<Memory*>(opaque);const auto& s=memory.snapshot;
        const bool base=address==s.layout.address && size==s.source.size();
        const bool mip=address==s.layout.mip_address && size==s.mip_source.size() && !s.mip_source.empty();
        if(!size || (!base && !mip) || uint64_t(address)+size>0x20000000)return false;
        // A request cannot distinguish overlapping equal-size ranges. Refuse
        // contradictory evidence instead of silently choosing one payload.
        if(base && mip && s.source!=s.mip_source)return false;
        const auto& bytes=base?s.source:s.mip_source;
        std::memcpy(output,bytes.data(),size);++memory.counts.calls;memory.counts.bytes+=size;
        if(base){++memory.counts.base_calls;memory.counts.base_bytes+=size;}
        else {++memory.counts.mip_calls;memory.counts.mip_bytes+=size;}
        return true;
    }
};
struct Stages {
    uint64_t resource_analysis=0,shader_select=0,indices=0,positions=0,attributes=0;
    uint64_t texture_prepare=0,texture_consume=0,packet_prepare=0,packet_bind=0,no_op_bind=0;
    uint64_t packet_copy_alias=0,complete_packet_equality=0;
};
struct Pass {
    Stages stages;
    Reads preparation_reads,consumption_reads;
    uint64_t load_ns=0,verification_ns=0,wall_ns=0,records=0,packets=0,no_ops=0;
    uint64_t shader_loads=0,texture_prepares=0,texture_consumes=0,unavailable_slots=0,excluded_unavailable_attempts=0;
    uint64_t witnessed_consumption_base_bytes=0,expected_consumption_read_bytes=0,expected_consumption_read_calls=0;
    uint64_t cache_hits_begin=0,cache_hits_end=0,cache_misses_begin=0,cache_misses_end=0,cache_bytes=0;
    uint64_t retained_input_bytes=0,retained_packet_bytes=0,raw_geometry_bytes=0,index_restarts=0;
    uint64_t prepared_pixel_samples=0,modeled_initial_attachment_bytes=0;
    uint64_t no_op_packet_prepare_ns=0;
    std::map<std::array<uint32_t,3>,uint64_t> packet_extents;
    std::map<uint32_t,std::array<uint64_t,2>> packet_prepare_by_abi;
    std::map<uint32_t,uint64_t> no_op_reasons;
};
void check_entry(const TitleSceneArchiveEntry& entry,const TitleSceneArchiveWitness& w,const Consumption& c,uint64_t frame) {
    const auto& in=entry.inputs;
    require(entry.gpu_frame==frame && entry.gpu_order==w.order && entry.token==w.token && entry.had_packet==bool(w.had_packet) &&
        in.frame==w.cpu_frame && in.operation && in.operation->frame==w.cpu_frame &&
        in.operation->call==w.cpu_call && in.operation->order==w.cpu_order && in.operation->entry==0x823B4710 && !in.operation->segment &&
        in.shaders && in.shaders->vertex.source_hash==w.vertex_source && in.shaders->pixel.source_hash==w.pixel_source &&
        uint32_t(in.no_op)==w.no_op && in.packet_rejection.empty() && !in.packet &&
        in.primitive==w.primitive && in.index_count==w.index_count && in.index_element==w.index_element && in.index_endian==w.index_endian &&
        title_shader_word_fingerprint(in.vertex_code)==w.vertex_fingerprint && title_shader_word_fingerprint(in.pixel_code)==w.pixel_fingerprint &&
        in.index_sequence && in.index_sequence->fingerprint==w.index_fingerprint && in.positions && in.positions->fingerprint==w.position_fingerprint &&
        in.attributes && in.attributes->fingerprint==w.attribute_fingerprint,"NSI differs from exact joined witness");
    require(in.packet_preparations==1 && !in.vertex_finalizations && !in.vertex_producer_selections && !in.vertex_finalization_failed,
        "Captured preparation chronology cannot be reconstructed from a single final NSI");
    require(in.shaders->asset_mask==c.assets && in.unavailable_textures==c.unavailable &&
        !(in.unavailable_textures&~(in.shaders->asset_mask|in.shaders->optional_asset_mask)) &&
        (in.unavailable_textures&(in.shaders->optional_asset_mask&~in.shaders->asset_mask))==
            (in.shaders->optional_asset_mask&~in.shaders->asset_mask),
        "Unavailable texture mask differs from source recipe/receipt");
    uint64_t consumed_base_bytes=0;
    const uint64_t repeats=std::popcount(c.mask)==1?c.reads:1;
    for(uint32_t slot=0;slot<14;++slot) {
        const auto& texture=in.textures[slot];
        require(bool(texture)==bool((c.assets&~c.unavailable)&(1u<<slot)),"Prepared asset snapshot census differs");
        if(!texture)continue;
        std::array<uint32_t,6> fetch{};std::copy_n(in.fetch_words.begin()+slot*6,6,fetch.begin());
        require(texture->fetch==fetch && texture->layout.source_bytes==texture->source.size() &&
            texture->layout.mip_source_bytes==texture->mip_source.size(),"Texture snapshot fetch/source size differs");
        if(c.mask&(1u<<slot))consumed_base_bytes+=texture->source.size()*repeats;
    }
    require(consumed_base_bytes==c.base_bytes,"Consumed texture byte census differs from retained receipt");
}
void check_record_census(const std::filesystem::path& directory,const Witnesses& witnesses) {
    require(std::filesystem::is_directory(directory),"Original scene input directory missing");
    const auto prefix="frame-"+std::to_string(witnesses.frame)+"-draw-";std::set<std::string> wanted;
    for(const auto& w:witnesses.scene)wanted.insert(prefix+std::to_string(w.order)+".nsi");
    for(const auto& entry:std::filesystem::directory_iterator(directory)) {
        const auto name=entry.path().filename().string();if(!name.starts_with(prefix))continue;
        require(entry.is_regular_file() && !entry.is_symlink() && wanted.erase(name)==1,"Extra/foreign/symlink NSI in selected frame");
    }
    require(wanted.empty(),"Selected frame NSI census is incomplete");
}
Pass run_pass(const std::filesystem::path& directory,const Witnesses& witnesses,
              const std::map<uint64_t,const DrawPacket*>& oracle,const TitleSceneShaderLibrary& library,
              TitleTextureCache& cache,bool profile,Clock::time_point limit) {
    Pass result;result.cache_hits_begin=cache.hits();result.cache_misses_begin=cache.misses();
    // Unlike loading all NSI records, these retain only one fresh set of
    // geometry and deduplicated cache owners, reproducing the cohort lifetime.
    std::vector<TitleSceneInputs> retained;retained.reserve(witnesses.scene.size());
    const auto pass_begin=Clock::now();
    for(size_t index=0;index<witnesses.scene.size();++index) {
        deadline(limit);const auto& w=witnesses.scene[index];const auto& c=witnesses.consume[index];
        try {
            const auto load_begin=Clock::now();
            auto entry=load_title_scene_archive_entry(directory/("frame-"+std::to_string(witnesses.frame)+"-draw-"+std::to_string(w.order)+".nsi"));
            result.load_ns+=ns(Clock::now()-load_begin);deadline(limit);
            auto verify_begin=Clock::now();check_entry(entry,w,c,witnesses.frame);
            auto& in=entry.inputs;
            const auto expected_shaders=std::move(in.shaders);
            const auto expected_vertex_resources=std::move(in.vertex_resources),expected_pixel_resources=std::move(in.pixel_resources);
            const auto expected_indices=std::move(in.index_sequence);
            const auto expected_positions=std::move(in.positions);const auto expected_attributes=std::move(in.attributes);
            const auto expected_textures=std::move(in.textures);in.textures={};
            in.vertex_resources={};in.pixel_resources={};in.no_op=TitleSceneNoOpReason::none;in.packet_preparations=0;
            in.unavailable_textures=0;
            result.verification_ns+=ns(Clock::now()-verify_begin);
            using R=TitleRasterState;
            timed(profile,result.stages.indices,[&]{in.index_sequence=prepare_title_scene_indices(in.indices.bytes,in.primitive,
                in.index_element,in.index_endian,in.raster.get(R::index_reset),in.raster.get(R::raster_control),
                in.raster.get(R::index_offset),in.raster.get(R::min_index),in.raster.get(R::max_index));});
            timed(profile,result.stages.resource_analysis,[&]{
                in.vertex_resources=analyze_title_shader_resources(in.vertex_code);
                if(!in.pixel_code.empty())in.pixel_resources=analyze_title_shader_resources(in.pixel_code);
            });
            require(in.pixel_resources->vertices.empty(),"Unexpected pixel-stage vertex resources");
            timed(profile,result.stages.shader_select,[&]{in.shaders=library.select(in.vertex_code,in.pixel_code,in.raster.get(R::mode_control));});
            require(bool(in.shaders),"Production shader library did not select captured source");
            timed(profile,result.stages.positions,[&]{in.positions=prepare_title_scene_positions(in.vertex_resources,in.vertices[1].bytes,in.fetch_words[191]&3);});
            timed(profile,result.stages.attributes,[&]{in.attributes=prepare_title_scene_attributes(in.vertex_resources,
                {in.vertices[0].bytes,in.vertices[1].bytes},{in.fetch_words[189]&3,in.fetch_words[191]&3});});
            verify_begin=Clock::now();
            require(in.vertex_resources==expected_vertex_resources && in.pixel_resources==expected_pixel_resources &&
                same_pair(*in.shaders,*expected_shaders) && same_indices(*in.index_sequence,*expected_indices) &&
                same_positions(*in.positions,*expected_positions) && same_attributes(*in.attributes,*expected_attributes),
                "Fresh shader/geometry preparation differs from captured preparation");
            result.verification_ns+=ns(Clock::now()-verify_begin);
            // The NSI records the outcome, not the failed guest read/decode.
            // Preserve those absences for packet correctness, but exclude and
            // count their unreproducible preparation attempts explicitly.
            in.unavailable_textures=c.unavailable;
            result.excluded_unavailable_attempts+=std::popcount(c.assets&c.unavailable);
            for(uint32_t slot=0;slot<14;++slot)if((in.shaders->asset_mask&~in.unavailable_textures)&(1u<<slot)) {
                const auto& expected=*expected_textures[slot];Memory memory{expected,result.preparation_reads};
                timed(profile,result.stages.texture_prepare,[&]{in.textures[slot]=cache.prepare(expected.fetch,Memory::read,&memory);});
                ++result.texture_prepares;verify_begin=Clock::now();
                require(same_snapshot(*in.textures[slot],expected),"Fresh cached texture differs from captured texture");
                result.verification_ns+=ns(Clock::now()-verify_begin);
            }
            // Include the adapter's real allocation/fill/compact work. Keep
            // its immutable packet through cohort end just like publication.
            const auto prepare_ns_before=result.stages.packet_prepare;
            timed(profile,result.stages.packet_prepare,[&]{
                ++in.packet_preparations;auto prepared=prepare_title_scene_packet(in);in.no_op=prepared.no_op;
                if(prepared.packet)in.packet=std::make_shared<const DrawPacket>(std::move(*prepared.packet));
            });
            require(bool(in.packet)==entry.had_packet && uint32_t(in.no_op)==w.no_op,"Rebuilt packet/no-op outcome differs");
            // Replay only the successful reads attested by the late join.
            // Each call freshly copies and checks raw bytes; returned normalized
            // payloads are independently checked after the clock has stopped.
            for(uint32_t slot=0;slot<14;++slot)if(c.mask&(1u<<slot)) {
                const uint64_t repeats=std::popcount(c.mask)==1?c.reads:1;
                for(uint64_t repeat=0;repeat<repeats;++repeat) {
                    const auto& expected=*expected_textures[slot];Memory memory{expected,result.consumption_reads};TexturePacket consumed;
                    result.expected_consumption_read_bytes+=expected.source.size()+expected.mip_source.size();
                    result.expected_consumption_read_calls+=1+uint64_t(!expected.mip_source.empty());
                    timed(profile,result.stages.texture_consume,[&]{
                        consumed=consume_title_texture(*in.textures[slot],expected.fetch,Memory::read,&memory);
                        apply_title_texture_anisotropy_override(consumed,expected.fetch,in.anisotropic_override);
                    });
                    ++result.texture_consumes;verify_begin=Clock::now();
                    auto expected_texture=expected.texture;
                    apply_title_texture_anisotropy_override(expected_texture,expected.fetch,in.anisotropic_override);
                    require(same_texture(consumed,expected_texture),"Consumed texture differs from independent captured texture");
                    result.verification_ns+=ns(Clock::now()-verify_begin);
                }
            }
            const auto found=oracle.find(w.order);
            if(in.packet) {
                require(found!=oracle.end(),"Prepared packet missing from independent frame");const auto& expected=*found->second;
                DrawPacket bound;
                timed(profile,result.stages.packet_bind,[&]{bound=bind_title_scene_packet(*in.packet,expected,in.operation->order);});
                verify_begin=Clock::now();require(same_draw_packet(bound,expected),"Bound packet differs from complete independent frame");
                result.verification_ns+=ns(Clock::now()-verify_begin);
                // Mirror TitleCpuFrames::compare, which receives the bound
                // CPU publication after its independent late-oracle check.
                // Its textures retain the same immutable owners as prepared.
                // The NTF comparison above remains independent and untimed.
                DrawPacket aliased;
                timed(profile,result.stages.packet_copy_alias,[&]{
                    aliased=*in.packet;aliased.frame_id=bound.frame_id;
                    if(aliased.abi==DrawPacket::Abi::scene_depth_v1 || aliased.abi==DrawPacket::Abi::scene_depth_textured_v2 ||
                       (aliased.abi==DrawPacket::Abi::scene_material_v1 && is_wide_shadow_depth(aliased.vertex_shader.source_hash,aliased.pixel_shader.source_hash))) {
                        aliased.depth_bias_constant_factor=bound.depth_bias_constant_factor;
                        aliased.depth_bias_slope_factor=bound.depth_bias_slope_factor;
                    }
                });
                bool equal=false;timed(profile,result.stages.complete_packet_equality,[&]{equal=same_draw_packet(aliased,bound);});
                require(equal,"CPU-frame complete packet equality failed");
                const auto& p=*in.packet;const uint64_t samples=uint64_t(p.width)*p.height*p.samples;
                result.prepared_pixel_samples+=samples;
                // Work-volume model, not an allocation counter: the old
                // adapters fill RGBA8 + float-depth before compacting them.
                result.modeled_initial_attachment_bytes+=samples*8;
                ++result.packet_extents[{p.width,p.height,p.samples}];++result.packets;
                auto& by_abi=result.packet_prepare_by_abi[uint32_t(p.abi)];
                ++by_abi[0];by_abi[1]+=result.stages.packet_prepare-prepare_ns_before;
            } else {
                require(found==oracle.end(),"No-op unexpectedly has a retained packet");
                timed(profile,result.stages.no_op_bind,[&]{(void)bind_title_scene_no_op(in,in.no_op,w.order);});
                ++result.no_ops;++result.no_op_reasons[uint32_t(in.no_op)];
                result.no_op_packet_prepare_ns+=result.stages.packet_prepare-prepare_ns_before;
            }
            const size_t packet_bytes=in.packet?title_scene_packet_bytes(*in.packet):0;
            const size_t input_bytes=in.byte_size()-packet_bytes;
            require(title_scene_queue_fits(result.retained_input_bytes,result.retained_packet_bytes,input_bytes,packet_bytes),
                "Rebuilt cohort exceeds production input/packet ownership bounds");
            result.retained_input_bytes+=input_bytes;result.retained_packet_bytes+=packet_bytes;
            result.raw_geometry_bytes+=in.indices.bytes.size()+in.vertices[0].bytes.size()+in.vertices[1].bytes.size();
            result.index_restarts+=in.index_sequence->restart_count;result.shader_loads+=c.shader_loads;
            result.unavailable_slots+=std::popcount(in.unavailable_textures);++result.records;
            retained.push_back(std::move(in));
        } catch(const std::exception& error) {
            throw std::runtime_error("Frame "+std::to_string(witnesses.frame)+" order "+std::to_string(w.order)+": "+error.what());
        }
    }
    require(result.packets==oracle.size() && result.records==witnesses.scene.size() &&
        result.packets+result.no_ops==result.records,"Final packet/no-op census differs");
    uint64_t expected_reads=0,expected_base_bytes=0;
    for(const auto& c:witnesses.consume){expected_reads+=c.reads;expected_base_bytes+=c.base_bytes;}
    require(result.texture_consumes==expected_reads,"Final texture consumption count differs");
    result.witnessed_consumption_base_bytes=expected_base_bytes;
    // Overlapping identical base/mip ranges are harmless but may be classified
    // as base by the reader. Full byte/call totals must still match exactly.
    require(result.consumption_reads.bytes==result.expected_consumption_read_bytes &&
        result.consumption_reads.calls==result.expected_consumption_read_calls,"Texture reader byte/call census differs");
    result.cache_hits_end=cache.hits();result.cache_misses_end=cache.misses();result.cache_bytes=cache.bytes();
    result.wall_ns=ns(Clock::now()-pass_begin);deadline(limit);
    return result; // retained owners release here, before the next warm pass.
}
void reads_json(std::ostream& out,const Reads& r) {
    out<<"{\"calls\":"<<r.calls<<",\"bytes\":"<<r.bytes<<",\"base_calls\":"<<r.base_calls
       <<",\"base_bytes\":"<<r.base_bytes<<",\"mip_calls\":"<<r.mip_calls<<",\"mip_bytes\":"<<r.mip_bytes<<'}';
}
void pass_json(std::ostream& out,const Pass& p,std::string_view name) {
    out<<"{\"pass\":"<<quoted(name)<<",\"stage_ns\":{";bool first=true;
    const auto field=[&](const char* key,uint64_t value){if(!first)out<<',';first=false;out<<quoted(key)<<':'<<value;};
#define STAGE(name) field(#name,p.stages.name)
    STAGE(resource_analysis);STAGE(shader_select);STAGE(indices);STAGE(positions);STAGE(attributes);
    STAGE(texture_prepare);STAGE(texture_consume);STAGE(packet_prepare);STAGE(packet_bind);STAGE(no_op_bind);
    STAGE(packet_copy_alias);STAGE(complete_packet_equality);
#undef STAGE
    out<<"},\"load_ns\":"<<p.load_ns<<",\"verification_ns\":"<<p.verification_ns<<",\"streaming_wall_ns\":"<<p.wall_ns;
#define VALUE(name) out<<",\"" #name "\":"<<p.name
    VALUE(records);VALUE(packets);VALUE(no_ops);VALUE(shader_loads);VALUE(texture_prepares);VALUE(texture_consumes);VALUE(unavailable_slots);
    VALUE(excluded_unavailable_attempts);VALUE(witnessed_consumption_base_bytes);
    VALUE(expected_consumption_read_bytes);VALUE(expected_consumption_read_calls);
    VALUE(cache_hits_begin);VALUE(cache_hits_end);VALUE(cache_misses_begin);VALUE(cache_misses_end);VALUE(cache_bytes);
    VALUE(retained_input_bytes);VALUE(retained_packet_bytes);VALUE(raw_geometry_bytes);VALUE(index_restarts);
    VALUE(prepared_pixel_samples);VALUE(modeled_initial_attachment_bytes);
    VALUE(no_op_packet_prepare_ns);
#undef VALUE
    out<<",\"preparation_reads\":";reads_json(out,p.preparation_reads);
    out<<",\"consumption_reads\":";reads_json(out,p.consumption_reads);
    out<<",\"packet_extents\":[";first=true;
    for(const auto& [extent,count]:p.packet_extents){if(!first)out<<',';first=false;out<<"{\"width\":"<<extent[0]
        <<",\"height\":"<<extent[1]<<",\"samples\":"<<extent[2]<<",\"count\":"<<count<<'}';}
    out<<"],\"packet_prepare_by_abi\":{";first=true;
    for(const auto& [abi,values]:p.packet_prepare_by_abi){if(!first)out<<',';first=false;
        out<<quoted(std::to_string(abi))<<":{\"count\":"<<values[0]<<",\"ns\":"<<values[1]<<'}';}
    out<<"},\"no_op_reasons\":{";first=true;
    for(const auto& [reason,count]:p.no_op_reasons){if(!first)out<<',';first=false;out<<quoted(std::to_string(reason))<<':'<<count;}
    out<<"}}";
}
}
int main(int argc,char** argv) try {
    require(argc==9 || argc==10,"Usage: cpu_prepare_profile frame.ntf originals/ scene.witness consume.witness scene-sources/ native-shaders/ fallback-shaders/ empty-output-dir [0|1]");
    const bool profile=argc==9 || std::string_view(argv[9])=="1";
    require(argc==9 || profile || std::string_view(argv[9])=="0","Profile flag must be 0 or 1");
    const auto limit=Clock::now()+std::chrono::seconds(300);
    const auto output=std::filesystem::canonical(argv[8]);
    require(std::filesystem::is_directory(output) && std::filesystem::is_empty(output),"Output directory must already exist and be empty");
    const auto witnesses=read_witnesses(argv[3],argv[4]);check_record_census(argv[2],witnesses);deadline(limit);
    const auto archive_begin=Clock::now();const auto archive=load_title_frame_archive(argv[1]);
    const auto archive_load_ns=ns(Clock::now()-archive_begin);std::map<uint64_t,const DrawPacket*> oracle;
    for(const auto& p:archive.scene)require(p.frame_id==witnesses.frame && p.draw_id && oracle.emplace(p.draw_id,&p).second,
        "Independent frame scene identity/order duplicates");
    require(!oracle.empty() && oracle.size()<=witnesses.scene.size(),"Independent frame scene count");deadline(limit);
    const auto library_begin=Clock::now();
    const TitleSceneShaderLibrary library(argv[5],argv[6],title_scene_shader_recipes(),argv[7]);
    const auto library_load_ns=ns(Clock::now()-library_begin);TitleTextureCache cache;
    const auto cold=run_pass(argv[2],witnesses,oracle,library,cache,profile,limit);
    const auto warm=run_pass(argv[2],witnesses,oracle,library,cache,profile,limit);
    require(cold.records==warm.records && cold.packets==warm.packets && cold.no_ops==warm.no_ops &&
        cold.texture_prepares==warm.texture_prepares && cold.texture_consumes==warm.texture_consumes,
        "Cold/warm outcome census differs");
    check_record_census(argv[2],witnesses);deadline(limit);
    std::ofstream out(output/"result.json",std::ios::out|std::ios::noreplace);
    require(bool(out),"Exclusive CPU preparation result creation failed");
    out<<"{\"schema\":\"THP8_CPU_PREPARE_PROFILE1\",\"verified\":true,\"cpu_only\":true,\"profile_enabled\":"
       <<(profile?"true":"false")<<",\"frame\":"<<witnesses.frame<<",\"archive_load_ns\":"<<archive_load_ns
       <<",\"shader_library_load_ns\":"<<library_load_ns<<",\"inputs\":{";
    constexpr std::array<const char*,7> names{"frame_archive","original_inputs","scene_witness","consume_witness","scene_sources","shader_artifacts","shader_fallback"};
    for(size_t i=0;i<names.size();++i){if(i)out<<',';out<<quoted(names[i])<<':'<<quoted(std::filesystem::canonical(argv[i+1]).string());}
    out<<"},\"scope\":\"Streaming sums of reconstructed final CPU stages; not continuous live frame wall time; cold/warm refer only to TitleTextureCache\","
       <<"\"excluded\":[\"guest memory acquisition and latency\",\"metadata/fetch/constant/raster chronology\","
       <<"\"late adapter execution and shader consumption\",\"unavailable texture preparation attempts without retained source bytes\","
       <<"\"original cache warmth and producer scheduling\","
       <<"\"archive loading and verification (reported separately)\"],"
       <<"\"attachment_bytes_note\":\"width*height*samples*8 model for prepared packets; no-op allocations not counted\",\"passes\":[";
    pass_json(out,cold,"cold");out<<',';pass_json(out,warm,"warm");out<<"]}\n";
    out.flush();require(bool(out),"CPU preparation result flush failed");out.close();require(bool(out),"CPU preparation result close failed");
    std::cout<<"CPU preparation verified frame="<<witnesses.frame<<" records="<<cold.records<<" packets="<<cold.packets<<" no_ops="<<cold.no_ops<<" passes=2\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<"CPU preparation profiler: "<<error.what()<<'\n';return 1;
}
