#include <array>
#include "spirv_image_binding.h"
#include "renderer.h"
#include <algorithm>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>
namespace thps::native_renderer {
namespace {
std::optional<SpirvSampledImage> scan_sampled_image(std::span<const uint32_t> code,uint32_t set,uint32_t binding) {
    const auto invalid=[](){throw Error(ErrorCode::invalid_input,"Native sampled image binding is malformed or unsupported");};
    if(code.size()<5 || code[0]!=0x07230203 || !code[3] || code[4])invalid();
    struct Node {std::span<const uint32_t> definition;std::optional<uint32_t> set,binding;};
    std::unordered_map<uint32_t,Node> nodes;
    const auto node=[&](uint32_t id)->Node& {if(!id || id>=code[3])invalid();return nodes[id];};
    for(size_t i=5;i<code.size();) {
        const auto n=code[i]>>16,op=code[i]&65535;
        if(!n || n>code.size()-i)invalid();
        const auto w=code.subspan(i,n);
        if(op==71) { // OpDecorate: Binding (33), DescriptorSet (34).
            if(n<3)invalid();
            if(w[2]==33 || w[2]==34) {
                if(n!=4)invalid();auto& v=node(w[1]);auto& dst=w[2]==33?v.binding:v.set;
                if(dst)invalid();dst=w[3];
            }
        } else if(op==25 || op==27 || op==32 || op==59) {
            if((op==25 && n!=9 && n!=10) || (op==27 && n!=3) || (op==32 && n!=4) || (op==59 && n!=4 && n!=5))invalid();
            auto& v=node(w[op==59?2:1]);if(!v.definition.empty())invalid();v.definition=w;
        }
        i+=n;
    }
    // More than one variable may name the same set and binding: a translated
    // Xenos program declares the signed and the unsigned view of every texture
    // fetch constant at the same place and picks one at run time from the fetch
    // constant's sign bits. They are aliases of one descriptor, legal while
    // their image types agree; a genuine dimension disagreement (a stacked
    // texture's 2D and 3D views) is still refused.
    std::vector<uint32_t> variables;
    for(const auto& [id,v]:nodes)if(v.set==set && v.binding==binding)variables.push_back(id);
    if(variables.empty())return std::nullopt;
    const auto definition=[&](uint32_t id,uint32_t op) {
        auto w=node(id).definition;if(w.empty() || (w[0]&65535)!=op)invalid();return w;
    };
    std::optional<SpirvSampledImage> result;
    for(const uint32_t variable:variables) {
        auto var=definition(variable,59);if(var[3]!=0)invalid(); // UniformConstant
        auto ptr=definition(var[1],32);if(ptr[2]!=0)invalid();
        auto type=node(ptr[3]).definition;
        if(!type.empty() && (type[0]&65535)==27)type=node(type[2]).definition;
        // OpTypeImage operands: [3] Dim, [4] Depth, [5] Arrayed, [6] MS, [7] Sampled.
        // A 2D image may be arrayed (the translator's shape for every 2D
        // fetch); a cube may not, and no image may be multisampled here.
        if(type.empty() || (type[0]&65535)!=25 || (type[3]!=1 && type[3]!=3) || type[5]>1 || type[6]>1 || type[7]!=1 ||
           (type[3]==3 && (type[5] || type[6])))invalid();
        const SpirvSampledImage shaped{type[3]==3,type[6]!=0,type[3]==1 && type[5]!=0};
        if(result && (result->cube!=shaped.cube || result->multisampled!=shaped.multisampled || result->arrayed!=shaped.arrayed))invalid();
        result=shaped;
    }
    return result;
}
// native_first_sight_lean bit 1: the same scan, once for every (set, binding) the program decorates. The first loop is scan_sampled_image's
// (a structural error throws, and nothing is remembered); each binding's variables are then resolved exactly as scan_sampled_image resolves
// them, over the same node map read without inserting (an absent node is an empty definition, as the inserting lookup would make it), and a
// binding whose resolution throws is kept as invalid, so asking for it throws the same error the per-binding scan throws.
struct ModuleBinding {uint32_t set=0,binding=0;bool invalid=false;std::optional<SpirvSampledImage> image;};
using ModuleScan=std::vector<ModuleBinding>;
ModuleScan scan_module_sampled_images(std::span<const uint32_t> code) {
    const auto invalid=[](){throw Error(ErrorCode::invalid_input,"Native sampled image binding is malformed or unsupported");};
    if(code.size()<5 || code[0]!=0x07230203 || !code[3] || code[4])invalid();
    struct Node {std::span<const uint32_t> definition;std::optional<uint32_t> set,binding;};
    std::unordered_map<uint32_t,Node> nodes;
    const auto node=[&](uint32_t id)->Node& {if(!id || id>=code[3])invalid();return nodes[id];};
    for(size_t i=5;i<code.size();) {
        const auto n=code[i]>>16,op=code[i]&65535;
        if(!n || n>code.size()-i)invalid();
        const auto w=code.subspan(i,n);
        if(op==71) { // OpDecorate: Binding (33), DescriptorSet (34).
            if(n<3)invalid();
            if(w[2]==33 || w[2]==34) {
                if(n!=4)invalid();auto& v=node(w[1]);auto& dst=w[2]==33?v.binding:v.set;
                if(dst)invalid();dst=w[3];
            }
        } else if(op==25 || op==27 || op==32 || op==59) {
            if((op==25 && n!=9 && n!=10) || (op==27 && n!=3) || (op==32 && n!=4) || (op==59 && n!=4 && n!=5))invalid();
            auto& v=node(w[op==59?2:1]);if(!v.definition.empty())invalid();v.definition=w;
        }
        i+=n;
    }
    const auto look=[&](uint32_t id)->std::span<const uint32_t> {
        if(!id || id>=code[3])invalid();
        const auto found=nodes.find(id);
        return found==nodes.end()?std::span<const uint32_t>{}:found->second.definition;
    };
    const auto definition=[&](uint32_t id,uint32_t op) {
        auto w=look(id);if(w.empty() || (w[0]&65535)!=op)invalid();return w;
    };
    std::vector<std::pair<std::pair<uint32_t,uint32_t>,uint32_t>> variables;   // ((set, binding), id)
    for(const auto& [id,v]:nodes)if(v.set && v.binding)variables.push_back({{*v.set,*v.binding},id});
    std::sort(variables.begin(),variables.end());
    ModuleScan out;
    for(size_t first=0;first<variables.size();) {
        size_t last=first;
        while(last<variables.size() && variables[last].first==variables[first].first)++last;
        ModuleBinding entry;entry.set=variables[first].first.first;entry.binding=variables[first].first.second;
        try {
            std::optional<SpirvSampledImage> result;
            for(size_t k=first;k<last;++k) {
                const uint32_t variable=variables[k].second;
                auto var=definition(variable,59);if(var[3]!=0)invalid(); // UniformConstant
                auto ptr=definition(var[1],32);if(ptr[2]!=0)invalid();
                auto type=look(ptr[3]);
                if(!type.empty() && (type[0]&65535)==27)type=look(type[2]);
                if(type.empty() || (type[0]&65535)!=25 || (type[3]!=1 && type[3]!=3) || type[5]>1 || type[6]>1 || type[7]!=1 ||
                   (type[3]==3 && (type[5] || type[6])))invalid();
                const SpirvSampledImage shaped{type[3]==3,type[6]!=0,type[3]==1 && type[5]!=0};
                if(result && (result->cube!=shaped.cube || result->multisampled!=shaped.multisampled || result->arrayed!=shaped.arrayed))invalid();
                result=shaped;
            }
            entry.image=result;
        } catch(const Error&) {entry.invalid=true;}
        out.push_back(entry);
        first=last;
    }
    return out;
}
struct ModuleKey {
    uint64_t digest;size_t size;
    bool operator==(const ModuleKey& other) const {return digest==other.digest && size==other.size;}
};
struct ModuleKeyHash {size_t operator()(const ModuleKey& key) const {return size_t((key.digest^key.size)*0xFF51AFD7ED558CCDull);}};
struct SharedScans {
    std::shared_mutex mutex;
    std::unordered_map<ModuleKey,std::shared_ptr<const ModuleScan>,ModuleKeyHash> modules;
};
SharedScans& shared_scans() {static SharedScans scans;return scans;}
// The program's answer for one set / binding from the shared memo (scanning the program on its first question).
std::optional<SpirvSampledImage> shared_sampled_image(std::span<const uint32_t> code,uint32_t set,uint32_t binding,uint64_t digest) {
    auto& scans=shared_scans();
    const ModuleKey key{digest,code.size()};
    std::shared_ptr<const ModuleScan> scan;
    {
        std::shared_lock lock(scans.mutex);
        if(const auto found=scans.modules.find(key);found!=scans.modules.end())scan=found->second;
    }
    if(!scan) {
        auto made=std::make_shared<const ModuleScan>(scan_module_sampled_images(code));   // a malformed program throws and is not remembered
        std::unique_lock lock(scans.mutex);
        if(scans.modules.size()>=16384u)scans.modules.clear();
        scan=scans.modules.emplace(key,std::move(made)).first->second;
    }
    for(const auto& entry:*scan)
        if(entry.set==set && entry.binding==binding) {
            if(entry.invalid)throw Error(ErrorCode::invalid_input,"Native sampled image binding is malformed or unsupported");
            return entry.image;
        }
    return std::nullopt;
}
}
bool& spirv_shared_scan_setting() {static bool on=false;return on;}
bool& first_sight_quiet_setting() {static bool on=false;return on;}
bool& preupload_views_setting() {static bool on=false;return on;}
std::optional<SpirvSampledImage> spirv_sampled_image(std::span<const uint32_t> code,uint32_t set,uint32_t binding,uint64_t digest) {
    if(!digest)return scan_sampled_image(code,set,binding);
    struct Key {
        uint64_t digest;size_t size;uint32_t set,binding;
        bool operator==(const Key& other) const {return digest==other.digest && size==other.size && set==other.set && binding==other.binding;}
    };
    struct KeyHash {
        size_t operator()(const Key& key) const {return size_t((key.digest^(uint64_t(key.set)<<56)^(uint64_t(key.binding)*0x9E3779B97F4A7C15ull))*0xFF51AFD7ED558CCDull);}
    };
    thread_local std::unordered_map<Key,std::optional<SpirvSampledImage>,KeyHash> memo;
    const Key key{digest,code.size(),set,binding};
    // A direct-mapped front for the map: the conversion pool asks every translated draw's texture bindings (~4.5 cpu-s of the Deck's pool in
    // the map's lookups, dk265-cpu).
    struct Slot {Key key{};std::optional<SpirvSampledImage> value;bool used=false;};
    thread_local std::array<Slot,1024> slots;
    Slot& slot=slots[KeyHash{}(key)>>54];
    if(slot.used && slot.key==key)return slot.value;
    if(const auto found=memo.find(key);found!=memo.end()) {slot={key,found->second,true};return found->second;}
    const auto result=spirv_shared_scan_setting()?shared_sampled_image(code,set,binding,digest):
                      scan_sampled_image(code,set,binding);   // a malformed program throws and is not remembered
    memo.emplace(key,result);
    return result;
}
std::optional<bool> spirv_image_multisampled(std::span<const uint32_t> code,uint32_t set,uint32_t binding,uint64_t digest) {
    const auto image=spirv_sampled_image(code,set,binding,digest);
    if(!image)return {};
    if(image->cube)throw Error(ErrorCode::invalid_input,"Native shadow requires a 2D sampled image");
    return image->multisampled;
}
}
namespace thps::native_renderer {
namespace {
// What a program declares at one descriptor set: the bindings whose variables are images (sampled by a texture slot) and the bindings whose variables
// are blocks (a constant or storage buffer). Both are needed together - the layout must declare every one of them with the right type, and the bind loop
// must write every one before the draw.
struct DeclaredBindings {std::vector<std::uint32_t> sampled,buffers;};
DeclaredBindings scan_declared_bindings(std::span<const std::uint32_t> code,std::uint32_t set) {
    const auto invalid=[](){throw Error(ErrorCode::invalid_input,"Native declared binding is malformed or unsupported");};
    if(code.size()<5 || code[0]!=0x07230203 || !code[3] || code[4])invalid();
    struct Node {std::span<const std::uint32_t> definition;std::optional<std::uint32_t> set,binding;};
    std::unordered_map<std::uint32_t,Node> nodes;
    const auto node=[&](std::uint32_t id)->Node& {if(!id || id>=code[3])invalid();return nodes[id];};
    for(std::size_t i=5;i<code.size();) {
        const auto n=code[i]>>16,op=code[i]&65535;
        if(!n || n>code.size()-i)invalid();
        const auto w=code.subspan(i,n);
        if(op==71 && n>=3) {   // OpDecorate: Binding (33), DescriptorSet (34).
            if((w[2]==33 || w[2]==34) && n==4) {
                auto& v=node(w[1]);auto& dst=w[2]==33?v.binding:v.set;
                if(!dst)dst=w[3];
            }
        } else if(op==25 || op==27 || op==32 || op==59) {
            auto& v=node(w[op==59?2:1]);if(v.definition.empty())v.definition=w;
        }
        i+=n;
    }
    DeclaredBindings result;
    for(const auto& [id,v]:nodes) {
        if(v.set!=set || !v.binding || v.definition.empty())continue;
        if((v.definition[0]&65535)!=59)continue;                 // OpVariable
        auto ptr=node(v.definition[1]).definition;if(ptr.empty())continue;
        const std::uint32_t storage_class=v.definition[3];
        if(storage_class==0u) {                                  // UniformConstant: image or sampler
            auto type=node(ptr[3]).definition;
            if(!type.empty() && (type[0]&65535)==27)type=node(type[2]).definition;   // OpTypeSampledImage -> its image
            if(!type.empty() && (type[0]&65535)==25)result.sampled.push_back(*v.binding);
        } else if(storage_class==2u || storage_class==12u) {
            // Uniform or StorageBuffer: a block. The pointee is usually an OpTypeStruct, but an array of blocks is legal and was missed when the check
            // required a struct - those packets got a texture binding at a block's slot (07990).
            result.buffers.push_back(*v.binding);
        }
    }
    for(auto* list:{&result.sampled,&result.buffers}) {
        std::sort(list->begin(),list->end());
        list->erase(std::unique(list->begin(),list->end()),list->end());
    }
    return result;
}
// The scan walks every word and builds a node map, and a draw asks per shader, so the answer is memoised per artifact digest (hashed: a heavy
// frame asks ~6,500 times over a few hundred programs, and a linear memo walked it all each time).
struct DigestKey {
    std::uint64_t digest;std::size_t size;std::uint32_t set;
    bool operator==(const DigestKey& other) const {return digest==other.digest && size==other.size && set==other.set;}
};
struct DigestKeyHash {
    std::size_t operator()(const DigestKey& key) const {return std::size_t((key.digest^(std::uint64_t(key.set)<<56)^key.size)*0xFF51AFD7ED558CCDull);}
};
const DeclaredBindings& declared_bindings_for(std::span<const std::uint32_t> code,std::uint32_t set,std::uint64_t digest) {
    thread_local std::unordered_map<DigestKey,DeclaredBindings,DigestKeyHash> memo;
    const DigestKey key{digest,code.size(),set};
    if(digest!=0u)
        if(const auto found=memo.find(key);found!=memo.end())return found->second;
    DeclaredBindings result=scan_declared_bindings(code,set);
    if(digest==0u) {
        // No digest to key on: the answer lives until the next digestless call, which is one draw's scope.
        thread_local DeclaredBindings scratch;
        scratch=std::move(result);
        return scratch;
    }
    if(memo.size()>=4096u)memo.clear();
    return memo.emplace(key,std::move(result)).first->second;
}
}  // namespace
std::vector<std::uint32_t> spirv_sampled_bindings(std::span<const std::uint32_t> code,uint32_t set,uint64_t digest) {
    return declared_bindings_for(code,set,digest).sampled;
}
std::vector<std::uint32_t> spirv_buffer_bindings(std::span<const std::uint32_t> code,uint32_t set,uint64_t digest) {
    return declared_bindings_for(code,set,digest).buffers;
}
std::vector<std::uint32_t> spirv_vertex_input_locations(std::span<const std::uint32_t> code,uint64_t digest) {
    // The input locations the vertex program declares, memoised per digest: the pipeline is rebuilt per packet and this walks every word.
    thread_local std::unordered_map<DigestKey,std::vector<std::uint32_t>,DigestKeyHash> memo;
    const DigestKey key{digest,code.size(),0u};
    if(digest!=0u)
        if(const auto found=memo.find(key);found!=memo.end())return found->second;
    const auto invalid=[](){throw Error(ErrorCode::invalid_input,"Native vertex interface is malformed or unsupported");};
    if(code.size()<5 || code[0]!=0x07230203 || !code[3] || code[4])invalid();
    std::unordered_map<std::uint32_t,std::uint32_t> locations,storage;   // variable id -> location, and -> storage class
    for(std::size_t i=5;i<code.size();) {
        const auto n=code[i]>>16,op=code[i]&65535;
        if(!n || n>code.size()-i)invalid();
        if(op==71 && n==4 && code[i+2]==30) locations.emplace(code[i+1],code[i+3]);   // OpDecorate ... Location
        else if(op==59 && n>=4) storage.emplace(code[i+2],code[i+3]);                 // OpVariable
        i+=n;
    }
    std::vector<std::uint32_t> result;
    for(const auto& [id,location]:locations)
        if(const auto found=storage.find(id);found!=storage.end() && found->second==1u)result.push_back(location);
    std::sort(result.begin(),result.end());
    result.erase(std::unique(result.begin(),result.end()),result.end());
    if(digest!=0u) {
        if(memo.size()>=4096u)memo.clear();
        memo.emplace(key,result);
    }
    return result;
}
}
