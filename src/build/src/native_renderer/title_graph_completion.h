#pragma once
#include <cstdint>

namespace thps::native_renderer {
// Recorded after the validated scene -> postfx -> UI -> gamma path completes
// on the GPU. Submission count identifies that state; it does not describe
// graph shape (one shadow pass made V1004 total 21).
struct TitleGraphCompletion {
    std::uint64_t frame=0,first_scene=0,last_ui=0,gamma=0,submission=0;
    bool direct_postfx=false;
    bool matches(std::uint64_t current_frame,std::uint64_t first_draw,
                 std::uint64_t last_draw,std::uint64_t completed,
                 std::uint32_t width,std::uint32_t height) const noexcept {
        return frame && first_scene && first_scene<last_ui && last_ui<4096 &&
            gamma==(direct_postfx?last_ui:last_ui+1) && submission && submission==completed &&
            frame==current_frame && first_draw==gamma && last_draw==gamma &&
            width==1040 && height==584;
    }
};
}
