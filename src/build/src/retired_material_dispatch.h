#pragma once

#include <cstdint>

namespace thps8 {
// At the audited 0x82356880 dispatch only, a retired wrapper's null slot has
// the same outcome as the retail no-op implementation. Preserve every nonzero
// target, including unknown ones, so unrelated dispatch errors still trap.
constexpr std::uint32_t retired_material_dispatch_target(std::uint32_t target) {
    return target == 0 ? 0x823E9700u : target;
}
}
