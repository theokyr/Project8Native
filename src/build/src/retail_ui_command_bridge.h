#pragma once
#include "retail_ui_command_epoch.h"
#include "retail_ui_draw_capture.h"

namespace thps8::retail_ui {
void ArmCommandCapture(uint32_t sequence, uint32_t root) noexcept;
void ObserveCommandClone(uint32_t original, uint32_t clone,
                         uint32_t expected_vtable = 0x820172b0) noexcept;
PrimitiveMatch CommandCloneMatch(uint32_t clone, uint64_t& generation) noexcept;
bool CommandGeometryActive() noexcept;
void ObserveCommandGeometry(const DrawCapture& capture,
                            const std::array<uint32_t, 64>& primitives, uint32_t stack) noexcept;
}  // namespace thps8::retail_ui
