#include "title_indexed_geometry.h"
#include "renderer.h"
#include <algorithm>
#include <array>

namespace thps::native_renderer {
namespace {
constexpr std::array<uint32_t,4> swaps={0,1,3,2};
void require(bool value,const char* message) {
    if(!value) throw Error(ErrorCode::invalid_input,message);
}
std::vector<uint8_t> read_range(ReadUiBytes read,void* context,uint32_t address,size_t size) {
    require(read && size && uint64_t(address)+size<=0x20000000,"Indexed geometry physical read bounds");
    std::vector<uint8_t> bytes(size);bool copied=false;
    try {copied=read(context,address,bytes.data(),size);}
    catch(...) {throw Error(ErrorCode::invalid_input,"Indexed geometry reader threw");}
    require(copied,"Indexed geometry read failed");return bytes;
}
}
std::vector<uint32_t> decode_title_index_values(std::span<const uint8_t> source,
    uint32_t offset,uint32_t count,uint32_t element,uint32_t endian) {
    require((element==2 || element==4) && endian<4 && count && count<=65536 && !(offset%element),
        "Invalid index value range");
    const uint32_t group=endian==0?1:endian==1?2:4;
    const uint64_t end=uint64_t(offset)+uint64_t(count)*element;
    require(((end+group-1)&~uint64_t(group-1))<=source.size(),"Index values exceed endian storage group");
    std::vector<uint32_t> result;result.reserve(count);
    for(uint32_t i=0;i<count;++i) {
        uint32_t value=0;
        for(uint32_t byte=0;byte<element;++byte) {
            const size_t at=size_t(offset)+size_t(i)*element+byte;
            value|=uint32_t(source[at^swaps[endian]])<<(byte*8);
        }
        result.push_back(value);
    }
    return result;
}
IndexedGeometry copy_title_indexed_geometry(const TitleIndexRange& input,
    std::span<const TitleVertexRange> streams,ReadUiBytes read,void* context) {
    require((input.element_bytes==2 || input.element_bytes==4) && input.endian<4 &&
        input.index_count && input.index_count<=65536 && !(input.address&3) &&
        uint64_t(input.address)+input.byte_size<=0x20000000,"Invalid title index range");
    require(!streams.empty() && streams.size()<=16,"Invalid title stream count");
    if(input.primitive!=4 && input.primitive!=6 && input.primitive!=13)
        throw Error(ErrorCode::unsupported,"Unimplemented indexed primitive");
    if(input.restart_index && input.primitive!=6)
        throw Error(ErrorCode::unsupported,"Primitive restart requires a strip");
    if(input.restart_index && input.element_bytes==2)
        require(*input.restart_index<=65535,"Restart index exceeds element range");
    require((input.primitive!=4 || input.index_count%3==0) &&
        (input.primitive!=13 || input.index_count%4==0),"Incomplete indexed primitive");
    const uint64_t offset=uint64_t(input.first_index)*input.element_bytes;
    const uint64_t end=offset+uint64_t(input.index_count)*input.element_bytes;
    const uint32_t group=input.endian==0?1:input.endian==1?2:4;
    const uint64_t aligned_start=offset&~uint64_t(group-1),aligned_end=(end+group-1)&~uint64_t(group-1);
    require(aligned_end<=input.byte_size && aligned_end>aligned_start,"Index range exceeds owned buffer");
    const auto source=read_range(read,context,uint32_t(input.address+aligned_start),size_t(aligned_end-aligned_start));
    auto raw=decode_title_index_values(source,uint32_t(offset-aligned_start),input.index_count,input.element_bytes,input.endian);
    IndexedGeometry result;
    result.indices.reserve(size_t(input.index_count)*3);
    if(input.primitive==4) result.indices=raw;
    else if(input.primitive==13) {
        for(size_t i=0;i<raw.size();i+=4)
            for(unsigned corner:{0u,1u,3u,3u,1u,2u}) result.indices.push_back(raw[i+corner]);
    } else {
        uint32_t a=0,b=0,count=0;
        for(uint32_t index:raw) {
            if(input.restart_index && index==*input.restart_index) {count=0;continue;}
            if(count>=2) {
                result.indices.push_back(count&1?b:a);result.indices.push_back(count&1?a:b);
                result.indices.push_back(index);
            }
            a=b;b=index;++count;
        }
    }
    require(!result.indices.empty(),"Indexed input contains no complete triangles");
    const uint64_t vertex_count=uint64_t(*std::max_element(result.indices.begin(),result.indices.end()))+1;
    uint64_t total=0;
    for(const auto& stream:streams) {
        require(stream.stride && stream.stride<=256 && !(stream.stride&3) && stream.endian<4 &&
            !(stream.address&3) && uint64_t(stream.address)+stream.byte_size<=0x20000000,"Invalid title vertex stream");
        const uint64_t size=vertex_count*stream.stride;total+=size;
        require(size<=stream.byte_size && total<=4*1024*1024,"Indexed vertex range exceeds stream/budget");
    }
    // Finish all admission before reading any vertex stream. A failed read
    // discards the whole local result; no accepted stream prefix escapes.
    for(const auto& stream:streams) {
        const auto source=read_range(read,context,stream.address,size_t(vertex_count*stream.stride));
        OwnedVertexStream owned;owned.stride=stream.stride;owned.bytes.resize(source.size());
        for(size_t i=0;i<source.size();++i) owned.bytes[i]=source[i^swaps[stream.endian]];
        result.streams.push_back(std::move(owned));
    }
    return result;
}
}
