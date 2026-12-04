#include "../src/launcher_input_policy.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "launcher_input_policy_test: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  using namespace thps;

  constexpr std::array keys{LauncherKeyKind::Other, LauncherKeyKind::Back};
  constexpr std::array phases{LauncherKeyPhase::Down, LauncherKeyPhase::Up};
  constexpr std::array repeats{false, true};

  for (const auto key : keys) {
    for (const auto phase : phases) {
      for (const bool repeat : repeats) {
        const auto actual = ClassifyLauncherKeyEvent(key, phase, repeat);
        const auto expected =
            key == LauncherKeyKind::Other
                ? LauncherKeyDisposition::ForwardToDocument
            : phase == LauncherKeyPhase::Down && !repeat
                ? LauncherKeyDisposition::DispatchBack
                : LauncherKeyDisposition::Consume;
        Check(actual == expected,
              "the key/phase/repeat matrix has one exact disposition");
      }
    }
  }

  Check(ClassifyLauncherKeyEvent(LauncherKeyKind::Back,
                                 LauncherKeyPhase::Down, false) ==
            LauncherKeyDisposition::DispatchBack,
        "only the initial Back keydown dispatches the semantic action");
  Check(ClassifyLauncherKeyEvent(LauncherKeyKind::Back,
                                 LauncherKeyPhase::Down, true) ==
            LauncherKeyDisposition::Consume &&
            ClassifyLauncherKeyEvent(LauncherKeyKind::Back,
                                     LauncherKeyPhase::Up, false) ==
                LauncherKeyDisposition::Consume,
        "Back repeat and release are consumed");

  // v1 semantic keys (plan M2): one dispatch per physical press, never a
  // repeat, never a release, never forwarded to the document.
  struct Semantic {
    LauncherKeyKind key;
    LauncherKeyDisposition dispatch;
  };
  constexpr std::array semantic{
      Semantic{LauncherKeyKind::Back, LauncherKeyDisposition::DispatchBack},
      Semantic{LauncherKeyKind::Reset, LauncherKeyDisposition::DispatchReset},
      Semantic{LauncherKeyKind::Help, LauncherKeyDisposition::DispatchHelp},
      Semantic{LauncherKeyKind::PagePrev,
               LauncherKeyDisposition::DispatchPagePrev},
      Semantic{LauncherKeyKind::PageNext,
               LauncherKeyDisposition::DispatchPageNext},
  };
  for (const Semantic& entry : semantic) {
    Check(ClassifyLauncherKeyEvent(entry.key, LauncherKeyPhase::Down, false) ==
              entry.dispatch,
          "the first keydown of a semantic key dispatches its own intent");
    Check(ClassifyLauncherKeyEvent(entry.key, LauncherKeyPhase::Down, true) ==
              LauncherKeyDisposition::Consume,
          "holding a semantic key never repeats the intent (Reset must not auto-repeat)");
    Check(ClassifyLauncherKeyEvent(entry.key, LauncherKeyPhase::Up, false) ==
                  LauncherKeyDisposition::Consume &&
              ClassifyLauncherKeyEvent(entry.key, LauncherKeyPhase::Up, true) ==
                  LauncherKeyDisposition::Consume,
          "releasing a semantic key is consumed");
  }
  for (const auto phase : phases) {
    for (const bool repeat : repeats) {
      Check(ClassifyLauncherKeyEvent(LauncherKeyKind::Other, phase, repeat) ==
                LauncherKeyDisposition::ForwardToDocument,
            "ordinary keys always reach the document");
    }
  }

  constexpr std::array pointer_buttons{
      LauncherPointerButtonKind::Primary,
      LauncherPointerButtonKind::Secondary,
      LauncherPointerButtonKind::Other,
  };
  constexpr std::array pointer_phases{
      LauncherPointerButtonPhase::Down,
      LauncherPointerButtonPhase::Up,
  };
  for (const auto button : pointer_buttons) {
    for (const auto phase : pointer_phases) {
      const auto actual =
          ClassifyLauncherPointerButtonEvent(button, phase);
      const auto expected =
          button != LauncherPointerButtonKind::Secondary
              ? LauncherPointerDisposition::ForwardToDocument
          : phase == LauncherPointerButtonPhase::Down
              ? LauncherPointerDisposition::DispatchBack
              : LauncherPointerDisposition::Consume;
      Check(actual == expected,
            "the pointer-button/phase matrix has one exact disposition");
    }
  }

  Check(ClassifyLauncherPointerButtonEvent(
            LauncherPointerButtonKind::Secondary,
            LauncherPointerButtonPhase::Down) ==
            LauncherPointerDisposition::DispatchBack,
        "secondary down dispatches exactly one semantic Back action");
  Check(ClassifyLauncherPointerButtonEvent(
            LauncherPointerButtonKind::Secondary,
            LauncherPointerButtonPhase::Up) ==
            LauncherPointerDisposition::Consume,
        "secondary release is consumed instead of reaching the document");
  Check(ClassifyLauncherPointerButtonEvent(
            LauncherPointerButtonKind::Primary,
            LauncherPointerButtonPhase::Down) ==
                LauncherPointerDisposition::ForwardToDocument &&
            ClassifyLauncherPointerButtonEvent(
                LauncherPointerButtonKind::Primary,
                LauncherPointerButtonPhase::Up) ==
                LauncherPointerDisposition::ForwardToDocument &&
            ClassifyLauncherPointerButtonEvent(
                LauncherPointerButtonKind::Other,
                LauncherPointerButtonPhase::Down) ==
                LauncherPointerDisposition::ForwardToDocument &&
            ClassifyLauncherPointerButtonEvent(
                LauncherPointerButtonKind::Other,
                LauncherPointerButtonPhase::Up) ==
                LauncherPointerDisposition::ForwardToDocument,
        "primary and other pointer buttons retain exact RmlUi forwarding");
  return 0;
}
