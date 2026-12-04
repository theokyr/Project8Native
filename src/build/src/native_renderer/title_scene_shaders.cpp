#include <chrono>
#include "title_scene_shaders.h"
#include <array>
#include <atomic>
#include "renderer.h"
#include "spirv_image_binding.h"   // first_sight_quiet_setting (native_first_sight_lean bit 2)
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <cstdio>
#include <sstream>
#include <unistd.h>

namespace thps::native_renderer {
namespace {
constexpr TitleSceneShaderRecipe recipes[]={
#define THPS_SCENE_SHADER(v,p,vs,ps,assets,optional) {v,p,vs,ps,assets,optional},
#include "title_scene_shaders.def"
#undef THPS_SCENE_SHADER
};
std::vector<uint32_t> load(const std::filesystem::path& path,size_t maximum) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);const auto size=file.tellg();
    if(!file || size<=0 || size>std::streamoff(maximum) || size%4)
        throw Error(ErrorCode::invalid_input,("Prepared scene shader file size: "+path.filename().string()).c_str());
    std::vector<uint8_t> bytes(static_cast<size_t>(size));file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()),size);
    if(!file)throw Error(ErrorCode::invalid_input,"Prepared scene shader file read");
    std::vector<uint32_t> words(bytes.size()/4);
    for(size_t i=0;i<words.size();++i)for(unsigned byte=0;byte<4;++byte)
        words[i]|=uint32_t(bytes[i*4+byte])<<(byte*8);
    return words;
}
std::string source_name(uint64_t hash,bool pixel) {
    std::ostringstream out;out<<std::hex<<std::setfill('0')<<std::setw(16)<<hash
        <<(pixel?".frag.source":".vert.source");return out.str();
}
bool equal(std::span<const uint32_t> a,std::span<const uint32_t> b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin());
}
}
std::span<const TitleSceneShaderRecipe> title_scene_shader_recipes(){return recipes;}
const TitleSceneShaderRecipe& title_scene_shader_recipe(uint64_t vertex_hash,uint64_t pixel_hash) {
    for(const auto& recipe:recipes)
        if(recipe.vertex_hash==vertex_hash && recipe.pixel_hash==pixel_hash)return recipe;
    throw Error(ErrorCode::unsupported,"Scene adapter shader recipe unavailable");
}
namespace {
std::optional<std::filesystem::path> try_resolve_title_shader_artifact(const std::filesystem::path& artifacts,
    const std::filesystem::path& fallback_artifacts,std::string_view filename) {
    const std::filesystem::path name(filename);
    if(filename.empty() || name.filename()!=name)
        throw Error(ErrorCode::invalid_input,"Title shader artifact name");
    for(const auto& root:{artifacts,fallback_artifacts}) {
        if(root.empty())continue;
        if(!std::filesystem::is_directory(root))
            throw Error(ErrorCode::invalid_input,"Title shader artifact directory");
        const auto path=root/name;
        const auto status=std::filesystem::symlink_status(path);
        if(!std::filesystem::exists(status))continue;
        // symlink_status also sees dangling symlinks. A present but unusable
        // override must not silently select a different artifact below it.
        if(!std::filesystem::is_regular_file(path))
            throw Error(ErrorCode::invalid_input,"Title shader artifact is not a file");
        // A staged run must read its own shaders. The guard is on for the player (host_run and the Deck launcher set the variable): a pair that resolves
        // to a file outside the executable's directory is a stale override or a Deck path on the host, and it fails here instead of rendering with a
        // shader nobody edited. Tools that prepare shaders deliberately outside a stage do not set it.
        if(const char* staged=std::getenv("THPS_SHADER_ARTIFACTS_INSIDE_STAGE"); staged && *staged && *staged!='0') {
            char executable[4096]={};
            const ssize_t length=::readlink("/proc/self/exe",executable,sizeof(executable)-1);
            std::error_code ignored;
            const auto stage=length>0?std::filesystem::weakly_canonical(std::filesystem::path(executable).parent_path(),ignored):
                std::filesystem::path{};
            const auto resolved=std::filesystem::weakly_canonical(path,ignored);
            const auto relative=stage.empty()||resolved.empty()?std::filesystem::path{}:resolved.lexically_relative(stage);
            if(relative.empty() || (!relative.empty() && *relative.begin()==".."))
                throw Error(ErrorCode::invalid_input,("Shader artifact outside the staged build: "+resolved.string()+" (stage "+stage.string()+", root "+root.string()+")").c_str());
        }
        if(name.string().find("b866")!=std::string::npos || name.string().find("a302")!=std::string::npos) {
            std::error_code ignored;
            const auto bytes=std::filesystem::file_size(path,ignored);
            const auto stamp=std::filesystem::last_write_time(path,ignored).time_since_epoch().count();
            std::fprintf(stderr,"scene shader artifact: name=%s root=%s path=%s bytes=%lld mtime=%lld\n",name.string().c_str(),root.string().c_str(),
                path.string().c_str(),static_cast<long long>(bytes),static_cast<long long>(stamp));
        }
        return path;
    }
    return std::nullopt;
}
}
std::filesystem::path resolve_title_shader_artifact(const std::filesystem::path& artifacts,
    const std::filesystem::path& fallback_artifacts,std::string_view filename) {
    const std::filesystem::path name(filename);
    if(filename.empty() || name.filename()!=name || !filename.ends_with(".spv"))
        throw Error(ErrorCode::invalid_input,"Title shader artifact name");
    if(const auto found=try_resolve_title_shader_artifact(artifacts,fallback_artifacts,filename))return *found;
    throw Error(ErrorCode::invalid_input,("Missing title shader artifact: "+name.string()).c_str());
}
namespace {
// The ABI sidecar the offline translator writes beside a pair's modules. The
// format is line-oriented and strict: an unknown line, a missing required line,
// a binding the packet cannot provide or a pair identity that does not match
// the table is refused. A translated pair whose sidecar is wrong must not run
// against a guessed layout - it falls back to the bridge by refusing to load.
uint32_t abi_number(std::string_view text,uint32_t maximum,const char* what) {
    uint32_t value=0;bool digits=false;
    for(const char c:text) {
        if(c<'0'||c>'9'||value>maximum/10u)throw Error(ErrorCode::invalid_input,
            (std::string("Translated pair ABI ")+what+" is not a bounded number").c_str());
        value=value*10u+uint32_t(c-'0');digits=true;
    }
    if(!digits || value>maximum)throw Error(ErrorCode::invalid_input,
        (std::string("Translated pair ABI ")+what+" is not a bounded number").c_str());
    return value;
}
uint64_t abi_hex(std::string_view text,const char* what) {
    if(text.size()!=16)throw Error(ErrorCode::invalid_input,
        (std::string("Translated pair ABI ")+what+" is not 16 hexadecimal digits").c_str());
    uint64_t value=0;
    for(const char c:text) {
        const uint32_t digit=c>='0'&&c<='9'?uint32_t(c-'0'):c>='a'&&c<='f'?uint32_t(c-'a'+10):
            c>='A'&&c<='F'?uint32_t(c-'A'+10):32u;
        if(digit>15)throw Error(ErrorCode::invalid_input,
            (std::string("Translated pair ABI ")+what+" is not 16 hexadecimal digits").c_str());
        value=value<<4|digit;
    }
    return value;
}
std::vector<std::string_view> abi_tokens(const std::string& line) {
    std::vector<std::string_view> tokens;
    size_t i=0;
    while(i<line.size()) {
        while(i<line.size() && (line[i]==' '||line[i]=='\t'||line[i]=='\r'))++i;
        const size_t start=i;
        while(i<line.size() && line[i]!=' '&&line[i]!='\t'&&line[i]!='\r')++i;
        if(i>start)tokens.push_back(std::string_view(line).substr(start,i-start));
    }
    return tokens;
}
}
TranslatedPairAbi read_translated_pair_abi(const std::filesystem::path& path) {
    std::error_code ignored;
    const auto size=std::filesystem::file_size(path,ignored);
    if(ignored || size>65536)throw Error(ErrorCode::invalid_input,"Translated pair ABI size");
    std::ifstream file(path,std::ios::binary);
    if(!file)throw Error(ErrorCode::invalid_input,"Translated pair ABI read");
    std::string text(static_cast<size_t>(size),'\0');
    if(size && !file.read(text.data(),std::streamsize(size)))
        throw Error(ErrorCode::invalid_input,"Translated pair ABI read");
    if(!file && !file.eof())throw Error(ErrorCode::invalid_input,"Translated pair ABI read");
    return parse_translated_pair_abi(text);
}
TranslatedPairAbi parse_translated_pair_abi(std::string_view content) {
    if(content.size()>65536)throw Error(ErrorCode::invalid_input,"Translated pair ABI size");
    const std::string text(content);
    TranslatedPairAbi abi;
    bool header=false,system=false,bools=false,loops=false,vertex_modification_seen=false,pixel_modification_seen=false,pixel_hash_seen=false;
    size_t line_number=0;
    std::istringstream lines(text);
    std::string line;
    while(std::getline(lines,line)) {
        ++line_number;
        const auto tokens=abi_tokens(line);
        if(tokens.empty())continue;
        const auto head=tokens[0];
        const auto arity=[&](size_t count) {
            if(tokens.size()!=count+1)throw Error(ErrorCode::invalid_input,
                ("Translated pair ABI line "+std::to_string(line_number)+" has the wrong field count").c_str());
        };
        if(!header) {
            if(head!="thp8-pair-abi" || tokens.size()!=2 || tokens[1]!="1")
                throw Error(ErrorCode::invalid_input,"Translated pair ABI header");
            header=true;continue;
        }
        if(head=="vertex_hash") {arity(1);abi.vertex_hash=abi_hex(tokens[1],"vertex hash");}
        else if(head=="pixel_hash") {arity(1);abi.pixel_hash=abi_hex(tokens[1],"pixel hash");pixel_hash_seen=true;}
        else if(head=="vertex_modification") {arity(1);abi.vertex_modification=abi_hex(tokens[1],"vertex modification");vertex_modification_seen=true;}
        else if(head=="pixel_modification") {arity(1);abi.pixel_modification=abi_hex(tokens[1],"pixel modification");pixel_modification_seen=true;}
        else if(head=="interpolator_mask") {arity(1);abi.interpolator_mask=abi_number(tokens[1],0xffffu,"interpolator mask");}
        else if(head=="texture") {
            arity(5);
            TranslatedPairAbi::Texture texture;
            texture.slot=abi_number(tokens[1],15,"texture slot");
            texture.fetch=abi_number(tokens[2],15,"texture fetch constant");
            texture.dimension=abi_number(tokens[3],3,"texture dimension");
            texture.image_binding=abi_number(tokens[4],31,"texture binding");
            texture.sampler_binding=abi_number(tokens[5],31,"sampler binding");
            if(texture.slot!=abi.textures.size() || texture.image_binding!=texture.fetch*2 ||
               texture.sampler_binding!=texture.fetch*2+1)
                throw Error(ErrorCode::invalid_input,"Translated pair ABI texture order/binding");
            for(const auto& existing:abi.textures)
                if(existing.fetch==texture.fetch)
                    throw Error(ErrorCode::invalid_input,"Translated pair ABI duplicate texture fetch");
            abi.textures.push_back(texture);
        } else if(head=="sampler") {
            arity(5);
            TranslatedPairAbi::Sampler sampler;
            sampler.fetch=abi_number(tokens[1],15,"sampler fetch constant");
            sampler.mag=abi_number(tokens[2],3,"sampler mag filter");
            sampler.min=abi_number(tokens[3],3,"sampler min filter");
            sampler.mip=abi_number(tokens[4],3,"sampler mip filter");
            sampler.aniso=abi_number(tokens[5],7,"sampler anisotropy");
            abi.samplers.push_back(sampler);
        } else if(head=="float_register") {
            arity(3);
            const std::string& stage=std::string(tokens[1]);
            const uint32_t packed=abi_number(tokens[2],255,"float packed index");
            const uint32_t reg=abi_number(tokens[3],255,"float register");
            auto* list=stage=="vertex"?&abi.float_registers_vertex:stage=="pixel"?&abi.float_registers_pixel:nullptr;
            if(!list)throw Error(ErrorCode::invalid_input,"Translated pair ABI float stage");
            if(packed!=list->size())throw Error(ErrorCode::invalid_input,"Translated pair ABI float packing order");
            list->emplace_back(packed,reg);
        } else if(head=="vertex_fetch") {
            arity(2);
            TranslatedPairAbi::VertexFetch binding;
            binding.fetch=abi_number(tokens[1],95,"vertex fetch constant");
            binding.stride_words=abi_number(tokens[2],256,"vertex fetch stride");
            for(const auto& existing:abi.vertex_fetches)
                if(existing.fetch==binding.fetch)
                    throw Error(ErrorCode::invalid_input,"Translated pair ABI duplicate vertex fetch");
            abi.vertex_fetches.push_back(binding);
        } else if(head=="bool_bits") {arity(1);abi.bool_bits=abi_number(tokens[1],2048,"bool constant count");bools=true;}
        else if(head=="loop_bits") {arity(1);abi.loop_bits=abi_number(tokens[1],32,"loop constant count");loops=true;}
        else if(head=="system_constants") {arity(1);abi.system_constants_bytes=abi_number(tokens[1],512,"system constant bytes");system=true;}
        else if(head=="system_field") {
            arity(3);
            const uint32_t offset=abi_number(tokens[2],511,"system field offset");
            const uint32_t size=abi_number(tokens[3],64,"system field size");
            if(!size || offset+size>512)throw Error(ErrorCode::invalid_input,"Translated pair ABI system field bounds");
            if(!abi.system_fields.emplace(std::string(tokens[1]),offset).second)
                throw Error(ErrorCode::invalid_input,"Translated pair ABI duplicate system field");
        } else if(head=="flag_shift") {
            arity(2);
            const uint32_t shift=abi_number(tokens[2],31,"flag shift");
            if(!abi.flag_shifts.emplace(std::string(tokens[1]),shift).second)
                throw Error(ErrorCode::invalid_input,"Translated pair ABI duplicate flag shift");
        }
        else throw Error(ErrorCode::invalid_input,("Translated pair ABI unknown line: "+std::string(head)).c_str());
    }
    // A program may sample no texture or read no float constant (a depth or alpha-test pass's pixel stage does neither); requiring both refused
    // the 1024x1024 pass's pairs (A302D8E66E30062C/A182991C9EEE2B83, run pad-xlate8). Only what every translated draw needs is required.
    // A modification word of zero is a real value (no interpolators read, no param-gen: E3D2C45D6E4A52E2/CB6752C391DB721F); only a missing line is
    // incomplete. Testing the value refused that pair as "ABI is incomplete" and left its draws on the bridge (pad-measure1).
    // A pixel hash of zero is a depth-only pair (a shadow caster, translated with the null pixel stage), so only a missing line is incomplete.
    if(!header || !abi.vertex_hash || !pixel_hash_seen || !vertex_modification_seen || !pixel_modification_seen ||
       !system || !bools || !loops || abi.system_constants_bytes!=512 || abi.vertex_fetches.empty())
        throw Error(ErrorCode::invalid_input,"Translated pair ABI is incomplete");
    for(const char* field:{"flags","vertex_base_index","ndc_scale","ndc_offset","textures_resolution_scaled",
        "texture_swizzled_signs","texture_swizzles","alpha_test_reference","alpha_to_mask"})
        if(!abi.system_fields.contains(field))
            throw Error(ErrorCode::invalid_input,("Translated pair ABI lacks system field "+std::string(field)).c_str());
    for(const char* flag:{"xy_divided_by_w","z_divided_by_w","w_not_reciprocal","primitive_polygonal","primitive_line",
        "msaa_samples","depth_float24","alpha_pass_if_less","alpha_pass_if_equal","alpha_pass_if_greater"})
        if(!abi.flag_shifts.contains(flag))
            throw Error(ErrorCode::invalid_input,("Translated pair ABI lacks flag "+std::string(flag)).c_str());
    static std::atomic<uint64_t> next_serial{1};
    abi.serial=next_serial.fetch_add(1,std::memory_order_relaxed);
    const auto resolve=[](const std::map<std::string,uint32_t>& map,const char* name) {
        const auto found=map.find(name);
        return found==map.end()?int32_t(-1):int32_t(found->second);
    };
    abi.resolved.flags=resolve(abi.system_fields,"flags");
    abi.resolved.vertex_base_index=resolve(abi.system_fields,"vertex_base_index");
    abi.resolved.vertex_index_endian=resolve(abi.system_fields,"vertex_index_endian");
    abi.resolved.vertex_index_min=resolve(abi.system_fields,"vertex_index_min");
    abi.resolved.vertex_index_max=resolve(abi.system_fields,"vertex_index_max");
    abi.resolved.color_exp_bias=resolve(abi.system_fields,"color_exp_bias");
    abi.resolved.param_gen_scale_x=resolve(abi.system_fields,"param_gen_scale_x");
    abi.resolved.param_gen_scale_y=resolve(abi.system_fields,"param_gen_scale_y");
    abi.resolved.ndc_scale=resolve(abi.system_fields,"ndc_scale");
    abi.resolved.ndc_offset=resolve(abi.system_fields,"ndc_offset");
    abi.resolved.alpha_test_reference=resolve(abi.system_fields,"alpha_test_reference");
    abi.resolved.textures_resolution_scaled=resolve(abi.system_fields,"textures_resolution_scaled");
    abi.resolved.texture_swizzled_signs=resolve(abi.system_fields,"texture_swizzled_signs");
    abi.resolved.texture_swizzles=resolve(abi.system_fields,"texture_swizzles");
    abi.resolved.flag_xy_divided_by_w=resolve(abi.flag_shifts,"xy_divided_by_w");
    abi.resolved.flag_z_divided_by_w=resolve(abi.flag_shifts,"z_divided_by_w");
    abi.resolved.flag_w_not_reciprocal=resolve(abi.flag_shifts,"w_not_reciprocal");
    abi.resolved.flag_primitive_polygonal=resolve(abi.flag_shifts,"primitive_polygonal");
    abi.resolved.flag_primitive_line=resolve(abi.flag_shifts,"primitive_line");
    abi.resolved.flag_msaa_samples=resolve(abi.flag_shifts,"msaa_samples");
    abi.resolved.flag_alpha_pass_if_less=resolve(abi.flag_shifts,"alpha_pass_if_less");
    abi.resolved.flag_alpha_pass_if_equal=resolve(abi.flag_shifts,"alpha_pass_if_equal");
    abi.resolved.flag_alpha_pass_if_greater=resolve(abi.flag_shifts,"alpha_pass_if_greater");
    return abi;
}
namespace {
// The per-thread memo of ABI lookups: direct-mapped by (serial, table, name pointer). A collision looks the name up again.
uint32_t memoized_lookup(uint64_t serial,uint32_t table,const char* name,const std::map<std::string,uint32_t>& map,const char* what) {
    struct Slot {uint64_t serial=0;const char* name=nullptr;uint32_t table=0,value=0;};
    // A heavy frame draws ~70 pairs each asking ~20 names: 256 slots thrashed, and the misses fell to the string map (9% of
    // adapt_scene_translated_capture on the Deck, dk226-cpu).
    constexpr size_t kSlots=4096;
    thread_local std::array<Slot,kSlots> slots{};
    const uint64_t key=(uint64_t(reinterpret_cast<uintptr_t>(name))*0x9E3779B97F4A7C15ull)^(serial*0xFF51AFD7ED558CCDull)^table;
    Slot& slot=slots[(key>>32)&(kSlots-1)];
    if(serial && slot.serial==serial && slot.name==name && slot.table==table)return slot.value;
    const auto found=map.find(name);
    if(found==map.end())throw Error(ErrorCode::invalid_input,(std::string("Translated pair ABI has no ")+what+" "+name).c_str());
    if(serial)slot={serial,name,table,found->second};
    return found->second;
}
}
uint32_t TranslatedPairAbi::system_field_offset(const char* name) const {
    return memoized_lookup(serial,0,name,system_fields,"system field");
}
uint32_t TranslatedPairAbi::field(int32_t value,const char* name) const {
    if(value<0)throw Error(ErrorCode::invalid_input,(std::string("Translated pair ABI has no system field ")+name).c_str());
    return uint32_t(value);
}
uint32_t TranslatedPairAbi::shift(int32_t value,const char* name) const {
    if(value<0)throw Error(ErrorCode::invalid_input,(std::string("Translated pair ABI has no flag ")+name).c_str());
    return uint32_t(value);
}
uint32_t TranslatedPairAbi::flag_shift(const char* name) const {
    return memoized_lookup(serial,1,name,flag_shifts,"flag");
}
TitleSceneShaderLibrary::TitleSceneShaderLibrary(const std::filesystem::path& sources,
    const std::filesystem::path& artifacts,std::span<const TitleSceneShaderRecipe> requested,
    const std::filesystem::path& fallback_artifacts) {
    // The generated coverage batch raises the table well past the original
    // 128; keep a hard ceiling so a corrupt table still fails closed.
    if(requested.empty() || requested.size()>256)throw Error(ErrorCode::invalid_input,"Scene shader recipe budget");
    std::set<std::pair<uint64_t,uint64_t>> seen;
    std::map<std::pair<bool,uint64_t>,std::vector<uint32_t>> source_cache;
    std::map<std::string,std::vector<uint32_t>> artifact_cache;
    size_t bytes=0;
    for(const auto& recipe:requested) {
        if(!recipe.vertex_hash || !seen.emplace(recipe.vertex_hash,recipe.pixel_hash).second)
            throw Error(ErrorCode::invalid_input,"Scene shader recipe identity");
        auto pair=std::make_shared<TitleSceneShaderPair>();
        pair->vertex_file=recipe.vertex_file;pair->pixel_file=recipe.pixel_file;
        if(((recipe.asset_mask|recipe.optional_asset_mask)&~0x3fffu))
            throw Error(ErrorCode::invalid_input,"Scene asset texture plan");
        pair->asset_mask=recipe.asset_mask;pair->optional_asset_mask=recipe.optional_asset_mask;
        for(bool pixel:{false,true}) {
            const auto hash=pixel?recipe.pixel_hash:recipe.vertex_hash;
            const auto& name=pixel?pair->pixel_file:pair->vertex_file;
            if(name.empty() || std::filesystem::path(name).filename()!=name ||
               !name.ends_with(pixel?".frag.spv":".vert.spv"))
                throw Error(ErrorCode::invalid_input,"Scene shader artifact name");
            auto& artifact=pixel?pair->pixel:pair->vertex;artifact.source_hash=hash;
            if(hash) {
                const auto key=std::pair(pixel,hash);
                if(!source_cache.contains(key))source_cache.emplace(key,load(sources/source_name(hash,pixel),65536));
                artifact.source_words=source_cache.at(key);
            }
            if(!artifact_cache.contains(name))artifact_cache.emplace(name,
                load(resolve_title_shader_artifact(artifacts,fallback_artifacts,name),1048576));
            artifact.spirv=artifact_cache.at(name);
            if(artifact.spirv.size()<5 || artifact.spirv.front()!=0x07230203)
                throw Error(ErrorCode::invalid_input,"Prepared scene artifact is not SPIR-V");
            bytes+=(artifact.source_words.size()+artifact.spirv.size())*4;
            if(bytes>32*1024*1024)throw Error(ErrorCode::backpressure,"Scene shader library byte budget");
        }
        if(recipe.pixel_hash==0x66CEEE9EC0308680ull &&
           pair->pixel_file=="scene_material.frag.spv") {
            auto& artifact=pair->pixel_fetch0_unsigned;
            artifact.source_hash=recipe.pixel_hash;
            artifact.source_words=pair->pixel.source_words;
            artifact.spirv=load(resolve_title_shader_artifact(artifacts,fallback_artifacts,
                "scene_material_unsigned.frag.spv"),1048576);
            if(artifact.spirv.size()<5 || artifact.spirv.front()!=0x07230203)
                throw Error(ErrorCode::invalid_input,"Prepared scene artifact is not SPIR-V");
            bytes+=(artifact.source_words.size()+artifact.spirv.size())*4;
            if(bytes>32*1024*1024)throw Error(ErrorCode::backpressure,"Scene shader library byte budget");
        }
        // The translated upgrade, if this stage ships one for the pair. The
        // pair keeps its bridge artifacts and its table row either way.
        {
            const auto resolve=[](const std::filesystem::path& artifacts,const std::filesystem::path& fallback,
                                  const std::string& name) {return try_resolve_title_shader_artifact(artifacts,fallback,name);};
            TitleSceneArtifactAccess access;
            access.exists=[&](const std::string& name) {return resolve(artifacts,fallback_artifacts,name).has_value();};
            access.load_spirv=[&](const std::string& name) {
                const auto path=resolve(artifacts,fallback_artifacts,name);
                if(!path)throw Error(ErrorCode::invalid_input,("Missing translated artifact "+name).c_str());
                return load(*path,4*1024*1024);
            };
            access.load_text=[&](const std::string& name) {
                const auto path=resolve(artifacts,fallback_artifacts,name);
                if(!path)throw Error(ErrorCode::invalid_input,("Missing translated artifact "+name).c_str());
                std::error_code ignored;
                const auto size=std::filesystem::file_size(*path,ignored);
                if(ignored || size>65536)throw Error(ErrorCode::invalid_input,"Translated pair ABI size");
                std::ifstream file(*path,std::ios::binary);
                std::string text(static_cast<size_t>(size),'\0');
                if(size && !file.read(text.data(),std::streamsize(size)))
                    throw Error(ErrorCode::invalid_input,"Translated pair ABI read");
                return text;
            };
            if(upgrade_title_scene_pair_to_translated(*pair,access))
                bytes+=(pair->vertex.spirv.size()+pair->pixel.spirv.size())*4;
            if(bytes>32*1024*1024)throw Error(ErrorCode::backpressure,"Scene shader library byte budget");
        }
        for(const auto& old:pairs_)
            if(old->vertex.source_words==pair->vertex.source_words && old->pixel.source_words==pair->pixel.source_words)
                throw Error(ErrorCode::invalid_input,"Ambiguous scene shader sources");
        pairs_.push_back(std::move(pair));
    }
}
std::shared_ptr<const TitleSceneShaderPair> TitleSceneShaderLibrary::select(std::span<const uint32_t> vertex,
    std::span<const uint32_t> pixel,uint32_t mode) const {
    if(vertex.empty() || vertex.size()>16384 || pixel.size()>16384 ||
       ((mode&7)==5 && !pixel.empty()))throw Error(ErrorCode::invalid_input,"Scene shader CPU stage state");
    if((mode&7)!=4 && (mode&7)!=5)return {};
    // Empty in mode4 is unknown/inconsistent, not a null-stage depth recipe.
    if((mode&7)==4 && pixel.empty())return {};
    for(const auto& pair:pairs_)
        if(equal(vertex,pair->vertex.source_words) && equal(pixel,pair->pixel.source_words))return pair;
    return {};
}
uint64_t title_shader_word_fingerprint(std::span<const uint32_t> words) {
    uint64_t hash=1469598103934665603ull;
    for(auto word:words)for(unsigned byte=0;byte<4;++byte){hash=(hash^uint8_t(word))*1099511628211ull;word>>=8;}
    return hash;
}
SceneMaterialFetch0Mode scene_material_fetch0_mode(std::span<const uint32_t> descriptor) {
    if(descriptor.size()!=6 || (descriptor[0]&3)!=2 || (descriptor[1]&63)!=49 ||
       ((descriptor[3]>>1)&7)!=0 || ((descriptor[3]>>4)&7)!=1 ||
       ((descriptor[0]>>4)&3)!=0)
        throw Error(ErrorCode::unsupported,"Scene material fetch0 descriptor mode unavailable");
    switch((descriptor[0]>>2)&3) {
    case 0:return SceneMaterialFetch0Mode::unsigned_xy;
    case 1:return SceneMaterialFetch0Mode::signed_null_x;
    default:throw Error(ErrorCode::unsupported,"Scene material fetch0 X sign unavailable");
    }
}
ShaderArtifact consume_title_scene_shader(const TitleSceneShaderPair& pair,std::string_view name,uint64_t hash) {
    if(name==pair.vertex_file && hash==pair.vertex.source_hash)return pair.vertex;
    if(name==pair.pixel_file && hash==pair.pixel.source_hash)return pair.pixel;
    if(name=="scene_material_unsigned.frag.spv" && hash==pair.pixel_fetch0_unsigned.source_hash &&
       !pair.pixel_fetch0_unsigned.spirv.empty())return pair.pixel_fetch0_unsigned;
    throw Error(ErrorCode::invalid_input,"Scene adapter shader differs from CPU preparation");
}

