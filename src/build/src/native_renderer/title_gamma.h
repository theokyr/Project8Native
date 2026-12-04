#pragma once
#include "title_ui_geometry.h"
#include <array>
#include <optional>

namespace thps::native_renderer {
// Owner 823C50B8 consumes three 256-entry big-endian u16 channels, R/G/B.
// Its ten-bit packing discards the six low bits of each input. This consumes
// the cooked CPU ramp before command emission; it does not query GPU state or
// replace the upstream display-gamma transform in 823C4D90.
std::array<uint32_t,256> copy_title_gamma(uint32_t address,ReadUiBytes read,void* context);
using TitleGammaRamp=std::array<uint32_t,256>;
// Complete device-property snapshots may cross CPU threads. The caller
// serializes these methods, not the retail upload. No partial, failed or
// overlapping upload is usable, and an unknown ramp has no invented default.
class TitleGammaState {
public:
    uint64_t begin();
    void complete(uint64_t token,std::optional<TitleGammaRamp> ramp);
    const std::optional<TitleGammaRamp>& snapshot() const {return ramp_;}
private:
    std::array<uint64_t,8> active_{};
    uint64_t sequence_=0;
    bool overlap_=false,failed_=false;
    std::optional<TitleGammaRamp> ramp_;
};
}
