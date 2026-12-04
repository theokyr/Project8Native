#include "title_shader_source.h"
#include "renderer.h"
#include <algorithm>

namespace thps::native_renderer {
namespace {
uint32_t be(const uint8_t* p) {
    return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];
}
void read(ReadUiBytes callback,void* context,uint64_t address,void* output,size_t size) {
    if(!callback || !size || address+size>uint64_t(UINT32_MAX)+1)
        throw Error(ErrorCode::invalid_input,"Title shader source read bounds");
    if(!callback(context,uint32_t(address),output,size))
        throw Error(ErrorCode::invalid_input,"Title shader source read failed");
}
uint32_t source_physical(uint32_t object,bool pixel,uint32_t variant,
    uint32_t expected_words,ReadUiBytes virtual_read,void* context) {
    if(!object || !expected_words || expected_words>16384 || variant>1)
        throw Error(ErrorCode::invalid_input,"Title shader object/variant/size bounds");
    auto word=[&](uint64_t address) {
        uint8_t bytes[4];read(virtual_read,context,address,bytes,sizeof(bytes));return be(bytes);
    };
    const uint32_t source=word(uint64_t(object)+(pixel?24:28));
    const uint32_t relative=word(uint64_t(object)+(pixel?64:896+variant*8));
    // Bound metadata traversal independently of the trusted prepared code size.
    if(relative>65536 || (relative&3))
        throw Error(ErrorCode::invalid_input,"Title shader metadata offset bounds");
    const uint64_t metadata=uint64_t(object)+relative+(pixel?40:872);
    const uint32_t offset=word(metadata),size=word(metadata+4);
    if(size!=expected_words*4)
        throw Error(ErrorCode::unsupported,"Unexpected title shader source size");
    const uint64_t raw=uint64_t(source)+offset;
    if(raw>UINT32_MAX || (raw&3))
        throw Error(ErrorCode::invalid_input,"Title shader address overflow/alignment");
    const uint32_t physical=(uint32_t(raw)&0x1ffffffe)+(((uint32_t(raw)>>20)+512)&0x1000);
    if(uint64_t(physical)+size>0x20000000)
        throw Error(ErrorCode::invalid_input,"Title shader physical range bounds");
    return physical;
}
std::vector<uint32_t> copy_source(uint32_t object,bool pixel,uint32_t variant,
    uint32_t expected_words,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context) {
    const uint32_t physical=source_physical(object,pixel,variant,expected_words,virtual_read,context);
    const uint32_t size=expected_words*4;
    // Read straight into the result and swap in place: a staging byte vector cost a second allocation, zero fill and copy a draw.
    std::vector<uint32_t> result(expected_words);
    read(physical_read,context,physical,result.data(),size);
    for(auto& value:result) value=be(reinterpret_cast<const uint8_t*>(&value));
    return result;
}
}
uint32_t title_shader_source_physical(uint32_t object,bool pixel,uint32_t variant,uint32_t expected_words,
    ReadUiBytes virtual_read,void* context) {
    return source_physical(object,pixel,variant,expected_words,virtual_read,context);
}
std::vector<uint32_t> copy_title_vertex_shader_variant(uint32_t object,uint32_t variant,
    uint32_t expected_words,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context) {
    return copy_source(object,false,variant,expected_words,virtual_read,physical_read,context);
}
uint32_t title_vertex_shader_variant_words(uint32_t object,uint32_t variant,
    ReadUiBytes virtual_read,void* context) {
    if(!object || variant>1)throw Error(ErrorCode::invalid_input,"Title shader object/variant bounds");
    const auto word=[&](uint64_t address) {uint8_t bytes[4];read(virtual_read,context,address,bytes,4);return be(bytes);};
    const uint32_t relative=word(uint64_t(object)+896+variant*8);
    if(relative>65536 || (relative&3))throw Error(ErrorCode::invalid_input,"Title shader metadata offset bounds");
    const uint32_t bytes=word(uint64_t(object)+relative+876);
    if(!bytes || bytes>65536 || (bytes&3))throw Error(ErrorCode::invalid_input,"Title shader size bounds");
    return bytes/4;
}
std::vector<uint32_t> copy_title_pixel_shader_source(uint32_t object,uint32_t expected_words,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context) {
    return copy_source(object,true,0,expected_words,virtual_read,physical_read,context);
}
std::vector<uint32_t> copy_title_vertex_shader_output(uint32_t object,uint32_t variant,
    uint32_t expected_words,uint32_t destination,ReadUiBytes virtual_read,void* context) {
    if(!object || variant>1 || !expected_words || expected_words>16384 || !destination || (destination&3))
        throw Error(ErrorCode::invalid_input,"Title shader patch output bounds");
    const auto word=[&](uint64_t address) {uint8_t bytes[4];read(virtual_read,context,address,bytes,4);return be(bytes);};
    const auto relative=word(uint64_t(object)+896+variant*8);
    if(relative>65536 || (relative&3) || word(uint64_t(object)+relative+876)!=expected_words*4)
        throw Error(ErrorCode::invalid_input,"Title shader patch output metadata");
    std::vector<uint8_t> bytes(expected_words*4);
    read(virtual_read,context,destination,bytes.data(),bytes.size());
    std::vector<uint32_t> result(expected_words);
    for(size_t i=0;i<result.size();++i)result[i]=be(bytes.data()+i*4);
    return result;
}
void TitleFinalizedVertexShaderLibrary::update(uint32_t object,uint32_t variant,
    std::span<const uint32_t> before,std::span<const uint32_t> after) {
    if(!object || variant>1 || before.empty() || before.size()!=after.size())
        throw Error(ErrorCode::invalid_input,"Finalized vertex shader cache update");
    const auto key=std::pair{object,variant};
    auto found=entries.find(key);
    if(found==entries.end()) {
        if(entries.size()>=capacity)throw Error(ErrorCode::backpressure,"Finalized vertex shader cache budget");
        found=entries.emplace(key,Entry{{before.begin(),before.end()}, {}}).first;
    }
    const auto equal=[&](const auto& value) {return std::equal(before.begin(),before.end(),value.begin(),value.end());};
    if(!equal(found->second.baseline) && std::none_of(found->second.finalized.begin(),found->second.finalized.end(),equal))
        found->second=Entry{{before.begin(),before.end()}, {}};
    const auto same_after=[&](const auto& value) {return std::equal(after.begin(),after.end(),value.begin(),value.end());};
    if(same_after(found->second.baseline) || std::any_of(found->second.finalized.begin(),found->second.finalized.end(),same_after))return;
    if(found->second.finalized.size()>=16)throw Error(ErrorCode::backpressure,"Finalized vertex shader variant budget");
    found->second.finalized.emplace_back(after.begin(),after.end());
}
std::optional<std::vector<uint32_t>> TitleFinalizedVertexShaderLibrary::select(uint32_t object,uint32_t variant,
    std::span<const uint32_t> exact) const {
    if(!object || variant>1 || exact.empty())throw Error(ErrorCode::invalid_input,"Finalized vertex shader selection");
    const auto found=entries.find({object,variant});if(found==entries.end())return {};
    const auto equal=[&](const auto& value) {return std::equal(exact.begin(),exact.end(),value.begin(),value.end());};
    if(equal(found->second.baseline))return found->second.baseline;
    const auto selected=std::find_if(found->second.finalized.begin(),found->second.finalized.end(),equal);
    if(selected==found->second.finalized.end())return {};
    return *selected;
}
std::optional<std::vector<uint32_t>> TitleFinalizedVertexShaderLibrary::unique_finalized(
    uint32_t object,uint32_t variant,std::span<const uint32_t> baseline) const {
    if(!object || variant>1 || baseline.empty())throw Error(ErrorCode::invalid_input,"Finalized vertex shader CPU selection");
    const auto found=entries.find({object,variant});
    if(found==entries.end() || found->second.baseline.size()!=baseline.size() ||
       !std::equal(baseline.begin(),baseline.end(),found->second.baseline.begin()) ||
       found->second.finalized.size()!=1)return {};
    return found->second.finalized.front();
}
}