std::uint64_t& stderr_log_ns() {
    thread_local std::uint64_t ns=0;
    return ns;
}
bool& translated_pairs_setting() {
    static bool enabled=false;
    return enabled;
}
bool upgrade_title_scene_pair_to_translated(TitleSceneShaderPair& pair, const TitleSceneArtifactAccess& access) {
    if(!translated_pairs_setting())return false;
    std::ostringstream base;
    base<<"translated_"<<std::hex<<std::setfill('0')<<std::setw(16)<<pair.vertex.source_hash<<'_'
        <<std::setw(16)<<pair.pixel.source_hash<<std::dec;
    const std::string vertex_name=base.str()+".vert.spv",pixel_name=base.str()+".frag.spv",abi_name=base.str()+".abi";
    const bool have_vertex=access.exists(vertex_name),have_pixel=access.exists(pixel_name),have_abi=access.exists(abi_name);
    if(!have_vertex && !have_pixel && !have_abi)return false;
    if(!have_vertex || !have_pixel || !have_abi)
        throw Error(ErrorCode::invalid_input,("Translated pair is incomplete: "+base.str()).c_str());
    // The sidecar is read as text rather than by path so both artifact roots
    // (the library's prepared directories, the live path's executable directory)
    // share this one validation.
    TranslatedPairAbi abi=parse_translated_pair_abi(access.load_text(abi_name));
    if(abi.vertex_hash!=pair.vertex.source_hash || abi.pixel_hash!=pair.pixel.source_hash)
        throw Error(ErrorCode::invalid_input,("Translated pair identity differs from the table: "+base.str()).c_str());
    // A pair that reads the bool/loop banks gets them in the packet (DrawPacket::shader_controls, from the title's control words at the draw).
    auto translated_vertex=access.load_spirv(vertex_name);
    auto translated_pixel=access.load_spirv(pixel_name);
    if(translated_vertex.size()<5 || translated_vertex.front()!=0x07230203 ||
       translated_pixel.size()<5 || translated_pixel.front()!=0x07230203)
        throw Error(ErrorCode::invalid_input,"Translated pair module is not SPIR-V");
    pair.vertex_file=vertex_name;pair.pixel_file=pixel_name;
    pair.vertex.spirv=std::move(translated_vertex);
    pair.pixel.spirv=std::move(translated_pixel);
    pair.vertex.spirv_digest=digest_spirv(pair.vertex.spirv);
    pair.pixel.spirv_digest=digest_spirv(pair.pixel.spirv);
    pair.pixel_fetch0_unsigned=ShaderArtifact{};
    pair.kind=TitleSceneShaderKind::translated;
    pair.translated=std::make_shared<const TranslatedPairAbi>(std::move(abi));
    if(!first_sight_quiet_setting()) {   // native_first_sight_lean bit 2
        const auto log_started=std::chrono::steady_clock::now();
        std::fprintf(stderr,"scene translated pair: %s vs=%zu words ps=%zu words textures=%zu\n",
            base.str().c_str(),pair.vertex.spirv.size(),pair.pixel.spirv.size(),pair.translated->textures.size());
        stderr_log_ns()+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-log_started).count());
    }
    return true;
}
}
