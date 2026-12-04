#include "title_state_bridge_policy.h"

#include <cstdlib>

int main() {
  using thps8::hooks::SelectTitleBridgeMode;
  using thps8::hooks::TitleBridgeMode;

  if (SelectTitleBridgeMode(false, false) != TitleBridgeMode::Product)
    return EXIT_FAILURE;
  if (SelectTitleBridgeMode(false, true) != TitleBridgeMode::Product)
    return EXIT_FAILURE;
  if (SelectTitleBridgeMode(true, false) != TitleBridgeMode::Product)
    return EXIT_FAILURE;
  if (SelectTitleBridgeMode(true, true) != TitleBridgeMode::Diagnostic)
    return EXIT_FAILURE;
  return EXIT_SUCCESS;
}
