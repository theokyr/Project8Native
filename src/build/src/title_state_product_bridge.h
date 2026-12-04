#pragma once

#include "title_state_hooks.h"

namespace thps8::hooks {

// Publishes the product owner behind the generated frame-boundary override.
// Unlike the diagnostics installer, this does not replace any unrelated
// dispatcher slot.
[[nodiscard]] InstallStatus
InstallLinkedTitleStateOverride(TitleStateHooks& hooks,
                                bool install_diagnostic_dispatcher);

}  // namespace thps8::hooks
