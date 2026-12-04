#include "retired_material_dispatch.h"

#include <array>
#include <iostream>

int main() {
    int failures = thps8::retired_material_dispatch_target(0) != 0x823E9700u;
    // Preserve both measured retail targets and invalid nonzero addresses;
    // only the observed null slot may acquire the no-op outcome.
    for (const auto target : std::array<std::uint32_t, 6>{
             0x82355FF8u, 0x823E9700u, 1u, 0x80000000u, 0xFFFFFFFFu, 0xDEADBEEFu}) {
        if (thps8::retired_material_dispatch_target(target) != target) ++failures;
    }
    std::cout << "retired material dispatch failures=" << failures << '\n';
    return failures ? 1 : 0;
}
