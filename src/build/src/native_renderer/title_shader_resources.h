#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace thps::native_renderer {
struct TitleVertexResource {
    uint32_t fetch=0,stride_words=0;
    bool operator==(const TitleVertexResource&) const = default;
};
struct TitleVertexFetch {
    uint32_t fetch=0,stride_words=0,source_register=0,source_component=0;
    uint32_t instruction=0,destination_register=0,format=0;
    int32_t offset_words=0,exponent=0;
    std::array<uint32_t,4> swizzle{};
    bool source_relative=false,destination_relative=false,index_rounded=false;
    bool is_signed=false,is_normalized=false,signed_rf=false,mini=false,predicated=false;
    bool operator==(const TitleVertexFetch&) const = default;
};
struct TitleTextureFetch {
    uint32_t instruction=0,fetch=0,opcode=0;
    uint32_t mag_filter=0,min_filter=0,mip_filter=0,aniso_filter=0;
    int32_t lod_bias_sixteenths=0,offset_x_halves=0,offset_y_halves=0,offset_z_halves=0;
    bool computed_lod=false,register_lod=false,register_gradients=false;
    bool operator==(const TitleTextureFetch&) const = default;
};
struct TitleShaderResources {
    // Ascending fetch index, independent of instruction/binding encounter order.
    std::vector<TitleVertexResource> vertices;
    // Consumed declarations in static instruction encounter order. Addressing
    // comes from the last full fetch; format/offset/swizzle belong to each fetch.
    std::vector<TitleVertexFetch> fetches;
    // Texture instructions in static encounter order. Filter value3 and
    // anisotropy value7 defer to the fetch descriptor.
    std::vector<TitleTextureFetch> textures;
    uint32_t texture_mask=0;
    bool operator==(const TitleShaderResources&) const = default;
};
// Static resource use across every listed exec clause, including conditional
// clauses. Mini vertex fetches inherit the preceding full fetch's addressing.
// Input is owned host-order words. This does not execute or validate shader ALU,
// recover declaration patching, or determine whether a runtime branch is taken.
TitleShaderResources analyze_title_shader_resources(std::span<const uint32_t>);
// A program's resource plan, shared by every draw of the program (a draw record carries three: as values each was three vectors copied
// on the guest's hook and freed on another thread). Read through `->` or the const conversion; `edit()` is the only mutable access and
// makes a private copy first when the plan is shared.
class SharedResources {
public:
    SharedResources()=default;
    SharedResources(TitleShaderResources resources):resources_(std::make_shared<TitleShaderResources>(std::move(resources))) {}
    TitleShaderResources& edit() {
        if(!resources_ || resources_.use_count()>1)resources_=std::make_shared<TitleShaderResources>(value());
        return *resources_;
    }
    const TitleShaderResources& value() const noexcept {return resources_?*resources_:empty_resources();}
    operator const TitleShaderResources&() const noexcept {return value();}
    const TitleShaderResources* operator->() const noexcept {return &value();}
    bool operator==(const SharedResources& other) const {return resources_==other.resources_ || value()==other.value();}
    bool operator==(const TitleShaderResources& other) const {return value()==other;}
private:
    static const TitleShaderResources& empty_resources() noexcept {static const TitleShaderResources empty;return empty;}
    std::shared_ptr<TitleShaderResources> resources_;   // never changed while shared (edit() copies first)
};
}
