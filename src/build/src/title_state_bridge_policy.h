#pragma once

namespace thps8::hooks {

enum class TitleBridgeMode {
  Product,
  Diagnostic,
};

// The product bridge is unconditional. The runtime probe may only add
// diagnostics when those diagnostics were compiled into the binary.
[[nodiscard]] constexpr TitleBridgeMode SelectTitleBridgeMode(
    bool diagnostics_compiled, bool diagnostics_requested) noexcept {
  return diagnostics_compiled && diagnostics_requested
             ? TitleBridgeMode::Diagnostic
             : TitleBridgeMode::Product;
}

}  // namespace thps8::hooks
