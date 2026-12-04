#pragma once
#include "title_operation_stream.h"

namespace thps::native_renderer {
// Only finite geometry removed by an audited adapter and clipping convention
// qualifies. Unsupported state or missing input is never a no-op.
//
// Atmosphere joins the other three: a fully clipped atmosphere polygon is finite
// geometry removed by the same clipping convention, and it was the one family of
// the four with no way to say so - it threw instead, so 538 draws across the two
// atmosphere zones were refused as errors rather than admitted as no-ops.
enum class TitleSceneNoOpReason { none, fully_clipped_color, fully_clipped_environment, fully_clipped_material,
    fully_clipped_atmosphere };
inline bool qualified_title_scene_no_op(TitleSceneNoOpReason reason) {
    return reason==TitleSceneNoOpReason::fully_clipped_color || reason==TitleSceneNoOpReason::fully_clipped_environment ||
        reason==TitleSceneNoOpReason::fully_clipped_material || reason==TitleSceneNoOpReason::fully_clipped_atmosphere;
}
struct TitleSceneNoOp {
    TitleOperationIdentity operation;
    TitleSceneNoOpReason reason=TitleSceneNoOpReason::none;
};
}
