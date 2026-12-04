#include "title_shader_constants.h"

#include <cstring>
#include "renderer.h"
#include <algorithm>
#include <bit>
namespace thps::native_renderer {
void TitleShaderConstants::write(uint32_t first,std::span<const uint32_t> values) {
    if(values.empty() || first>=2048 || values.size()>2048-first)
        throw Error(ErrorCode::invalid_input,"Invalid title constant write range");
    for(size_t i=0;i<values.size();++i) set_word(first+uint32_t(i),values[i]);
}
bool TitleShaderConstants::copy_vectors(bool pixel_bank,std::span<const uint32_t> registers,std::array<uint32_t,4>* out) const {
    const uint32_t base=pixel_bank?1024:0;
    const Chunk* chunk=nullptr;
    uint32_t chunk_index=UINT32_MAX;
    for(const uint32_t reg:registers) {
        if(reg>=256)return false;
        const uint32_t word=base+reg*4,index=word/chunk_words,at=word%chunk_words;
        if(index!=chunk_index) {chunk_index=index;chunk=chunks_[index].get();}
        if(!chunk || !chunk->has_run(at,4))return false;
        std::memcpy(out++->data(),chunk->words.data()+at,16);
    }
    return true;
}
bool TitleShaderConstants::copy_vector_runs(bool pixel_bank,std::span<const std::pair<uint32_t,uint32_t>> runs,std::array<uint32_t,4>* out) const {
    const uint32_t base=pixel_bank?1024:0;
    for(auto [reg,count]:runs) {
        if(reg>=256 || count>256-reg)return false;   // copy_vectors refuses a register past the bank
        while(count) {
            // The registers of the run left in this chunk (a chunk is 64 registers; a run may cross one).
            const uint32_t word=base+reg*4,index=word/chunk_words,at=word%chunk_words;
            const uint32_t n=std::min(count,(chunk_words-at)/4);
            const Chunk* chunk=chunks_[index].get();
            if(!chunk || !chunk->has_span(at,n*4))return false;
            std::memcpy(out->data(),chunk->words.data()+at,size_t(n)*16);
            out+=n;reg+=n;count-=n;
        }
    }
    return true;
}
std::array<uint32_t,4> TitleShaderConstants::vector(uint32_t index) const {
    // A vector's four words always sit in one chunk: one chunk load and one mask test, not four of each. Translated
    // draws read a few hundred vectors each (5.6% of the conversion pool on the Deck, dk176-cpu).
    const uint32_t first=index*4;
    const auto& chunk=chunks_[first/chunk_words];
    const uint32_t at=first%chunk_words;
    if(!chunk || !chunk->has_run(at,4))
        throw Error(ErrorCode::unsupported,"Unowned title shader constant");
    std::array<uint32_t,4> result;
    std::copy_n(chunk->words.begin()+at,4,result.begin());
    return result;
}
std::array<uint32_t,4> TitleShaderConstants::vertex(uint32_t index) const {
    if(index>=256) throw Error(ErrorCode::invalid_input,"Invalid vertex constant index");
    return vector(index);
}
std::array<uint32_t,4> TitleShaderConstants::pixel(uint32_t index) const {
    if(index>=256) throw Error(ErrorCode::invalid_input,"Invalid pixel constant index");
    return vector(256+index);
}
uint32_t TitleShaderConstants::control(uint32_t index) const {
    if(index>=control_count)throw Error(ErrorCode::invalid_input,"Invalid shader control index");
    if(!control_known(index))throw Error(ErrorCode::unsupported,"Unowned shader control word");
    return control_[index];
}
void TitleShaderConstants::verify_control(std::span<const uint32_t> oracle) const {
    if(oracle.size()!=control_count)throw Error(ErrorCode::invalid_input,"Shader control oracle shape");
    for(uint32_t i=0;i<control_count;++i)
        if(control(i)!=oracle[i])throw Error(ErrorCode::invalid_input,
            ("Shader control differs at word "+std::to_string(i)).c_str());
}
void TitleShaderConstants::emit_control(uint32_t destination,uint64_t dirty,uint32_t source,
                                        ReadUiBytes read,void* context) {
    if(!dirty || destination>=0x4900+control_count || uint64_t(destination)+63<0x4900)return;
    // Every read first, then the writes: a failed read leaves the state as it was.
    std::array<uint32_t,control_count> values;
    std::bitset<control_count> written;
    // 823C1788 emits MSB-first runs. Source positions advance across clean
    // words too. Ignore unrelated register ranges without reading them.
    for(uint32_t bit=0;bit<64;++bit) {
        if(!(dirty&(uint64_t(1)<<(63-bit))))continue;
        const uint64_t target=uint64_t(destination)+bit;
        if(target<0x4900 || target>=0x4900+control_count)continue;
        const uint64_t address=uint64_t(source)+bit*4;
        if(!read || address+4>uint64_t(UINT32_MAX)+1)
            throw Error(ErrorCode::invalid_input,"Shader control source bounds");
        uint8_t bytes[4];bool copied=false;
        try {copied=read(context,uint32_t(address),bytes,4);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Shader control reader threw");}
        if(!copied)throw Error(ErrorCode::invalid_input,"Shader control read failed");
        const auto index=uint32_t(target-0x4900);
        values[index]=uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
        written.set(index);
    }
    for(uint32_t i=0;i<control_count;++i)
        if(written[i]) {control_[i]=values[i];control_known_.set(i);}
}
void TitleShaderConstants::reset() {
    for(auto& chunk:chunks_)chunk.reset();
    control_known_.reset();
}
TitleShaderConstants::Snapshot TitleShaderConstants::snapshot() const {
    Snapshot result{};
    for(uint32_t i=0;i<2048;++i)if(known(i))result[i]=word_value(i);
    for(uint32_t i=0;i<control_count;++i)if(control_known(i))result[2048+i]=control_[i];
    return result;
}
TitleShaderConstants TitleShaderConstants::restore(const Snapshot& value) {
    TitleShaderConstants result;
    for(uint32_t i=0;i<2048;++i)if(value[i])result.set_word(i,*value[i]);
    for(size_t i=0;i<control_count;++i)if(value[2048+i]) {result.control_[i]=*value[2048+i];result.control_known_.set(i);}
    return result;
}
std::optional<uint32_t> TitleShaderConstants::first_difference(const TitleShaderConstants& other) const {
    for(uint32_t i=0;i<2048;++i)
        if(known(i)!=other.known(i) || (known(i) && word_value(i)!=other.word_value(i)))return i;
    for(uint32_t i=0;i<control_count;++i)
        if(control_known(i)!=other.control_known(i) ||
           (control_known(i) && control_[i]!=other.control_[i]))return 2048+i;
    return {};
}
void TitleShaderConstants::write_group_bytes(bool pixel_bank,uint32_t group,const uint8_t* bytes) {
    if(group>=64)throw Error(ErrorCode::invalid_input,"Invalid dirty constant group");
    const uint32_t base=(pixel_bank?1024:0)+group*16;
    for(uint32_t i=0;i<16;++i) {
        const auto* p=bytes+i*4;
        set_word(base+i,uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3]);
    }
}
void TitleShaderConstants::load_dirty_bank(bool pixel_bank,uint64_t dirty,uint32_t bank,
                                          ReadUiBytes read,void* context) {
    if(!dirty) return;
    if(!read || (bank&15) || uint64_t(bank)+4096>uint64_t(UINT32_MAX)+1)
        throw Error(ErrorCode::invalid_input,"Invalid dirty constant bank");
    // Read every dirty run into one staging bank first, then write: a failed read leaves the state as it was. Runs never overlap and never
    // leave the 1024-word bank, so the writes cannot fail.
    std::array<uint8_t,4096> bytes;
    for(uint32_t group=0;group<64;) {
        if(!(dirty&(uint64_t(1)<<(63-group)))) {++group;continue;}
        const uint32_t first=group++;
        while(group<64 && (dirty&(uint64_t(1)<<(63-group)))) ++group;
        bool copied=false;
        try {copied=read(context,bank+first*64,bytes.data()+first*64,(group-first)*64);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Dirty constant reader threw");}
        if(!copied) throw Error(ErrorCode::invalid_input,"Dirty constant read failed");
    }
    const uint32_t base=pixel_bank?1024:0;
    for(uint32_t group=0;group<64;++group) {
        if(!(dirty&(uint64_t(1)<<(63-group))))continue;
        // A group is 16 words of one chunk: the chunk is made private once for its groups. The title marks banks dirty that it rewrote
        // with the same values; a group already known and equal is left alone, so the chunk stays shared.
        std::array<uint32_t,16> values;
        for(uint32_t i=0;i<16;++i) {
            const auto* p=bytes.data()+(group*16+i)*4;
            values[i]=uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];
        }
        const uint32_t first_word=(base+group*16)%chunk_words;
        static_assert(chunk_words%64==0);
        if(const auto& shared=chunks_[(base+group*16)/chunk_words]) {
            if(shared->has_run(first_word,16) && std::memcmp(shared->words.data()+first_word,values.data(),sizeof(values))==0)continue;
        }
        auto& chunk=writable(base+group*16);
        std::memcpy(chunk.words.data()+first_word,values.data(),sizeof(values));
        std::memcpy(chunk.raw.data()+first_word,bytes.data()+group*64,64);
        chunk.mark_run(first_word,16);
    }
}
void TitleShaderConstants::pack_default_runs(std::span<const std::pair<uint32_t,uint32_t>> words,std::vector<uint32_t>& out) {
    out.clear();
    size_t count_at=0;
    for(size_t i=0;i<words.size();++i) {
        if(i==0 || words[i].first!=words[i-1].first+1 || words[i].first%chunk_words==0) {
            count_at=out.size()+1;
            out.push_back(words[i].first);out.push_back(0);
        }
        out.push_back(words[i].second);++out[count_at];
    }
}
void TitleShaderConstants::apply_default_runs(std::span<const uint32_t> runs) {
    for(size_t i=0;i+2<=runs.size();) {
        const uint32_t first=runs[i],count=runs[i+1];
        const uint32_t* const values=runs.data()+i+2;
        i+=2+count;
        // A run never leaves its chunk (pack_default_runs splits at chunk boundaries).
        const uint32_t at=first%chunk_words;
        bool same=false;
        if(const auto& chunk=chunks_[first/chunk_words]) {
            same=true;
            for(uint32_t k=at;k<at+count && same;) {
                const uint32_t n=std::min<uint32_t>(64-k%64,at+count-k);
                const uint64_t mask=n==64?~uint64_t(0):((uint64_t(1)<<n)-1)<<(k%64);
                same=(chunk->known[k/64]&mask)==mask;
                k+=n;
            }
            same=same && std::memcmp(chunk->words.data()+at,values,count*sizeof(uint32_t))==0;
        }
        if(!same)
            for(uint32_t k=0;k<count;++k)set_word(first+k,values[k]);
    }
}
void TitleShaderConstants::load_dirty_bank_bytes(bool pixel_bank,uint64_t dirty,const uint8_t* bank) {
    const uint32_t base=pixel_bank?1024:0;
    while(dirty) {
        const uint32_t group=uint32_t(std::countl_zero(dirty));
        dirty&=~(uint64_t(1)<<(63-group));
        const uint8_t* const bytes=bank+group*64;
        const uint32_t first_word=(base+group*16)%chunk_words;
        // raw holds the bytes of every known word, so a known group byte-equal to them is equal in value: left alone, the chunk shared.
        if(const auto& shared=chunks_[(base+group*16)/chunk_words])
            if(shared->has_run(first_word,16) && std::memcmp(shared->raw.data()+first_word,bytes,64)==0)continue;
        auto& chunk=writable(base+group*16);
        for(uint32_t i=0;i<16;++i) {
            const auto* p=bytes+i*4;
            chunk.words[first_word+i]=uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];
        }
        std::memcpy(chunk.raw.data()+first_word,bytes,64);
        chunk.mark_run(first_word,16);
    }
}
void for_each_shader_default(std::span<const uint8_t> records,uint32_t source,ReadUiBytes read,void* context,
                             const std::function<void(uint32_t word,uint32_t value)>& out) {
    if(records.size()>65536 || !read)
        throw Error(ErrorCode::invalid_input,"Invalid shader default section/reader");
    auto word=[](const uint8_t* p) {return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];};
    // Every record parsed and read first, then the writes in record order (a later record overrides an earlier one, as before): a failed
    // record leaves the state as it was. The byte budget bounds the staging buffer.
    struct Run {uint32_t index,count;size_t offset;};
    // Staging kept per thread: every draw loads its program's defaults, and two fresh vectors a draw were allocations on the guest's hook.
    thread_local std::vector<Run> runs;
    thread_local std::vector<uint8_t> bytes;
    runs.clear();bytes.clear();
    size_t offset=0,total=0;
    while(offset<records.size()) {
        if(records.size()-offset<4) throw Error(ErrorCode::invalid_input,"Truncated shader default record");
        const auto* p=records.data()+offset;
        const uint32_t index=uint32_t(p[0])<<8|p[1],count=uint32_t(p[2])<<8|p[3];
        if(!count) break; // Remaining sections are handled by the title setter.
        if(records.size()-offset<8 || index>=512 || count>2048-index*4)
            throw Error(ErrorCode::unsupported,"Unsupported shader default range");
        total+=count*4;
        if(total>65536) throw Error(ErrorCode::invalid_input,"Shader default byte budget exceeded");
        const uint64_t address=uint64_t(source)+word(p+4);
        if(address>UINT32_MAX) throw Error(ErrorCode::invalid_input,"Shader default source overflow");
        // Title's physical alias conversion, before LOAD_ALU_CONSTANT. This is
        // address translation only; no PM4 commands are built or interpreted.
        const uint32_t raw=uint32_t(address);
        const uint32_t physical=(raw&0x1fffffff)+(((raw>>20)+512)&0x1000);
        if(uint64_t(physical)+count*4>0x40000000ull)
            throw Error(ErrorCode::invalid_input,"Shader default physical range overflow");
        const size_t at=bytes.size();
        bytes.resize(at+count*4);
        bool copied=false;
        try {copied=read(context,physical,bytes.data()+at,count*4);}
        catch(...) {throw Error(ErrorCode::invalid_input,"Shader default reader threw");}
        if(!copied) throw Error(ErrorCode::invalid_input,"Shader default read failed");
        runs.push_back({index,count,at});
        offset+=8;
    }
    for(const auto& run:runs)
        for(uint32_t i=0;i<run.count;++i) out(run.index*4+i,word(bytes.data()+run.offset+i*4));
}
void TitleShaderConstants::load_defaults(std::span<const uint8_t> records,uint32_t source,
                                        ReadUiBytes read,void* context) {
    for_each_shader_default(records,source,read,context,[this](uint32_t word,uint32_t value) {set_word(word,value);});
}
void bind_ui_constants(DrawPacket& packet,const TitleShaderConstants& state) {
    // Only these two vectors are consumed by the audited DD artifact. Resolve
    // both before mutating the packet, so unknown input cannot publish a prefix.
    const auto c154=state.vertex(154),c255=state.vertex(255);
    std::vector<std::array<uint32_t,4>> constants(256);
    constants[154]=c154;constants[255]=c255;
    packet.vertex_constants=std::move(constants);
}

}
