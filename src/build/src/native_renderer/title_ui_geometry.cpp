#include "title_ui_geometry.h"
#include "renderer.h"
#include <bit>
#include <cmath>
#include <cstring>
namespace thps::native_renderer {
UiGeometry decode_ui_quads(std::span<const uint8_t> bytes,uint32_t stride,UiByteOrder order) {
    static_assert(std::endian::native==std::endian::little);
    if(order!=UiByteOrder::big_endian && order!=UiByteOrder::little_endian)
        throw Error(ErrorCode::invalid_input,"Invalid UI vertex byte order");
    if((stride!=28 && stride!=36) || bytes.empty() || bytes.size()%stride ||
       bytes.size()/stride>1024 || (bytes.size()/stride)%4)
        throw Error(ErrorCode::invalid_input,"Invalid complete UI quad range");
    UiGeometry result;result.stride=stride;result.vertices.resize(bytes.size());
    for(size_t i=0;i<bytes.size();i+=4) {
        const uint32_t word=order==UiByteOrder::big_endian
            ?uint32_t(bytes[i])<<24|uint32_t(bytes[i+1])<<16|uint32_t(bytes[i+2])<<8|bytes[i+3]
            :uint32_t(bytes[i+3])<<24|uint32_t(bytes[i+2])<<16|uint32_t(bytes[i+1])<<8|bytes[i];
        // Packed color is an integer payload, not a floating-point component.
        if(i%stride!=16 && !std::isfinite(std::bit_cast<float>(word)))
            throw Error(ErrorCode::invalid_input,"Nonfinite title UI vertex component");
        std::memcpy(result.vertices.data()+i,&word,4);
    }
    const uint32_t count=uint32_t(bytes.size()/stride);
    result.indices.reserve(count/4*6);
    // Match the qualified reference quad strip (0,1,3,2). This is a
    // replay compatibility policy, not a claim about hardware decomposition.
    for(uint32_t i=0;i<count;i+=4)
        for(uint32_t corner:{0u,1u,3u,3u,1u,2u}) result.indices.push_back(i+corner);
    return result;
}
UiGeometry copy_title_ui_geometry(const UiSubmitRequest& r,ReadUiBytes read,void* context) {
    const bool text=r.caller_lr==0x8234fd14 && r.vertices==0x827ddb80 && r.stride==28;
    const bool sprite=r.caller_lr==0x82372fe4 && r.vertices==0x82803ac8 && r.vertex_count==4 && (r.stride==28 || r.stride==36);
    const bool auxiliary=r.caller_lr==0x82371868 && r.vertices==0x82803a30 && r.vertex_count==4 && r.stride==28;
    if(!(text || sprite || auxiliary) || r.topology!=13)
        throw Error(ErrorCode::unsupported,"Unknown title UI submit ABI");
    if(!r.vertex_count || r.vertex_count>1024 || r.vertex_count%4 || !read)
        throw Error(ErrorCode::invalid_input,"Invalid title UI submit range/reader");
    const size_t size=size_t(r.vertex_count)*r.stride;
    if(uint64_t(r.vertices)+size>uint64_t(UINT32_MAX)+1)
        throw Error(ErrorCode::invalid_input,"Title UI submit address overflow");
    std::vector<uint8_t> owned(size);
    // One bounded read before the original submit can reuse scratch. Failure
    // never publishes an accepted prefix, even if the reader wrote partial data.
    bool copied=false;
    try {copied=read(context,r.vertices,owned.data(),owned.size());}
    catch(...) {throw Error(ErrorCode::invalid_input,"Title UI geometry reader threw");}
    if(!copied)
        throw Error(ErrorCode::invalid_input,"Title UI geometry read failed");
    return decode_ui_quads(owned,r.stride);
}
void bind_ui_geometry(DrawPacket& packet,UiGeometry&& geometry) {
    packet.stride=geometry.stride;
    packet.vertices=std::move(geometry.vertices);
    packet.indices=std::move(geometry.indices);
}
}
