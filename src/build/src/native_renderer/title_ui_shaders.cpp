#include "title_ui_shaders.h"
#include "title_shader_source.h"
#include "renderer.h"
#include <fstream>
namespace thps::native_renderer {
namespace {
std::vector<uint32_t> load(const std::filesystem::path& path,size_t maximum) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);auto size=f.tellg();
    if(!f || size<=0 || size>std::streamoff(maximum) || size%4) throw Error(ErrorCode::invalid_input,"Prepared UI shader file size");
    std::vector<uint8_t> bytes(size);f.seekg(0);f.read(reinterpret_cast<char*>(bytes.data()),size);
    if(!f) throw Error(ErrorCode::invalid_input,"Prepared UI shader file read");
    std::vector<uint32_t> words(bytes.size()/4);
    for(size_t i=0;i<words.size();++i) {auto* p=bytes.data()+i*4;words[i]=uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
    return words;
}
}
std::vector<uint32_t> copy_title_ui_shader(uint32_t object,bool pixel,uint32_t expected_words,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context) {
    if(!object || (pixel?(expected_words!=15 && expected_words!=27):(expected_words!=39 && expected_words!=45)))
        throw Error(ErrorCode::unsupported,"Unknown title UI shader size");
    return pixel?copy_title_pixel_shader_source(object,expected_words,virtual_read,physical_read,context):
        copy_title_vertex_shader_variant(object,0,expected_words,virtual_read,physical_read,context);
}
void bind_title_ui_shaders(DrawPacket& packet,uint32_t vertex_object,uint32_t pixel_object,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,const std::filesystem::path& artifacts) {
    const bool dual=packet.stride==36;
    if(!dual && packet.stride!=28) throw Error(ErrorCode::unsupported,"Unknown title shader layout");
    const char* stem=dual?"ui_dual":"ui_dd";
    auto vs=copy_title_ui_shader(vertex_object,false,dual?45:39,virtual_read,physical_read,context);
    auto ps=copy_title_ui_shader(pixel_object,true,dual?27:15,virtual_read,physical_read,context);
    if(vs!=load(artifacts/(std::string(stem)+".vert.source"),65536) || ps!=load(artifacts/(std::string(stem)+".frag.source"),65536))
        throw Error(ErrorCode::unsupported,"Live shader differs from prepared source");
    auto vertex=load(artifacts/(std::string(stem)+".vert.spv"),1048576);
    auto pixel=load(artifacts/(std::string(stem)+".frag.spv"),1048576);
    for(const auto* code:{&vertex,&pixel}) if(code->size()<5 || code->front()!=0x07230203)
        throw Error(ErrorCode::invalid_input,"Prepared UI artifact is not SPIR-V");
    packet.vertex_shader.source_hash=dual?0x8AD8A17EC2D63185ull:0xDD3D2FB34BD5D585ull;
    packet.pixel_shader.source_hash=dual?0xC58F737150D97311ull:0x9567C79307ACC6F5ull;
    packet.vertex_shader.source_words=std::move(vs);packet.pixel_shader.source_words=std::move(ps);
    packet.vertex_shader.spirv=std::move(vertex);packet.pixel_shader.spirv=std::move(pixel);
    packet.abi=DrawPacket::Abi::retail_ui_v1;
}
void bind_prepared_title_ui_shaders(DrawPacket& packet,uint64_t vertex_hash,uint64_t pixel_hash,
    const std::filesystem::path& artifacts) {
    const bool dual=packet.stride==36;
    if((!dual && packet.stride!=28) ||
       vertex_hash!=(dual?0x8AD8A17EC2D63185ull:0xDD3D2FB34BD5D585ull) ||
       pixel_hash!=(dual?0xC58F737150D97311ull:0x9567C79307ACC6F5ull))
        throw Error(ErrorCode::unsupported,"Live UI shader hashes outside prepared pair");
    const char* stem=dual?"ui_dual":"ui_dd";
    packet.vertex_shader.source_hash=vertex_hash;packet.pixel_shader.source_hash=pixel_hash;
    packet.vertex_shader.source_words=load(artifacts/(std::string(stem)+".vert.source"),65536);
    packet.pixel_shader.source_words=load(artifacts/(std::string(stem)+".frag.source"),65536);
    packet.vertex_shader.spirv=load(artifacts/(std::string(stem)+".vert.spv"),1048576);
    packet.pixel_shader.spirv=load(artifacts/(std::string(stem)+".frag.spv"),1048576);
    for(const auto* code:{&packet.vertex_shader.spirv,&packet.pixel_shader.spirv})
        if(code->size()<5 || code->front()!=0x07230203)
            throw Error(ErrorCode::invalid_input,"Prepared UI artifact is not SPIR-V");
    packet.abi=DrawPacket::Abi::retail_ui_v1;
}
}
