#include "title_shader_capture.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <atomic>
#include <fstream>
#include <cstring>
#include <stdexcept>
REXCVAR_DEFINE_STRING(native_title_shader_capture_path,"","Guest",
    "Diagnostic only: private file prefix for bounded title shader-default inputs");
namespace thps::native_renderer {
void capture_title_shader_defaults(uint32_t device,ReadUiBytes read,ReadUiBytes physical,void* context) noexcept {
    const auto path=REXCVAR_GET(native_title_shader_capture_path);
    if(path.empty()) return;
    static std::atomic<uint32_t> attempts{0};
    const uint32_t attempt=attempts.fetch_add(1);
    if(attempt>=8) return;
    try {
        auto bytes=[&](ReadUiBytes reader,uint64_t address,size_t size) {
            if(address>UINT32_MAX || size>65536 || address+size>uint64_t(UINT32_MAX)+1) throw std::runtime_error("range");
            std::vector<uint8_t> result(size);
            if(!reader(context,uint32_t(address),result.data(),size)) throw std::runtime_error(std::string(reader==physical?"physical":"virtual")+" read at "+std::to_string(address)+" size "+std::to_string(size));
            return result;
        };
        auto be=[](const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];};
        auto word=[&](uint64_t address){auto value=bytes(read,address,4);return be(value.data());};
        const uint32_t vs=word(uint64_t(device)+12420),ps=word(uint64_t(device)+12416);
        if(!vs || !ps) throw std::runtime_error("missing shader");
        const uint64_t metadata=uint64_t(vs)+872;
        const uint32_t encoded=word(metadata+8),source=word(uint64_t(vs)+28),relative=word(metadata+20);
        if(encoded!=64+156 || !relative) throw std::runtime_error("not DD sized/defaulted");
        const uint64_t block=metadata+relative;
        const uint32_t length=word(block+24);
        if(length>4096) throw std::runtime_error("default section budget");
        auto records=bytes(read,block+32,length);
        auto bank=bytes(read,uint64_t(device)+1792,4096);
        auto code=bytes(physical,(source&0x1fffffff)+0x1040,156);
        // Diagnostic, logged and written beside the capture; the THP8SD01 format is unchanged. The draw-time reader's
        // program address (title_scene_inputs.cpp: variant from the PS and +872 flags, offset and size from the program's
        // metadata, the 0xE0000000 mapping) is compared with the fixed +0x1040 above, byte for byte.
        try {
            const auto mapped_of=[](uint32_t raw){return (raw&0x1ffffffeu)+(((raw>>20)+512u)&0x1000u);};
            const uint32_t variant=(!ps && (word(uint64_t(vs)+872)&0x20u))?1u:0u;
            const uint32_t relative=word(uint64_t(vs)+896+variant*8u);
            const uint64_t meta=uint64_t(vs)+relative+872u;
            const uint32_t offset=word(meta),size=word(meta+4);
            const uint32_t mapped=mapped_of(source+offset);
            bool same=false;
            if(size==156) same=bytes(physical,mapped,size)==code;
            REXLOG_INFO("native title shader program: attempt={} variant={} relative={} offset={:#x} size={} source={:08X} mapped={:08X} fixed={:08X} same_bytes={}",
                attempt,variant,relative,offset,size,source,mapped,(source&0x1fffffffu)+0x1040u,same);
            const uint32_t pixel_source=word(uint64_t(ps)+24),pixel_relative=word(uint64_t(ps)+64);
            const uint64_t pixel_meta=uint64_t(ps)+pixel_relative+40u;
            const uint32_t pixel_offset=word(pixel_meta),pixel_size=word(pixel_meta+4);
            const uint32_t pixel_mapped=mapped_of(pixel_source+pixel_offset);
            REXLOG_INFO("native title pixel program: attempt={} relative={} offset={:#x} size={} source={:08X} mapped={:08X} fixed={:08X}",
                attempt,pixel_relative,pixel_offset,pixel_size,pixel_source,pixel_mapped,(pixel_source&0x1fffffffu)+0x1040u);
            if(pixel_size && pixel_size<=65536) {
                const auto pixel=bytes(physical,pixel_mapped,pixel_size);
                std::ofstream pout(path+"-"+std::to_string(attempt)+".ps.bin",std::ios::binary);
                pout.write(reinterpret_cast<const char*>(pixel.data()),pixel.size());
            }
        } catch(const std::exception& e) {REXLOG_WARN("native title shader program: diagnostic rejected attempt={} reason={}",attempt,e.what());}
        struct Chunk {uint32_t address;std::vector<uint8_t> data;};
        std::vector<Chunk> chunks;
        size_t total=0;
        for(size_t offset=0;offset<records.size();) {
            if(records.size()-offset<4) throw std::runtime_error("short default header");
            auto* p=records.data()+offset;
            const uint32_t count=uint32_t(p[2])<<8|p[3];
            if(!count) break;
            if(records.size()-offset<8 || count>2048 || chunks.size()>=64) throw std::runtime_error("default bounds");
            const uint64_t address=uint64_t(source)+be(p+4);
            if(address>UINT32_MAX) throw std::runtime_error("source wrap");
            const uint32_t raw=uint32_t(address),location=(raw&0x1fffffff)+(((raw>>20)+512)&0x1000);
            total+=count*4;if(total>65536) throw std::runtime_error("payload budget");
            chunks.push_back({location,bytes(physical,location,count*4)});offset+=8;
        }
        if(word(uint64_t(device)+12420)!=vs || word(uint64_t(device)+12416)!=ps)
            throw std::runtime_error("shader identity changed");
        std::ofstream out(path+"-"+std::to_string(attempt)+".bin",std::ios::binary);
        out.write("THP8SD01",8);
        auto put=[&](uint32_t value){const uint8_t b[]={uint8_t(value),uint8_t(value>>8),uint8_t(value>>16),uint8_t(value>>24)};out.write(reinterpret_cast<const char*>(b),4);};
        for(uint32_t value:{device,vs,ps,source,uint32_t(records.size()),uint32_t(chunks.size())}) put(value);
        for(const auto* payload:{&bank,&code,&records}) out.write(reinterpret_cast<const char*>(payload->data()),payload->size());
        for(const auto& chunk:chunks) {put(chunk.address);put(uint32_t(chunk.data.size()));out.write(reinterpret_cast<const char*>(chunk.data.data()),chunk.data.size());}
        out.close();if(!out) throw std::runtime_error("write failed");
        REXLOG_INFO("native title shader defaults: captured attempt={} chunks={} bytes={}",attempt,chunks.size(),total);
    } catch(const std::exception& e) {REXLOG_WARN("native title shader defaults: rejected attempt={} reason={}",attempt,e.what());}
    catch(...) {REXLOG_WARN("native title shader defaults: rejected attempt={}",attempt);}
}
}
