#include "retired_material_dispatch.h"

#include <rex/ppc/context.h>

// C++ linkage matches the generated mid-assembly hook declaration.
void ThpsP8RetiredMaterialDispatch(PPCRegister& target) {
    target.u64 = thps8::retired_material_dispatch_target(target.u32);
}
