#pragma once
#include "title_ui_geometry.h"
#include <array>
#include <bitset>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
namespace thps::native_renderer {
// Title-side semantic state, populated in execution order. Reads of unknown
// consumed constants fail explicitly. No register file or SDK dependency.
//
// The 2,048 ALU words are copy-on-write chunks (chunk_words, a whole number of 16-word dirty-bank groups). A copy shares every chunk; a write clones only the
// chunk it lands in, and only when another set shares it. Every draw record carries one: as plain arrays they were copied or zero-filled
// about ten times a draw (perf-look2), and as one 8.5 KB block behind a pointer still one deep copy a draw - ~4% of the guest thread on a
// heavy view (perf-look18). A draw's dirty banks touch a few chunks; the rest stay shared with the previous draw's.
class TitleShaderConstants {
public:
    void write(uint32_t first_word,std::span<const uint32_t> words);
    // Registers `registers` (each < 256) of one bank, four words each, into `out` in order: false when a word is unknown (out is then partial).
    // The lean constants' block copy (native_layer_s1_constants): one chunk lookup per run of registers in the same chunk.
    bool copy_vectors(bool pixel_bank,std::span<const uint32_t> registers,std::array<uint32_t,4>* out) const;
    // The same for the registers as runs {first register, count} of consecutive ones (native_lean_copy_runs): one known-bits test and one copy
    // per run within a chunk. The same words in the same order into `out`, and false exactly when copy_vectors over the listed registers is.
    bool copy_vector_runs(bool pixel_bank,std::span<const std::pair<uint32_t,uint32_t>> runs,std::array<uint32_t,4>* out) const;
    std::array<uint32_t,4> vertex(uint32_t index) const;
    std::array<uint32_t,4> pixel(uint32_t index) const;
    // Eight packed boolean words followed by 32 shared loop words. These are
    // integer control state, separate from either floating-point ALU bank.
    static constexpr uint32_t control_count=40;
    uint32_t control(uint32_t index) const;
    // The control words and which of them are known, as one value (native_layer_s3_sequencer hands them from the guest's thread).
    struct Controls {std::array<uint32_t,control_count> words{};std::bitset<control_count> known;};
    Controls controls() const {return {control_,control_known_};}
    void set_controls(const Controls& controls) {control_=controls.words;control_known_=controls.known;}
    // A dirty group's 16 words of one bank from its 64 big-endian bytes (copied when the title committed it): load_dirty_bank over bytes
    // already read. An unchanged word keeps its chunk shared.
    void write_group_bytes(bool pixel_bank,uint32_t group,const uint8_t* bytes);
    void verify_control(std::span<const uint32_t> oracle) const;
    void emit_control(uint32_t destination,uint64_t dirty,uint32_t source,
                      ReadUiBytes read_virtual,void* context);
    void reset();
    // Compare ownership as well as values; control indices follow ALU word2047.
    // Bytes left behind by reset are
    // unknown and cannot constitute either a match or a mismatch on their own.
    std::optional<uint32_t> first_difference(const TitleShaderConstants&) const;
    // Private diagnostic archives preserve word ownership, including partial
    // vectors. Unknown values are canonicalized so reset storage cannot leak.
    using Snapshot=std::array<std::optional<uint32_t>,2048+control_count>;
    Snapshot snapshot() const;
    static TitleShaderConstants restore(const Snapshot&);
    // 823C1B28: MSB-first dirty groups, four vectors (64 bytes) per bit.
    // Call in title execution order, before the selected shader-default load.
    void load_dirty_bank(bool pixel_bank,uint64_t dirty,uint32_t bank_address,
                         ReadUiBytes read_virtual,void* context);
    // The same from the bank's 4 KB as the title holds them (big-endian, readable): a group known and byte-equal to its chunk's raw image is
    // one memcmp, with no staging read or swap (walk-investigation-3 #1).
    void load_dirty_bank_bytes(bool pixel_bank,uint64_t dirty,const uint8_t* bank_bytes);
    // 823C26D8's ALU-default section: 8-byte BE records (vector index,
    // word count, source offset), ending at the first zero word count.
    // The caller selects the actual shader metadata block and serializes it.
    // read_physical copies source bytes; no callback/pointer is retained.
    void load_defaults(std::span<const uint8_t> records,uint32_t shader_source,
                       ReadUiBytes read_physical,void* context);
    // The words a defaults load writes, already resolved (for_each_shader_default's output, kept by a caller's memo): the same writes.
    void apply_defaults(std::span<const std::pair<uint32_t,uint32_t>> words) {for(const auto& [word,value]:words)set_word(word,value);}
    // The same words packed as runs of consecutive words ({first, count, values...}, in order; pack_default_runs): a run already known and
    // equal is one mask test and memcmp a chunk, any other is apply_defaults' writes.
    static void pack_default_runs(std::span<const std::pair<uint32_t,uint32_t>> words,std::vector<uint32_t>& out);
    void apply_default_runs(std::span<const uint32_t> runs);
private:
    // 8 chunks of 256 words (a copy is 8 reference counts, not 32: a draw copies the set twice and the counts were ~12% of the guest's
    // render thread on the Deck, dk234-pcpu); a write to a shared chunk clones 1 KB instead of 256 bytes.
    static constexpr uint32_t chunk_words=256,chunk_count=2048/chunk_words;
    struct Chunk {
        std::array<uint32_t,chunk_words> words;   // read only where known is set
        // Each known word as the guest's big-endian bytes (byte-swapped words), written with it: load_dirty_bank_bytes compares a group
        // as it sits in the bank.
        std::array<uint32_t,chunk_words> raw;
        // Which words are known, 64 a word: bit i%64 of known[i/64]. A 16-word dirty group's bits are one shift and mask (a shifted
        // std::bitset<256> was built and ANDed for every committed group, ~0.2 ms of a heavy frame's walk, walk-investigation-3 #1).
        std::array<uint64_t,chunk_words/64> known{};
        bool has(uint32_t at) const {return (known[at/64]>>(at%64))&1u;}
        // `count` (4 or 16) words from `at`, aligned to `count`: all known.
        bool has_run(uint32_t at,uint32_t count) const {const uint64_t mask=(uint64_t(1)<<count)-1;return ((known[at/64]>>(at%64))&mask)==mask;}
        // `count` words from `at`, within the chunk, any length: all known (one mask test per 64 bits).
        bool has_span(uint32_t at,uint32_t count) const {
            while(count) {
                const uint32_t bit=at%64,n=count<64-bit?count:64-bit;
                const uint64_t mask=(n==64?~uint64_t(0):(uint64_t(1)<<n)-1)<<bit;
                if((known[at/64]&mask)!=mask)return false;
                at+=n;count-=n;
            }
            return true;
        }
        void mark(uint32_t at) {known[at/64]|=uint64_t(1)<<(at%64);}
        void mark_run(uint32_t at,uint32_t count) {known[at/64]|=((uint64_t(1)<<count)-1)<<(at%64);}
    };
    std::array<std::shared_ptr<Chunk>,chunk_count> chunks_;   // null: nothing known in that chunk. Never written while shared.
    std::array<uint32_t,control_count> control_{};
    std::bitset<control_count> control_known_;
    // The chunk holding `word`, made private to this set first (a fresh chunk, or a clone of one another set shares).
    Chunk& writable(uint32_t word) {
        auto& chunk=chunks_[word/chunk_words];
        if(!chunk)chunk.reset(new Chunk);   // default-initialised: the known bits start clear, the words are never read unset
        else if(chunk.use_count()>1)chunk=std::make_shared<Chunk>(*chunk);
        return *chunk;
    }
    void set_word(uint32_t word,uint32_t value) {
        if(known(word) && word_value(word)==value)return;   // an unchanged write keeps the chunk shared
        auto& chunk=writable(word);
        chunk.words[word%chunk_words]=value;chunk.raw[word%chunk_words]=__builtin_bswap32(value);chunk.mark(word%chunk_words);
    }
    uint32_t word_value(uint32_t word) const {return chunks_[word/chunk_words]->words[word%chunk_words];}
    bool known(uint32_t word) const {const auto& chunk=chunks_[word/chunk_words];return chunk && chunk->has(word%chunk_words);}
    bool control_known(uint32_t index) const {return control_known_[index];}
    std::array<uint32_t,4> vector(uint32_t index) const;
};
void bind_ui_constants(DrawPacket&,const TitleShaderConstants&);
// The words a shader's ALU-default section loads (load_defaults' parse and reads), handed to `out` in record order (word index 0..2047:
// vertex bank 0..1023, pixel 1024..2047). Throws as load_defaults does; on a throw `out` has not been called.
void for_each_shader_default(std::span<const uint8_t> records,uint32_t shader_source,ReadUiBytes read_physical,void* context,
                             const std::function<void(uint32_t word,uint32_t value)>& out);
}
