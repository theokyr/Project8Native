#pragma once
#include "title_ui_geometry.h"
#include <array>
#include <bitset>
#include <optional>
namespace thps::native_renderer {
// Title-owned raster fields observed at CPU setters; no PM4 parser.
class TitleRasterState {
public:
    enum Field {surface,color_target,depth_target,window_offset,scissor_tl,scissor_br,
        color_mask,alpha_reference,xscale,xoffset,yscale,yoffset,zscale,zoffset,
        depth_control,blend_control,color_control,clip_control,raster_control,vte_control,
        vertex_control,ui_count,
        mode_control=ui_count,blend1,blend2,blend3,color1,color2,color3,
        index_offset,min_index,max_index,stencil_reference,screen_tl,screen_br,index_reset,
        // PA_SU_POLY_OFFSET_FRONT_SCALE/OFFSET, BACK_SCALE/OFFSET (float words): the title's depth bias.
        poly_front_scale,poly_front_offset,poly_back_scale,poly_back_offset,count};
    // 823C1788 emits one BE word for each selected MSB-first dirty bit.
    // Reads and publication are atomic; unrelated emitted fields are ignored.
    void emit(uint32_t first,uint64_t dirty,uint32_t source,ReadUiBytes,void*);
    // 823B6618 direct branch emits zero window offset and packed 14-bit bounds.
    // Indirect branches invalidate these fields until their semantics are owned.
    void window(std::array<uint32_t,4> bounds,bool direct);
    uint32_t get(Field) const;
    // Authored projections may publish fields written directly by the owner.
    void set(Field,uint32_t);
    void reset();
    std::optional<uint32_t> owned(Field field) const {return known_.test(field)?std::optional(words_.at(field)):std::nullopt;}
    bool operator==(const TitleRasterState& other) const {return known_==other.known_ && words_==other.words_;}
    // The first field the two states disagree on (known or word), or count.
    uint32_t first_difference(const TitleRasterState& other) const {
        for(uint32_t i=0;i<count;++i)if(known_.test(i)!=other.known_.test(i) || words_[i]!=other.words_[i])return i;
        return count;
    }
private:
    std::array<uint32_t,count> words_{};
    std::bitset<count> known_;
};
// Translate the qualified live UI state into native packet raster semantics.
void bind_title_raster(DrawPacket&,const TitleRasterState&);
}
