#pragma once

#include "renderer.h"
#include <cstring>
#include <span>
#include <vector>

namespace thps::native_renderer {
// Lossless archive framing around the unchanged live packet bytes. Repeated
// 32-bit words cover RGBA clears and float depth buffers without interpreting
// them or replacing snapshot initialization with a different clear operation.
inline std::vector<uint8_t> pack_archive_words(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> packed;
    const auto word=[&](size_t i){uint32_t value;std::memcpy(&value,bytes.data()+i*4,4);return value;};
    const auto emit=[&](uint32_t value){const auto* p=reinterpret_cast<const uint8_t*>(&value);packed.insert(packed.end(),p,p+4);};
    const auto words=bytes.size()/4;
    size_t literal=0,i=0;
    const auto flush=[&](size_t end){if(end==literal)return;emit(uint32_t(end-literal));
        packed.insert(packed.end(),bytes.begin()+literal*4,bytes.begin()+end*4);};
    while(i<words) {
        const auto value=word(i);
        if(i+2<words && word(i+1)==value && word(i+2)==value) {
            flush(i);size_t end=i+3;
            while(end<words && word(end)==value)++end;
            emit(0x80000000u|uint32_t(end-i));emit(value);literal=i=end;
        } else ++i;
    }
    flush(words);
    packed.insert(packed.end(),bytes.begin()+words*4,bytes.end());
    return packed;
}
inline std::vector<uint8_t> unpack_archive_words(std::span<const uint8_t> packed,size_t size) {
    // The caller admits the expanded packet and frame budgets before calling.
    std::vector<uint8_t> bytes(size);size_t input=0,output=0;
    const auto read=[&](){if(packed.size()-input<4)throw Error(ErrorCode::invalid_input,"Truncated archive word block");
        uint32_t value;std::memcpy(&value,packed.data()+input,4);input+=4;return value;};
    while(output<size/4) {
        const auto token=read(),count=token&0x7fffffffu;
        if(!count || count>size/4-output)throw Error(ErrorCode::invalid_input,"Archive word block bounds");
        if(token&0x80000000u) {
            const auto value=read();
            for(size_t end=output+count;output<end;++output)std::memcpy(bytes.data()+output*4,&value,4);
        } else {
            const auto length=size_t(count)*4;
            if(length>packed.size()-input)throw Error(ErrorCode::invalid_input,"Truncated archive literal block");
            std::memcpy(bytes.data()+output*4,packed.data()+input,length);input+=length;output+=count;
        }
    }
    const auto tail=size%4;
    if(packed.size()-input!=tail)throw Error(ErrorCode::invalid_input,"Archive word block trailing bytes");
    if(tail)std::memcpy(bytes.data()+output*4,packed.data()+input,tail);
    return bytes;
}
}
