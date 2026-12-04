#pragma once
#include "title_operation_stream.h"
#include "title_shader_constants.h"
#include "title_viewport.h"
#include "title_resolve_inputs.h"
#include <map>

namespace thps::native_renderer {
// Geometry is copied at 823B42A8 entry. Remaining inputs are copied after the
// CPU state flush, before the successful allocation's command construction.
// Texture descriptors are owned here; GPU-produced texels are not CPU uploads.
struct TitlePostfxInputs {
    TitleOperationIdentity operation;
    struct Source {
        TitleResolveInputs resolve;
        std::optional<TitleOperationIdentity> postfx_producer;
    };
    std::array<std::optional<Source>,2> sources;
    static constexpr std::array<uint32_t,14> constants={0,1,2,3,4,5,6,255,53,54,128,129,130,254};
    static constexpr std::array<TitleRasterState::Field,8> fields={
        TitleRasterState::color_mask,TitleRasterState::depth_control,TitleRasterState::color_control,
        TitleRasterState::alpha_reference,TitleRasterState::blend_control,
        TitleRasterState::color_target,TitleRasterState::depth_target,TitleRasterState::surface};
    std::array<uint8_t,72> vertices{};
    std::array<std::array<uint32_t,4>,14> pixel{};
    std::array<uint32_t,8> raster{};
    std::array<float,6> viewport{};
    uint32_t texture_mask=0;
    std::array<std::array<uint32_t,6>,2> fetch{};
    std::vector<uint32_t> vertex_code,pixel_code;
    size_t byte_size() const {return sizeof(*this)+(vertex_code.capacity()+pixel_code.capacity())*4;}
};
// `identity_program`: the caller has named the vertex program by its SDK identity (the recipe table). The vertex fetch layout check
// is then skipped: the microcode's own fetch record does not carry the stride the table's layout names (the chain's vertex program
// reads stride 0 there), and the identity already fixes the program. The bridge passes false.
TitlePostfxInputs copy_title_postfx_inputs(TitleFrameIdentity,std::array<uint8_t,72>,
    const TitleShaderConstants&,const TitleRasterState&,ReadUiBytes virtual_read,ReadUiBytes physical_read,void*,
    bool identity_program=false);
void verify_title_postfx_inputs(const TitlePostfxInputs& cpu,const TitlePostfxInputs& oracle);
// CPU submission history, independent of the late oracle's consumption queues.
// Snapshots keep earlier versions when the same resolve address is overwritten.
class TitlePostfxResolveHistory {
    struct Write {TitleOperationIdentity operation;std::array<uint32_t,3> target;};
    std::optional<Write> last_postfx_;
    uint64_t last_resolve_call_=0;
    std::map<uint32_t,TitlePostfxInputs::Source> resolves_;
public:
    void record_postfx(const TitlePostfxInputs&);
    void record_resolve(const TitleResolveInputs&);
    void prepare(TitlePostfxInputs&) const;
};
// Zero identifies a source outside the current frame's CPU postfx producers.
// Its captured texels remain diagnostic input until that producer is admitted.
std::array<uint64_t,2> title_postfx_source_draws(const TitlePostfxInputs&);
DrawPacket::ExposureHistory title_exposure_history(const TitlePostfxInputs&);
// Native startup owns a zero bootstrap value, not the retail allocation's
// unspecified initial texels. The renderer must hide its priming frame.
TexturePacket prepare_title_exposure_bootstrap(const TitlePostfxInputs&);
DrawPacket::PostfxGraph title_postfx_graph_inputs(const TitlePostfxInputs&);
struct TitlePostfxTexture {TexturePacket texture;bool native=false;};
// Same-frame resolves need no physical-memory reader. Only an explicitly
// designated 1x1 exposure-history seed may read diagnostic texels.
TitlePostfxTexture prepare_title_postfx_texture(const TitlePostfxInputs&,uint32_t slot,
    bool diagnostic_exposure_seed,ReadUiBytes physical_read,void*);
}
