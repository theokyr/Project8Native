#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <exception>
#include <vector>
#include <span>
#include <optional>
#include <memory>
namespace thps::native_renderer {
class ExecutionTicket;
// native_block_heap (presenter serial-work round 3, 2026-11-01): a translated packet's five guest blocks (system, vertex, pixel, bool/loop,
// fetch; lean_block_layout's places) written once by the converting thread (the vectors are hot there) into a block of a heap in the
// presenter's translated ring buffer, so a lean draw binds them where they already are instead of copying them into the ring. The block is
// the packet's: a copy of a packet owns none (it falls back to the copy), a move takes it along, and the converter writes a new one for every
// conversion. When the packet lets it go, the block is quarantined until the newest submission at the next pass start has completed (the
// index heap's rule, native_index_heap) and only then reused. The system block is bound in place only while the packet's system_writes is the
// count it was written under: the stretch, its undo and a template body's restore rewrite two of its words after conversion.
struct LeanHeapBlock {
    uint64_t offset=0;                 // the block's ring buffer offset (the system block's); meaningful when bytes != 0
    uint32_t bytes=0,generation=0;     // the allocation (0: none) and the heap generation it belongs to
    uint32_t system_writes=0;          // DrawPacket::system_writes when the system block was written
    std::array<uint32_t,4> at{};       // the vertex, pixel, bool/loop and fetch blocks' places from offset
    std::array<uint32_t,4> sizes{};    // the system, vertex, pixel and fetch bytes it was written for
    // native_block_heap_persistent: a template body slot's block outlives its claims while the packet's five parts stay the bytes it was written
    // from. parts_changed: Instantiate wrote other vertex / pixel / bool-loop / fetch bytes since the block was written (set by default, so a
    // block is never kept on a packet whose writes were not tracked); param_gen: the system block's two param-gen words when it was written (the
    // rest of a body slot's system block is its template's, as made).
    bool parts_changed=true;
    std::array<uint32_t,2> param_gen{};
    LeanHeapBlock()=default;
    LeanHeapBlock(const LeanHeapBlock&) noexcept {}
    LeanHeapBlock(LeanHeapBlock&& other) noexcept {take(other);}
    LeanHeapBlock& operator=(const LeanHeapBlock& other) noexcept {if(this!=&other)release();return *this;}
    LeanHeapBlock& operator=(LeanHeapBlock&& other) noexcept {if(this!=&other){release();take(other);}return *this;}
    ~LeanHeapBlock() {release();}
    void release() noexcept;
private:
    void take(LeanHeapBlock& other) noexcept {
        offset=other.offset;bytes=other.bytes;generation=other.generation;system_writes=other.system_writes;at=other.at;sizes=other.sizes;
        parts_changed=other.parts_changed;param_gen=other.param_gen;
        other.bytes=0;other.offset=0;other.generation=0;other.parts_changed=true;
    }
};
// The heap (one per process; the presenter's session activates it over its ring buffer). lean_heap_begin: a new block of `bytes` for `block`
// and where to write it, or null (block left empty) when the heap is inactive or full; after a non-null return the caller writes the bytes and
// then calls lean_heap_end (the stores drained; the session's deactivation waits for every writer). The presenter's side is the index heap's.
bool lean_heap_live() noexcept;
uint32_t lean_heap_generation() noexcept;   // the live heap generation, 0 when inactive (native_block_heap_persistent's test)
uint8_t* lean_heap_begin(LeanHeapBlock& block,size_t bytes) noexcept;
void lean_heap_end() noexcept;
// Converter-side settings, read when a session activates the heap (native_block_heap_cache, native_block_heap_walk): cached = per-thread
// block caches (no lock a draw); walk = the render worker places the blocks of the records it converts while it helps the stream.
struct LeanHeapSettings {bool cached=true,walk=true;};
LeanHeapSettings& lean_heap_settings();
bool lean_heap_walk() noexcept;
// The census: one placement (walk: on the render worker helping the stream) and its TSC ticks, or a render-worker conversion left unplaced.
void lean_heap_note(bool walk,uint64_t ticks,bool skipped) noexcept;
uint32_t lean_heap_activate(uint8_t* mapped,uint64_t base,uint64_t size) noexcept;
void lean_heap_deactivate(uint32_t generation) noexcept;
std::shared_ptr<void> lean_heap_take_freed();
// The 256-entry gamma table one packet a frame carries (the final title draw). It was an inline 1 KB array in every packet, copied by every
// packet move and copy (3.4 cpu-s of the presenter's memcpy in 170 s on the heavy view, cpuprof156-1); now it is owned through a pointer and
// absent (all zeros) everywhere else. Reads see zeros when absent; a write through begin() makes it present.
class GammaRamp {
public:
    using Table=std::array<uint32_t,256>;
    GammaRamp()=default;
    GammaRamp(const GammaRamp& other):table_(other.table_?std::make_unique<Table>(*other.table_):nullptr) {}
    GammaRamp(GammaRamp&&) noexcept=default;
    GammaRamp& operator=(const GammaRamp& other) {if(this!=&other)table_=other.table_?std::make_unique<Table>(*other.table_):nullptr;return *this;}
    GammaRamp& operator=(GammaRamp&&) noexcept=default;
    GammaRamp& operator=(const Table& table) {table_=std::make_unique<Table>(table);return *this;}
    const Table& value() const {return table_?*table_:zeros();}
    static constexpr size_t size() {return 256;}
    const uint32_t* begin() const {return value().data();}
    const uint32_t* end() const {return value().data()+256;}
    uint32_t* begin() {if(!table_)table_=std::make_unique<Table>();return table_->data();}
    uint32_t* end() {return begin()+256;}
    uint32_t operator[](size_t index) const {return value()[index];}
    uint32_t& operator[](size_t index) {return begin()[index];}
    bool operator==(const GammaRamp& other) const {return value()==other.value();}
private:
    static const Table& zeros() {static const Table table{};return table;}
    std::unique_ptr<Table> table_;
};
// A shader's words, immutable once set and shared by every copy. Every converted packet copies its pair's artifact, and the copy was the words
// themselves: tens of kilobytes of SPIR-V a draw, 21% of the conversion workers' CPU on the centre roam (ctr-prof1), where the conversion is what
// the guest's frame waits for. A copy now shares the words; setting them (assignment, assign, clear) replaces the shared block, never edits it.
// An immutable shared vector with copy-on-write mutators, for small per-texture lists every packet copies (TexturePacket::mips): a copy is a
// reference count, an equality test of two copies a pointer compare. The mutators (loaders, tests) make a private copy first.
template<class T> class SharedVector {
public:
    using Values=std::vector<T>;
    using value_type=T;
    using const_iterator=typename Values::const_iterator;
    SharedVector()=default;
    SharedVector(Values values):values_(values.empty()?nullptr:std::make_shared<Values>(std::move(values))) {}
    SharedVector(std::initializer_list<T> values):SharedVector(Values(values)) {}
    SharedVector& operator=(Values values) {values_=values.empty()?nullptr:std::make_shared<Values>(std::move(values));return *this;}
    SharedVector& operator=(std::initializer_list<T> values) {return *this=Values(values);}
    const Values& value() const noexcept {static const Values empty;return values_?*values_:empty;}
    operator const Values&() const noexcept {return value();}
    size_t size() const noexcept {return values_?values_->size():0;}
    size_t capacity() const noexcept {return values_?values_->capacity():0;}
    bool empty() const noexcept {return size()==0;}
    const T& operator[](size_t index) const noexcept {return (*values_)[index];}
    const T& front() const noexcept {return values_->front();}
    const T& back() const noexcept {return values_->back();}
    const_iterator begin() const noexcept {return value().begin();}
    const_iterator end() const noexcept {return value().end();}
    const T* data() const noexcept {return value().data();}
    void clear() noexcept {values_.reset();}
    void push_back(const T& v) {edit().push_back(v);}
    void reserve(size_t n) {edit().reserve(n);}
    void resize(size_t n) {edit().resize(n);}
    bool operator==(const SharedVector& other) const noexcept {return values_==other.values_ || value()==other.value();}
private:
    Values& edit() {
        if(!values_ || values_.use_count()>1)values_=std::make_shared<Values>(value());
        return *values_;
    }
    std::shared_ptr<Values> values_;
};
class SharedWords {
public:
    using Words=std::vector<uint32_t>;
    using value_type=uint32_t;
    using const_iterator=const uint32_t*;
    SharedWords()=default;
    SharedWords(Words words):words_(words.empty()?nullptr:std::make_shared<Words>(std::move(words))) {}
    SharedWords& operator=(Words words) {words_=words.empty()?nullptr:std::make_shared<Words>(std::move(words));return *this;}
    template<class It> void assign(It first,It last) {*this=Words(first,last);}
    void clear() noexcept {words_.reset();}
    // The words to change in place (tests, loaders): a private copy when they are shared. Deliberately the only mutable access, so no read on a
    // non-const artifact picks a cloning overload.
    Words& edit() {
        if(!words_ || words_.use_count()>1)words_=std::make_shared<Words>(value());
        return *words_;
    }
    const Words& value() const noexcept {return words_?*words_:empty_words();}
    operator const Words&() const noexcept {return value();}
    size_t size() const noexcept {return words_?words_->size():0;}
    size_t capacity() const noexcept {return words_?words_->capacity():0;}
    bool empty() const noexcept {return size()==0;}
    const uint32_t* data() const noexcept {return value().data();}
    const uint32_t* begin() const noexcept {return data();}
    const uint32_t* end() const noexcept {return data()+size();}
    uint32_t operator[](size_t index) const noexcept {return value()[index];}
    // The shared words' own address: equal for two copies of one SharedWords, stable while any copy is alive.
    const void* identity() const noexcept {return words_.get();}
    uint32_t front() const noexcept {return value().front();}
    uint32_t back() const noexcept {return value().back();}
    bool operator==(const SharedWords& other) const noexcept {return words_==other.words_ || value()==other.value();}
    bool operator==(const Words& other) const noexcept {return value()==other;}
private:
    static const Words& empty_words() noexcept {static const Words words;return words;}
    std::shared_ptr<Words> words_;   // never changed while shared (edit() copies first)
};
// Owned packet storage. No guest address, callback pointer, or SDK handle may
// serve as payload storage. Source hashes identify semantics, not ownership.
struct ShaderArtifact {
    uint64_t source_hash = 0;
    // A digest of `spirv`, set where the artifact is built (once per shader pair, not once per draw); 0 when unset, and a consumer that needs the
    // words' identity then reads the words. A packet copies the artifact, so the digest costs eight bytes where comparing the words cost the pipeline
    // cache tens of kilobytes of key per draw (28 ms of a 119 ms present in the level).
    uint64_t spirv_digest = 0;
    SharedWords spirv;
    SharedWords source_words;
    struct Specialization { uint32_t id, value; };
    std::vector<Specialization> specialization;
};
inline uint64_t digest_spirv(const std::vector<uint32_t>& words) noexcept {
    uint64_t hash=0x9E3779B97F4A7C15ull^(uint64_t(words.size())*0xFF51AFD7ED558CCDull);
    for(const uint32_t word:words) {
        hash=(hash^word)*0x9E3779B97F4A7C15ull;
        hash^=hash>>29;
    }
    return hash?hash:1;
}
struct TexturePacket {
    uint32_t width=0, height=0, row_bytes=0;
    // The guest surface this payload was copied from (the fetch-decoded address, layout.address). Composition uses it to tell a texture that the title
    // itself rendered into - a resolved render target, whose guest bytes our native path never wrote - from one that came from an asset. 0 when the
    // texture was authored rather than captured.
    uint32_t guest_address=0;
    enum class Format : uint32_t { rgba8, bc1_rgba, bc3_rgba, bc5_unorm, d24fs8_bits, r32_float };
    Format format=Format::rgba8;
    enum class Dimension : uint32_t { image_2d, cube };
    Dimension dimension=Dimension::image_2d;
    uint32_t array_layers() const noexcept {return dimension==Dimension::cube?6:1;}
    struct MipLevel {
        uint32_t width=0,height=0,row_bytes=0,offset=0;
        bool operator==(const MipLevel&) const = default;
    };
    // Owned subresource bytes; blocks stay encoded. The base level comes first,
    // followed by each entry in mips. Cubes contain six tight faces per level
    // in +X, -X, +Y, -Y, +Z, -Z order.
    std::vector<uint8_t> rgba;
    // Shared payloads must remain immutable for the owner's entire lifetime,
    // including through other aliases. Changed bytes require a new owner.
    // FD transport may intern the payload and memoize its content key.
    std::shared_ptr<const std::vector<uint8_t>> shared_rgba;
    std::span<const uint8_t> bytes() const noexcept {
        return shared_rgba?std::span<const uint8_t>(*shared_rgba):std::span<const uint8_t>(rgba);
    }
    enum class Filter : uint32_t { nearest, linear };
    enum class Address : uint32_t { clamp, repeat };
    Filter min_filter=Filter::nearest, mag_filter=Filter::nearest;
    Filter mip_filter=Filter::nearest;
    uint32_t max_anisotropy=1;
    SharedVector<MipLevel> mips;   // shared by every packet that takes the texture (a vector copied per draw was ~3 cpu-s of the Deck's pool)
    Address address_u=Address::clamp, address_v=Address::clamp;
    // A texture bound from a native resolve target (guest_address) whose fetch constant swizzles alpha to one (component 3 = 5, the
    // X8R8G8B8-style sheet the goal-camera inset is composited from): sampled through a view whose alpha is ONE, as the console samples it
    // (native_resolve_fetch_swizzle; recomp/facts/goalcam-inset-holes-2026-12-10.md).
    bool alpha_one=false;
};
// native_shared_fetch_block: a translated packet's 192 fetch words, shared and immutable once made (the converter dedups them by content).
// native_fetch_resident: the presenter's resident copy of `words` in the translated ring's buffer (offset, and the epoch of the resident
// half it was placed in; 0 = none), on its own cache line so the presenter's stamps never share a line the converters compare. Only the
// presenter thread reads or writes it, after a packet that names this block reached it. A copy starts without one.
struct SharedFetchBlock {
    std::array<uint32_t,192> words{};
    struct ResidentSlot {
        uint64_t offset=0,epoch=0;
        ResidentSlot()=default;
        ResidentSlot(const ResidentSlot&) {}
        ResidentSlot& operator=(const ResidentSlot&) {offset=epoch=0;return *this;}
    };
    alignas(64) mutable ResidentSlot resident;
};
struct DrawPacket {
    static constexpr size_t maximum_textures=16;
    enum class Abi : uint32_t { authored_color_v1=1, retail_ui_v1=2, ui_dd_fixture_v1=3,
        ui_dual_fixture_v1=4, scene_textured_v1=5, scene_color_v1=6, scene_material_v1=7,
        scene_depth_v1=8, scene_depth_textured_v1=9, scene_depth_textured_v2=10,
        scene_atmosphere_v1=11, postfx_downsample_v1=12, scene_fog_v1=13,
        // A pair whose two stages are the offline SPIR-V translation of the
        // guest's own microcode (tools/shader_translator --pair). The packet
        // carries the guest's constant banks, its fetch-constant block and the
        // guest vertex memory the program addresses; nothing about the vertex
        // stage is hand-authored, so there is no CPU position, no clip test and
        // no NDC tail. See the manifest for the bindings.
        scene_translated_v1=14 };
    // native_template_presenter_state (design B1): the presenter's resolved-state cache of the draw template whose persistent packet this is
    // (native_template_bodies' BodySlot), as an index into the session-independent state table (template_presenter_state()); 0: none. Only a
    // template's own packets carry it: a copy or a move of a packet gets 0 and an assignment keeps the destination's, so the index always
    // names the owner of the storage it is in, which outlives every pass that reads the packet (the record's lease). In line 0's padding.
    struct TemplateStateHandle {
        uint32_t value=0;
        TemplateStateHandle() = default;
        TemplateStateHandle(const TemplateStateHandle&) noexcept {}
        TemplateStateHandle(TemplateStateHandle&&) noexcept {}
        TemplateStateHandle& operator=(const TemplateStateHandle&) noexcept {return *this;}
        TemplateStateHandle& operator=(TemplateStateHandle&&) noexcept {return *this;}
    };
    // native_convert_stretch (presenter-investigation-6 #4): the converter applied the presenter's RT0-to-frame stretch to this packet for an
    // output of `frame` (width << 16 | height; 0: it did not), and kept what the stretch replaced, so the presenter skips the stretch for that
    // output and puts the packet back for any other use (another output size, a pass that is not the frame's view). Like ui_position, not part
    // of the packet's identity, validation or transport.
    struct ConvertStretch {
        uint32_t frame=0;
        std::array<float,4> viewport{};
        std::array<int32_t,4> scissor{};
        float depth_bias_slope_factor=0.f;
        std::array<float,2> param_gen_scale{};
    };
    struct AttachmentTarget {
        uint32_t surface=0,color=0,depth=0;
        bool operator==(const AttachmentTarget&) const = default;
    };
    struct PostfxOperationIdentity {
        uint32_t device=0;
        uint64_t present_count=0,call=0,order=0;
        bool operator==(const PostfxOperationIdentity&) const = default;
    };
    struct ExposureHistory {
        PostfxOperationIdentity output;
        std::optional<PostfxOperationIdentity> input;
        // An authored zero seed only primes RGB history. Its first/gapped
        // frame must not be presented; legacy diagnostic archives opt out.
        bool native_startup=false;
        bool operator==(const ExposureHistory&) const = default;
    };
    struct PostfxResolve {
        AttachmentTarget target;
        uint64_t order=0;
        // Raw CPU RB_COPY_CONTROL. Absent in legacy packets; absence cannot
        // establish that this resolve left EDRAM color/depth unchanged.
        std::optional<uint32_t> control;
        bool operator==(const PostfxResolve&) const = default;
    };
    struct PostfxGraph {
        // Logical CPU render target. Native postfx currently renders its
        // single-sample resolved view; this is not a physical MSAA attachment.
        AttachmentTarget target;
        std::array<std::optional<PostfxResolve>,2> sources;
        bool operator==(const PostfxGraph&) const = default;
    };
    // native_deferred_guest_memory: a packet with an identity whose composite was not built (`vertices` empty): its size, and where each
    // source's bytes go in it (the bytes belong to the vertices_sources snapshots, alive with the packet). Most of these draws bind the
    // presenter's resident copy and never read the bytes; write_vertices builds them where a reader needs them. 0: `vertices` holds them.
    struct VerticesPart {const uint8_t* data=nullptr;uint32_t offset=0,bytes=0;};
    struct AttachmentClear {std::array<uint8_t,4> color{};float depth=1.f;uint8_t stencil=0;};
    enum class Compare : uint32_t { always, less, less_equal, greater };
    // The title's own stencil (RB_DEPTHCONTROL bit 0, its function and operations; RB_STENCILREFMASK), in Xenos codes: compare 0 never .. 7 always,
    // operations 0 keep, 1 zero, 2 replace, 3/4 increment/decrement clamped, 5 invert, 6/7 increment/decrement wrapped. The sun glare marks the
    // visible sun's pixels and colours only those; without it the glare covered the frame (owner, pad-ntt138 packs 3-4).
    struct StencilFace {uint8_t compare=7, fail=0, depth_fail=0, pass=0;};
    struct Stencil {bool enabled=false; uint8_t reference=0, read_mask=255, write_mask=255; StencilFace front{}, back{};};
    enum class BlendFactor : uint32_t {
        zero, one, source_color, inverse_source_color, source_alpha,
        inverse_source_alpha, destination_color, inverse_destination_color,
        destination_alpha, inverse_destination_alpha, source_alpha_saturate
    };
    enum class BlendOperation : uint32_t { add, subtract, reverse_subtract, minimum, maximum };
    struct BlendChannel {
        BlendFactor source=BlendFactor::one, destination=BlendFactor::zero;
        BlendOperation operation=BlendOperation::add;
    };
    // native_packet_hot_layout: the members are ordered by what the presenter reads of every draw. Lines 0-10 (the bytes before
    // shader_controls) hold everything the compose loop, validate_pass and the lean plan / commit read of a translated draw - flags and
    // identities, target and state words, the pointers and sizes of the blocks, the heap and index-view stamps, viewport, scissor, the
    // ticket - and native_packet_prefetch_hot fetches only those (and shader_controls' engaged flag) instead of all 23 lines. What only
    // the full preparation, postfx, transport or tests read is after them. The order is the only change: no member's meaning differs.
    Abi abi=Abi::authored_color_v1;
    // native_lean_flags (S4): what the lean plan checks of the packet's own content, decided by the converter when it interns the binding (next to
    // `abi`, so the plan reads one line instead of every TexturePacket): lean_checked set; lean_decline the plan's decline reason, 0xFF when
    // none; lean_textured the packet has textures; lean_cascades the texture indices that are cascade markers (each checked against the
    // session's cascade by the plan, which is per frame).
    bool lean_checked=false,lean_textured=false;
    uint8_t lean_decline=0xFF;
    uint16_t lean_cascades=0;
    // Recorded from a draw whose target was a depth surface, not RT0 (the title's shadow cascades): the pass it belongs to is depth-only whatever its
    // ABI says, and a replacement packet must not turn it into a colour packet of the frame's view (its 1024x1024 area otherwise wins that vote).
    bool depth_only=false;
    // The vertex buffer is the guest register image a translated vertex program
    // reads, one vec4 per fetched register per vertex. Its stride is always a
    // whole number of vec4s, which no hand-authored layout is - they all pack a
    // u32 colour or vec2 texcoords - so the two families cannot be confused.
    // Such a packet carries no CPU clip position: the translated program
    // exports the guest's own, so the CPU has nothing to clip against.
    bool vertex_register_image=false;
    // A missing-material checker packet (native_missing_material_checker): the draw's own geometry, target, depth state and vertex program, with the
    // checker pixel stage and no material textures. It is admitted on its own shape rather than through its family's texture rules, which describe a
    // material it deliberately does not use - without this the checker was refused by the same rule that refused the draw, and "checkered instead of
    // dropped" stayed 0 in the Capitol, where the refused families are exactly the material ones (playtest-checker-2, packs of 14:35).
    bool missing_material_checker=false;
    // RenderSession::admits passed on this packet where it was converted (the conversion pool). With trust_admitted_packets_setting the pass
    // re-checks only the fields the presenter sets afterwards (target, samples, clear order) instead of the whole packet again.
    bool admitted=false;
    // A postfx chain op (native_chain_ordered): drawn into its own target after the scene, in order with the frame's resolves. Like
    // ui_position, it says where the presenter puts the packet.
    bool chain_op=false;
    // A scene-path packet the title drew inside its UI walk (native_scene_user_pointer: the Bink movie quad): how many UI batches the frame had
    // when it was drawn, so the presenter places it among the UI packets rather than in the scene. -1 for every other packet. Not part of the
    // packet's identity, validation or transport: it says where the presenter puts the packet, not what it draws.
    int32_t ui_position=-1;
    // native_chain_late_scene_ui_order: the frame's UI batch count when the title drew this scene packet, -1 when not recorded. A scene draw
    // after the postfx chain's last op is placed among the UI packets by it (drawn over the batches before it, under the ones after it), as
    // ui_position places a UI-walk packet. Like ui_position, not part of the packet's identity, validation or transport.
    int32_t ui_batches=-1;
    TemplateStateHandle template_state;
    // native_lean_flags: the pass byte budget's share of a converter-checked packet without its textures (geometry, initial snapshots,
    // constants, programs), summed where it was converted; validate_pass adds it instead of reading those vectors again. Its textures are
    // all shared resident images or cascade markers, which carry no per-pass payload, so they are not counted. 0: not computed.
    uint64_t lean_budget_bytes=0;
    uint64_t frame_id=0, draw_id=0, resource_generation=0;
    uint64_t initial_clear_order=0;
    uint32_t width=0, height=0, samples=1;
    uint32_t system_writes=0;
    // native_lean_binding_ids (S4): the converter's interned id of this translated packet's binding signature (the bind loop's memo key: pixel
    // program digest and size, slots, each texture's snapshot, shape, format, sampler state and mips; a cascade as a slot marker) and the
    // intern table's generation. Equal ids are equal signatures: the table compares the bytes, never trusts a hash. 0: none.
    uint32_t lean_binding_id=0,lean_binding_generation=0;
    // native_lean_pipeline_ids (S4): the converter's interned id of the packet's translated pipeline signature (both programs' digests and sizes,
    // the texture bindings, translated_pipeline_words) without the words the composer may still rewrite (cull, depth bias, samples: the
    // presenter adds those from the packet as it finds the id), and the table's generation. 0: none.
    uint32_t lean_pipeline_id=0,lean_pipeline_generation=0;
    bool depth_test=false, depth_write=false, alpha_test=false, blend=false;
    // Face culling as the title sets it (PA_SU_SC_MODE_CNTL bits 0-2: cull front, cull back, face - set means clockwise is front), the SDK's
    // mapping. Only translated packets carry it: their vertex stage applies the title's own NDC, so the winding is the guest's. Without it every
    // back face drew, and a back-facing pane the console culls won the depth tie with the face in front (the Capitol dome's windows).
    bool cull_front=false, cull_back=false, front_face_clockwise=false;
    // Depth clamp instead of depth clip (the title's PA_CL_CLIP_CNTL.clip_disable on a depth pass).
    bool depth_clamp=false;
    // Vulkan depth-bias factors after converting the Xenos absolute float24
    // offset to host relative units. Zero preserves the ordinary draw path.
    float depth_bias_constant_factor=0, depth_bias_slope_factor=0;
    // A translated packet's texture slot that samples the frame's own depth (the title's depth resolve, which zero emulation never writes to guest
    // memory): the backend binds the depth snapshot render_pass_for_fog took there. -1: none.
    int32_t native_depth_texture=-1;
    // A translated packet's byte offsets, in system_constants, of the runtime pixel-position scale (guest target / host output). The capture
    // writes 1.0; the presenter writes the real ratio when it stretches the title's viewport to the output. -1: the program has none.
    int32_t param_gen_scale_offset_x=-1,param_gen_scale_offset_y=-1;
    // A translated packet's texture_swizzles field in its system constants (byte offset, -1: none): the ordered chain rewrites the selectors of
    // a slot it binds a native resolve to, whose channels are in host order rather than the guest memory's.
    int32_t texture_swizzles_offset=-1;
    // CPU target register values are identities, never payload addresses.
    // Absent only on historical captures without CPU target ownership.
    std::optional<AttachmentTarget> attachment_target;
    // Explicit full-target clear, mutually exclusive with initial snapshots.
    std::optional<AttachmentClear> initial_clear;
    uint64_t vertices_identity=0;
    uint64_t indices_identity=0;
    uint32_t deferred_vertices=0;
    uint32_t stride=0;
    // A chain op's render target object (the RT0 slot's pointer at the draw): what the frame's resolve markers name their source by. Two of the
    // chain's targets can share every surface register word (RT0 and the full-size 40056C30: same pitch and sample count).
    uint32_t chain_target=0;
    // native_offscreen_pass: the title's second colour target at the draw (an MRT pass: RB_COLOR1_INFO set), its blend word (RB_BLENDCONTROL1)
    // and its write mask (RB_COLOR_MASK bits 4-7). The presenter renders a pixel program's oC1 as a pass of its own with this state.
    bool rt1=false;
    uint8_t rt1_write_mask=0;
    uint32_t rt1_blend_control=0;
    // These postfx samplers contain descriptors only. Submission must bind a
    // completed native attachment; uploading or falling back to texels is invalid.
    uint32_t native_texture_mask=0;
    std::vector<std::array<uint32_t,4>> vertex_constants, pixel_constants;
    // native_shared_fetch_block (converter-investigation #9): a translated packet's 192 fetch words as a shared immutable block (deduplicated by
    // content on the converter), with `fetch_constants` left empty. Never written after construction; readers go through fetch_data() / fetch_size().
    std::shared_ptr<const SharedFetchBlock> fetch_block;
    std::vector<uint32_t> system_constants;   // the 512-byte XeSystemConstants block (the comment above texture_bindings)
    std::vector<TexturePacket> textures;
    // native_indices_by_reference (converter-investigation #5b): a translated packet with base vertex 0 names its triangles inside the decoded
    // sequence `indices_source` owns, instead of a copy in `indices` (which stays empty). Only ever a pointer into `indices_source`, so a copied
    // packet's view stays valid. Readers go through indices_data() / indices_size().
    const uint32_t* indices_view=nullptr;
    size_t indices_view_count=0;
    // native_index_heap: the GPU copy of the decode the view names (IndexHeapBlock), as the converter found it: its ring-buffer offset, the
    // heap generation, and the view it was taken for. The presenter binds it only while indices_view is still that view (anything that
    // re-points the view leaves the copy unused). 0: none.
    const uint32_t* indices_heap_view=nullptr;
    uint64_t indices_heap_offset=0;
    // Translated packets (native_lean_packed_blocks): the five guest blocks a lean draw binds - system, vertex, pixel, bool/loop (40 words, zero
    // when absent), fetch - packed by the converter at 256-byte boundaries, and each block's offset in it. The presenter copies this one buffer
    // into its ring instead of five separately allocated vectors (cold on the presenter's core). Empty: none.
    std::vector<uint8_t> lean_blocks;
    std::array<uint32_t,5> lean_block_offsets{};
    uint32_t indices_heap_generation=0;
    // native_block_heap: the converter's GPU copy of the five blocks (above), and a count of the writes to system_constants after conversion
    // (StretchRt0ToFrame, UndoConvertStretch, a template body's restore, the chain swizzle): each such writer adds one.
    LeanHeapBlock lean_heap;
    uint32_t guest_base=0, guest_vertices=0;
    std::array<float,6> viewport{}; // x,y,width,height,minDepth,maxDepth
    std::array<int32_t,4> scissor{}; // left,top,right,bottom
    // Process-local admission lease. Never serialized as capture data or
    // accepted from the title transport; only the owning session can mint it.
    std::shared_ptr<const ExecutionTicket> execution_ticket;
    // A translated packet's highest index, recorded by the capture as it built the indices (the data is hot there); validate_packet checks it
    // against the vertex count instead of scanning the indices again on the presenter (its hottest line, dk194-cpu --lines). Only translated
    // packets carry it, and the presenter never edits their indices; every other packet is scanned.
    bool highest_index_known=false;
    uint32_t highest_index=0;
    std::vector<uint8_t> vertices;
    // Translated packets only. `texture_bindings[i]` is the descriptor binding
    // of `textures[i]`'s image (its sampler is the next binding); empty means
    // the adapter convention `index * 2`. `fetch_constants` is the guest's 192
    // dword fetch block with the vertex-fetch addresses rebased into
    // `vertices` (see guest_base); `system_constants` is the 512-byte
    // XeSystemConstants block the translated stages read. All three are empty
    // on a bridge packet.
    std::vector<uint32_t> texture_bindings;
    // Per-pixel/per-sample initial values. Empty is not implicit clear state.
    std::vector<uint8_t> initial_color;
    std::vector<float> initial_depth;
    std::vector<uint32_t> fetch_constants;   // with texture_bindings and system_constants: the comment above texture_bindings
    ConvertStretch convert_stretch;
    const uint32_t* indices_data() const {return indices_view?indices_view:indices.data();}
    size_t indices_size() const {return indices_view?indices_view_count:indices.size();}
    bool indices_empty() const {return indices_size()==0;}
    const uint32_t* fetch_data() const {return fetch_block?fetch_block->words.data():fetch_constants.data();}
    size_t fetch_size() const {return fetch_block?fetch_block->words.size():fetch_constants.size();}
    // ---- cold: past the presenter's per-draw lines (shader_controls' payload is read only when its block is copied) ----
    // Eight packed boolean words followed by 32 shared loop words.
    std::optional<std::array<uint32_t,40>> shader_controls;
    // CPU operation ordinal of the sample-0 depth resolve consumed by fog.
    // Zero is legacy capture provenance, never a CPU-owned fog dependency.
    uint64_t depth_resolve_order=0;
    // Same-frame CPU postfx producer ordinals per texture slot. Zero means
    // scene or external diagnostic input; absent is legacy graph provenance.
    std::optional<std::array<uint64_t,2>> postfx_source_draws;
    std::optional<ExposureHistory> exposure_history;
    std::optional<PostfxGraph> postfx_graph;
    ShaderArtifact vertex_shader, pixel_shader;
    // Triangle list after explicit guest quad expansion; preserve winding.
    std::vector<uint32_t> indices;
    // Translated packets built from shared stream snapshots: the snapshots, which keep the identity's pointers from being reused while
    // anything holds them, and an identity for `vertices` (the composite guest memory). The presenter keeps one GPU copy per identity
    // (native_resident_guest_memory). 0: none.
    std::array<std::shared_ptr<const void>,2> vertices_sources;
    std::array<VerticesPart,2> vertices_parts{};
    // Translated packets: the decoded index sequence `indices` was expanded from (kept alive with the packet, so its address is not reused) and
    // an identity for `indices` built from it, the base vertex and the count (native_lean_resident_memory keeps one GPU copy). 0: none.
    std::shared_ptr<const void> indices_source;
    // Read-only equality test; requires an explicitly cleared stencil plane.
    std::optional<uint8_t> stencil_equal;
    Stencil stencil{};
    BlendChannel color_blend, alpha_blend;
    uint32_t color_write_mask=15;
    Compare depth_compare=Compare::always, alpha_compare=Compare::always;
    float alpha_reference=0;
    std::array<float,4> ndc_scale{}, ndc_offset{};
    // Packed DC_LUT_30_COLOR B10:G10:R10 entries. Present only on the final
    // title draw that transfers ownership of the frame to native presentation.
    GammaRamp gamma_ramp_256{};
};
// The packet's vertex bytes, built or deferred (DrawPacket::deferred_vertices): their size; written to `out` (vertex_bytes of them: a deferred
// composite's sources at their offsets, the gaps zeroed); as a vector (dumps, transports, comparisons); built into `vertices`.
inline size_t vertex_bytes(const DrawPacket& p) noexcept {return p.deferred_vertices?p.deferred_vertices:p.vertices.size();}
void write_vertices(const DrawPacket& p,uint8_t* out) noexcept;
std::vector<uint8_t> vertex_bytes_copy(const DrawPacket& p);
void materialize_vertices(DrawPacket& p);
inline bool is_world_textured_packet(const DrawPacket& p) noexcept {
    return p.abi==DrawPacket::Abi::scene_textured_v1 && p.stride==28 && p.pixel_constants.size()==1 &&
        p.vertex_shader.source_hash==0xDE49B6743186CEB8ull && p.pixel_shader.source_hash==0x15941A9C1062510Full;
}
// One transformed tangent basis, and the two members do not agree on the rest.
//
// The comment here used to read "Four UV pairs ... and seven asset textures", which is
// wrong on both counts and was contradicted by the code beside it, which passed 2 uv
// pairs. Read from their own programs: 7868734BBC76C399 declares two format-31 fetches
// at word offsets 6 and 7 (stride 8 words), 0xA6FF39AD88F92E30 declares one at word 6
// (stride 7), and the two registry masks are 0x000f and 0x000f - four and four asset
// bits, with 7868734b's row carrying a 0x2000 bit that is outside the asset range
// either way.
//
// The uv offset and count are derived from the declaration at the call site now, so
// nothing depends on this comment. It is corrected rather than deleted because it was
// the only written description of the family and it was wrong in the direction that
// costs time: a constant described as one thing while the code did another.
constexpr bool is_refractive_material(uint64_t vertex,uint64_t pixel) noexcept {
    return (vertex==0x7868734BBC76C399ull && pixel==0xC68C9E4EC1B2B76Cull) ||
           (vertex==0xA6FF39AD88F92E30ull && pixel==0x7FF246710EB90E30ull);
}
constexpr bool is_cross_lit_material(uint64_t vertex,uint64_t pixel) noexcept {
    return (vertex==0x8066E5BA7C82AB10ull && pixel==0x6F1D519B2934E7E7ull) ||
           (vertex==0x117ED964325D72C4ull && pixel==0xF287432F20C05BE2ull);
}
constexpr bool is_refractive_material(const DrawPacket& p) noexcept {
    return p.abi==DrawPacket::Abi::scene_material_v1 && is_refractive_material(p.vertex_shader.source_hash,p.pixel_shader.source_hash);
}
inline uint32_t four_uv_material_texture_count(uint64_t vertex,uint64_t pixel) noexcept {
    if(vertex==0xF11494320624E15Cull && pixel==0xC81B64DF30BCF07Dull)return 6u;
    if(vertex==0x65D8783091AD4366ull && pixel==0x0AF2B9D7B734C549ull)return 6u;
    return ((vertex==0x4A2FFBEDD50E200Dull && pixel==0x09B6799C6C48E5E8ull) ||
            (vertex==0x4A2FFBEDD50E200Dull && pixel==0x5C3966D3540ABBE1ull) ||
            (vertex==0x4A2FFBEDD50E200Dull && pixel==0x1B6E79F1C32CC803ull) ||
            (vertex==0x36C3ED13036078EDull && pixel==0x52ECE84344BDA164ull) ||
            (vertex==0x7490944DBC3D4B62ull && pixel==0xDA4E09731CBC894Cull) ||
            (vertex==0xBBD9FF1CA5D2A49Eull && pixel==0x1A2B2C548832C4A5ull))?7u:0u;
}
// Five UV pairs from the stride-44 408C program; constants remain at binding 20.
inline uint32_t five_uv_material_texture_count(uint64_t vertex,uint64_t pixel) noexcept {
    if(vertex==0x1F67CCE34252F110ull)return pixel==0x461C8AC9F1FADEF7ull?9u:0u;
    if(vertex==0x6B01094797BCB01Bull)return pixel==0x3D0D3D2C9F8527BEull?9u:0u;
    if(vertex!=0x408CA39199C01041ull)return 0;
    switch(pixel) {
    case 0x9E393E5674A00503ull: case 0x640ED488BF674924ull:return 9;
    case 0x5C0F5EA40AFEE6CCull:return 10;
    default:return 0;
    }
}
// The pairs whose material constants live at binding 32 rather than the compact 20.
//
// **This is a declared table, not a derivation, and three candidates have been measured and
// ruled out.** The membership is what `wide_layout` tests, so it decides compact versus wide
// for the artifact's binding declaration. What it is *not* a function of, over the 118 registry
// pairs that have a parsed pixel program:
//
//   texture count      the wide rows' counts are {1,3,4,6,7,8,9,10,11} and every one of those
//                      also appears in a not-wide row. A nine-texture material stays compact
//                      (`five_uv_material_texture_count`, whose own comment records binding 20)
//                      while a one-texture material goes wide, so the count does not separate.
//   max constant index 18 of 20 wide rows read constant 255, and so do 87 of 98 not-wide rows.
//                      Index 255 is the top of the file either way and carries no information.
//   distinct constants the wide rows run 3..26 and the not-wide rows 0..40, overlapping.
//
// So membership is a property of how the material's technique lays out its constant ranges -
// `variant->pixel_range[]` in `sub_82357268`, which comes from the material's data rather than
// from the program - and the shader's own reads do not reveal it. The count each row returns *is*
// derivable: it equals `popcount(asset_mask)` for all 20 rows that also appear in the registry
// `.def`, so the count column is redundant and only the membership carries information.
//
// This matters for where the drift can happen. Because the classification is not derivable, the
// fragment artifact's declared binding is the only statement of it, which is exactly why one
// artifact (scene_material_6998) could declare 32 while its pair was compact. That is caught by
// `native_scene_constants_binding` after the fact, not prevented by construction.
inline uint32_t wide_material_texture_count(uint64_t vertex,uint64_t pixel) noexcept {
    if(vertex==0x7201670929BE650Bull)return pixel==0xEE8699C6656551C5ull?4u:0u;
    if(vertex==0xC269FEE5D056F6EDull)return pixel==0x9567C79307ACC6F5ull?1u:0u;
    if(vertex==0x5271E66C354355CEull)return pixel==0x63A4C3C42DD46336ull?3u:0u;
    if(vertex==0xCF63C4DAC689BAE8ull)return pixel==0x1E237FE2F03436E4ull?4u:0u;
    if(vertex==0x206488F3A45E6EB8ull)return (pixel==0x140A63F3E0C4F255ull||pixel==0x3E31BB2A19CF6958ull)?11u:pixel==0xFD6501D744056402ull?9u:0u;
    if(vertex==0xE12F4482848FA2F0ull)return (pixel==0x14893C4D08619BECull||pixel==0x3DC07244AE808C5Dull||pixel==0x7CB7829AC2FC7DB0ull)?11u:(pixel==0x4485E858BBC173A8ull||pixel==0x5779EECB446EF830ull)?9u:0u;
    if(vertex==0xEEB60DC788FC7901ull)return (pixel==0xD2C19D940F98E81Dull||pixel==0x4B7541606BF9FFABull)?8u:0u;
    if(vertex==0x8ACF7AAA9CA51833ull)return pixel==0xB994B31B816FDB77ull?1u:0u;
    if(vertex==0x5EF7D3976A2B9F53ull)return pixel==0x3A940D06F158F99Full?9u:0u;
    if(vertex==0x1B0C072A3A86CE60ull)return (pixel==0xBAD1922EB0997980ull||pixel==0xCFDB4A05580199A2ull)?8u:0u;
    // Generated: eleven texture slots, more than the compact layout holds.
    if(vertex==0xBC8F91324274EDFAull)return pixel==0x04FA4C91143AE572ull?11u:0u;
    if(vertex==0xA67094102B3B810Aull)return (pixel==0xD730066814D6E6F3ull||pixel==0x9F781E6360A65514ull||pixel==0xD67246C1D922C188ull)?9u:0u;
    if(vertex!=0x24A752FF1236C93Eull)return 0;
    switch(pixel) {
    case 0xEC224AEFF735B6D8ull:return 3;
    case 0x2743EB1A2CE6DBD9ull: case 0x883D66ED23BD21ECull:
    case 0x318B598C9CCBAA80ull:return 11;
    case 0x54B895ACC5673694ull:return 10;
    case 0x7B9070D31E2EA9D3ull:return 10;
    case 0xC3C0321FEDC0B225ull: case 0xEFA6F49617EB0165ull:return 7;
    case 0x4F433AAB7C9B297Dull:return 6;
    case 0x3BE16D6DAB38EC59ull:return 8;
    case 0x26681032FC108A21ull: case 0x8ABB108538A44192ull:
    case 0xA51E345653B0E664ull:return 6;
    case 0x55F9FF1E2A77396Dull:return 10;
    case 0x41C63D10CAE0EF4Cull: case 0x98C74B6048D88EFBull:return 11;
    case 0xD8C504828DA91204ull: case 0x94D0ECEFA357D69Dull:return 12;

    default:return 0;
    }
}
constexpr bool is_wide_shadow_depth(uint64_t vertex,uint64_t pixel) noexcept {
    return vertex==0x24A752FF1236C93Eull && pixel==0xEC224AEFF735B6D8ull;
}
// The depth/stencil state a draw runs under. With STENCIL_ENABLE (bit 0) clear, the stencil function, the stencil operations and the
// back-face fields (bit 7 and bits 8 and up) are not in effect, and the title leaves in them whatever the last stencilled draw wrote: the
// ground's words were 0x700736, 0x708736, 0x708536 and, once the lake zone's water had drawn, 0x700236. Comparing the whole word refused
// every ground and shadow-layered draw of the zone ("raster state ... depth=0x700236"), so the zone drew with no ground. The adapters compare
// this instead; the z fields (bits 1, 2 and 4-6) are kept.
constexpr uint32_t effective_depth_control(uint32_t depth_control) noexcept {
    return (depth_control&1u)?depth_control:(depth_control&0x7Eu);
}
// The three words the adapters used to list, and the one the lake zone's ground carried: one state. A stencilled draw is a different state.
static_assert(effective_depth_control(0x700736u)==0x36u && effective_depth_control(0x708736u)==0x36u &&
              effective_depth_control(0x708536u)==0x36u && effective_depth_control(0x700236u)==0x36u);
static_assert(effective_depth_control(0x700732u)==0x32u && effective_depth_control(0x708732u)==0x32u);
static_assert(effective_depth_control(0x700737u)==0x700737u && effective_depth_control(0x700737u)!=0x36u);
// Measurement switch (native_strict_depth_words, off by default): restores the comparison the adapters made before the effective state, the three
// observed words and nothing else, so the zone that drew with no ground can be reproduced on the same binary and compared with the fix.
inline std::atomic<bool>& strict_depth_words() {
    static std::atomic<bool> strict{false};
    return strict;
}
// Depth attachments as 24-bit unorm + stencil (the title's kD24S8, which the emulated renderer uses when the device has it) instead of
// D32F + stencil. Set once at session creation (native_depth_unorm24). The Capitol dome z-fights on D32F and not on the emulated renderer.
inline std::atomic<bool>& depth_unorm24() {
    static std::atomic<bool> unorm24{false};
    return unorm24;
}
// The presentation surface's size as (width << 32) | height, 0 until a window presenter has its swapchain. Published when the swapchain is
// created and on every resize, so the output size can follow the surface (native_output_width/height 0) instead of a size written down for
// one machine. One word, so a reader never sees the width of one extent with the height of another.
inline std::atomic<uint64_t>& presentation_extent() {
    static std::atomic<uint64_t> extent{0};
    return extent;
}
inline void publish_presentation_extent(uint32_t width, uint32_t height) noexcept {
    presentation_extent().store((uint64_t(width) << 32) | height, std::memory_order_relaxed);
}
// native_aspect=letterbox: the frame is drawn at the largest 16:9 size inside the surface and the present centres it, clearing the bars.
inline std::atomic<bool>& present_letterbox() {
    static std::atomic<bool> letterbox{false};
    return letterbox;
}
// What the adapters compare: 0x36 (z test, z write, less-equal) or 0x32 (z test, no write) with stencil disabled, or the word itself.
inline uint32_t scene_depth_state(uint32_t depth_control) noexcept {
    if(strict_depth_words().load(std::memory_order_relaxed))
        return (depth_control==0x700736u||depth_control==0x708736u||depth_control==0x708536u)?0x36u:
               (depth_control==0x700732u||depth_control==0x708732u)?0x32u:depth_control;
    return effective_depth_control(depth_control);
}
// A packet of a depth-only (shadow) pass: the three depth ABIs, the wide shadow-depth material (scene_material_v1 with that shader pair), or a packet
// recorded from a draw whose bound target was a depth surface rather than RT0 (DrawPacket::depth_only, set from the guest's own target choice). The
// title's shadow pass can begin with any ABI, so a pass is classified by its first packet through this and never by the ABI alone: a 512x512 pass whose
// first draw was the wide material was run as an ordinary pass, its depth was not kept as a cascade, and every draw that samples both cascades (the
// ground) was skipped for that frame. Depth-ness is *not* read off the attachment words: RB_COLOR_INFO is a format-and-base word whose zero is a valid
// k8_8_8_8 target at base 0, so a zero colour word says nothing (measured: every scene packet, RT0's included, has colour=0 in this capture).
inline bool is_shadow_depth_packet(const DrawPacket& p) noexcept {
    if(p.depth_only) return true;
    return p.abi==DrawPacket::Abi::scene_depth_v1 || p.abi==DrawPacket::Abi::scene_depth_textured_v1 ||
        p.abi==DrawPacket::Abi::scene_depth_textured_v2 ||
        (p.abi==DrawPacket::Abi::scene_material_v1 && is_wide_shadow_depth(p.vertex_shader.source_hash,p.pixel_shader.source_hash));
}
inline uint32_t wide_material_source_texture_mask(uint64_t vertex,uint64_t pixel) noexcept {
    if(vertex==0x7201670929BE650Bull && pixel==0xEE8699C6656551C5ull)return 0x2007u;
    const auto count=wide_material_texture_count(vertex,pixel);
    if(vertex==0xC269FEE5D056F6EDull && pixel==0x9567C79307ACC6F5ull)return 0x0001u;
    if(vertex==0x5271E66C354355CEull && pixel==0x63A4C3C42DD46336ull)return 0x0007u;
    if(vertex==0xCF63C4DAC689BAE8ull && pixel==0x1E237FE2F03436E4ull)return 0x100fu;
    if(vertex==0x206488F3A45E6EB8ull && pixel==0x140A63F3E0C4F255ull)return 0xC7FFu;
    return vertex==0xEEB60DC788FC7901ull && pixel==0xD2C19D940F98E81Dull?0xC0FFu:
        count?((1u<<count)-1u):0u;
}
inline bool is_wide_material_packet(const DrawPacket& p) noexcept {
    return p.abi==DrawPacket::Abi::scene_material_v1 &&
        wide_material_texture_count(p.vertex_shader.source_hash,p.pixel_shader.source_hash)!=0;
}
// Subsequent pass draws must omit initial attachments; they load prior writes.
// native_trust_admitted_packets (default off): see DrawPacket::admitted.
bool& trust_admitted_packets_setting();
// native_lean_texture_prefetch_skip (default off, presenter-investigation-4 N4): validation and the pass loop do not prefetch the TexturePacket arrays of
// a draw the converter cleared for the lean path with a binding id, which the lean path never reads.
bool& lean_texture_prefetch_skip_setting();
// native_ledger_prefetch: ExecutionLedger::prepare's per-draw loop prefetches the lines it reads of the packet this many ahead (0 = off).
uint32_t& ledger_prefetch_setting();
// native_packet_prefetch_hot (native_packet_hot_layout; default on since dv501, ab501hl): the packet-ahead prefetch of validate_pass and the pass loop fetches only the
// presenter's per-draw lines - the members before shader_controls, and the line of its engaged flag - instead of every line of the packet
// (23 before the hot layout; 12 of 23 now). Hints only: nothing read or written changes.
bool& packet_prefetch_hot_setting();
inline void prefetch_packet(const DrawPacket& p,bool hot) noexcept {
    const char* base=reinterpret_cast<const char*>(&p);
    if(!hot) {for(size_t line=0;line<sizeof(DrawPacket);line+=64)__builtin_prefetch(base+line);return;}
    const char* end=reinterpret_cast<const char*>(&p.shader_controls);
    for(const char* line=base;line<end;line+=64)__builtin_prefetch(line);
    __builtin_prefetch(reinterpret_cast<const char*>(&p.shader_controls+1)-1);
}
inline bool lean_planned_from_memo(const DrawPacket& p) {return p.lean_checked && p.lean_decline==0xFF && p.lean_binding_id;}
// A pass's packets: a contiguous run, or pointers to packets wherever they live (the composer passes the scene's own packets in pass order
// instead of moving each ~1.2 KB packet into a pass vector and back, presenter-investigation-2026-10-27.md P1).
class PacketRefs {
public:
    PacketRefs() = default;
    PacketRefs(std::span<const DrawPacket> packets) noexcept : contiguous_(packets.data()), size_(packets.size()) {}
    PacketRefs(std::span<DrawPacket> packets) noexcept : contiguous_(packets.data()), size_(packets.size()) {}
    PacketRefs(const std::vector<DrawPacket>& packets) noexcept : contiguous_(packets.data()), size_(packets.size()) {}
    template<size_t N> PacketRefs(const std::array<DrawPacket,N>& packets) noexcept : contiguous_(packets.data()), size_(N) {}
    PacketRefs(std::span<const DrawPacket* const> packets) noexcept : pointers_(packets.data()), size_(packets.size()) {}
    PacketRefs(std::span<DrawPacket* const> packets) noexcept
        : pointers_(const_cast<const DrawPacket* const*>(packets.data())), size_(packets.size()) {}
    const DrawPacket& operator[](size_t i) const noexcept {return pointers_?*pointers_[i]:contiguous_[i];}
    size_t size() const noexcept {return size_;}
    bool empty() const noexcept {return size_==0;}
    const DrawPacket& front() const noexcept {return (*this)[0];}
    const DrawPacket& back() const noexcept {return (*this)[size_-1];}
    PacketRefs first(size_t count) const noexcept {PacketRefs r=*this;r.size_=count;return r;}
    PacketRefs subspan(size_t offset,size_t count) const noexcept {
        PacketRefs r;r.size_=count;
        if(pointers_)r.pointers_=pointers_+offset;else r.contiguous_=contiguous_+offset;
        return r;
    }
    class iterator {
    public:
        using iterator_category=std::random_access_iterator_tag;using value_type=DrawPacket;using difference_type=std::ptrdiff_t;
        using pointer=const DrawPacket*;using reference=const DrawPacket&;
        iterator() = default;
        iterator(const PacketRefs* refs,size_t at) noexcept : refs_(refs),at_(at) {}
        reference operator*() const noexcept {return (*refs_)[at_];}
        pointer operator->() const noexcept {return &(*refs_)[at_];}
        iterator& operator++() noexcept {++at_;return *this;}
        iterator operator++(int) noexcept {iterator old=*this;++at_;return old;}
        iterator& operator--() noexcept {--at_;return *this;}
        iterator& operator+=(difference_type n) noexcept {at_+=size_t(n);return *this;}
        iterator operator+(difference_type n) const noexcept {return {refs_,at_+size_t(n)};}
        difference_type operator-(const iterator& other) const noexcept {return difference_type(at_)-difference_type(other.at_);}
        reference operator[](difference_type n) const noexcept {return (*refs_)[at_+size_t(n)];}
        bool operator==(const iterator& other) const noexcept {return at_==other.at_;}
        bool operator!=(const iterator& other) const noexcept {return at_!=other.at_;}
        bool operator<(const iterator& other) const noexcept {return at_<other.at_;}
    private:
        const PacketRefs* refs_=nullptr;size_t at_=0;
    };
    iterator begin() const noexcept {return {this,0};}
    iterator end() const noexcept {return {this,size_};}
private:
    const DrawPacket* contiguous_=nullptr;
    const DrawPacket* const* pointers_=nullptr;
    size_t size_=0;
};
void validate_packet(const DrawPacket& packet, bool first_draw=true);
void validate_pass(PacketRefs packets, bool initialize=true);
// The same pass checks, with each packet's own validate_packet already run by the caller (concurrently, native_parallel_validate):
// checked[i] holds what it threw for packet i at its pass position, or is null when the packet passed. Errors surface in the same order.
void validate_pass(PacketRefs packets, bool initialize, std::span<const std::exception_ptr> checked);
// Exact owned-input identity, including frame/generation and float bit patterns.
// Texture storage may be inline or interned; compare the effective bytes.
// This does not establish GPU completion or authorize guest suppression.
bool same_draw_packet(const DrawPacket& a,const DrawPacket& b) noexcept;
// Initial attachments are tracked separately as clears, uploads or completed
// attachment dependencies. All remaining owned draw inputs must stay exact.
bool same_draw_packet_inputs(const DrawPacket& a,const DrawPacket& b) noexcept;
const char* draw_packet_input_difference(const DrawPacket& a,const DrawPacket& b) noexcept;
// Private packet allocations; shared immutable texture storage is charged by
// its owner once, separately from every packet that references it.
size_t draw_packet_owned_bytes(const DrawPacket&);
}
