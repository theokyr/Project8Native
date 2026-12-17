// The guest half of the native exit (native_exit.h): what the title bridges call from their RunScript and menu-event
// overrides. Compiled into the game only; the controller's logic is tested without it.
#pragma once

#include <cstdint>

struct PPCContext;

namespace thps::native_exit {

// After the title's RunScript (0x822109A0) of `script` returned. `context` is the generated caller's context; it is left
// exactly as retail returned it.
void AfterRunScript(std::uint32_t script, PPCContext& context, std::uint8_t* base) noexcept;

// After the title's menu event dispatch (0x82228628) for (event, target).
void AfterMenuEvent(std::uint32_t event, std::uint32_t target) noexcept;

}  // namespace thps::native_exit
