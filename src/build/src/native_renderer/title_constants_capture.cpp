#include "title_constants_capture.h"
#include "renderer.h"
#include <bit>
#include <cstring>
#include <fstream>
namespace thps::native_renderer {
TitleShaderConstants load_title_constants_capture(const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    std::ifstream file(path,std::ios::binary|std::ios::ate);const auto size=file.tellg();
    if(!file || size<4284 || size>80*1024) throw Error(ErrorCode::invalid_input,"Invalid title constant capture size");
    std::vector<uint8_t> data(size);file.seekg(0);file.read(reinterpret_cast<char*>(data.data()),size);
    if(!file || std::memcmp(data.data(),"THP8SD01",8)) throw Error(ErrorCode::invalid_input,"Invalid title constant capture");
    size_t offset=8;
    auto word=[&]() {if(data.size()-offset<4) throw Error(ErrorCode::invalid_input,"Truncated capture header");
        uint32_t value;std::memcpy(&value,data.data()+offset,4);offset+=4;return value;};
    word();word();word();const uint32_t source=word(),record_bytes=word(),chunk_count=word();
    if(record_bytes>4096 || chunk_count>64 || data.size()-offset<4096+156+record_bytes)
        throw Error(ErrorCode::invalid_input,"Invalid capture section extent");
    std::array<uint32_t,1024> bank;
    for(auto& value:bank) {const auto* p=data.data()+offset;value=uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];offset+=4;}
    offset+=156; // Raw shader identity is checked independently by the offline receipt.
    auto records=std::span(data).subspan(offset,record_bytes);offset+=record_bytes;
    struct Chunk {uint32_t address;std::span<const uint8_t> bytes;};
    std::vector<Chunk> chunks;
    for(uint32_t i=0;i<chunk_count;++i) {
        const auto address=word(),bytes=word();
        if(bytes>8192 || bytes>data.size()-offset) throw Error(ErrorCode::invalid_input,"Truncated capture source");
        chunks.push_back({address,std::span(data).subspan(offset,bytes)});offset+=bytes;
    }
    if(offset!=data.size()) throw Error(ErrorCode::invalid_input,"Trailing capture data");
    struct Reads {const std::vector<Chunk>& chunks;size_t next=0;} reads{chunks};
    auto read=[](void* context,uint32_t address,void* out,size_t bytes) {
        auto& reads=*static_cast<Reads*>(context);
        if(reads.next==reads.chunks.size()) return false;
        const auto& chunk=reads.chunks[reads.next];
        if(chunk.address!=address || chunk.bytes.size()!=bytes) return false;
        std::memcpy(out,chunk.bytes.data(),bytes);++reads.next;return true;
    };
    TitleShaderConstants state;state.write(0,bank);state.load_defaults(records,source,read,&reads);
    if(reads.next!=chunks.size()) throw Error(ErrorCode::invalid_input,"Unconsumed capture source chunks");
    return state;
}
}
