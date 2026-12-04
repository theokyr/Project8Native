#include "retail_capture_ui.h"

#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "retail_capture_ui_test: " << message << '\n';
    std::exit(1);
  }
}

Snapshot Menu(CaptureMenu menu) {
  const auto route = CaptureMenuRouteFor(menu);
  Snapshot snapshot;
  snapshot.lookup_status = Status::Complete;
  snapshot.element.status = Status::Complete;
  snapshot.element.hierarchy_status = Status::Complete;
  snapshot.element.suppression_status = Status::Complete;
  snapshot.element.address = 0x4000u;
  snapshot.element.id = route.target;
  snapshot.ancestry_status = Status::Complete;
  if (route.ancestor != 0) {
    snapshot.ancestor_count = 1;
    snapshot.ancestry[0].hierarchy_status = Status::Complete;
    snapshot.ancestry[0].id = route.ancestor;
  }
  snapshot.focus_count = 1;
  snapshot.focus[0].id = route.target;
  snapshot.focus[0].slot = 0;
  snapshot.focus_status[0] = Status::Complete;
  return snapshot;
}
}  // namespace

int main() {
  for (const auto menu : {CaptureMenu::Intro, CaptureMenu::MainMenu,
                          CaptureMenu::SelectSkater, CaptureMenu::FreeSkateReady,
                          CaptureMenu::IntroMovie}) {
    const auto snapshot = Menu(menu);
    const auto evidence = EvaluateCaptureMenuSnapshot(
        menu, snapshot, true, snapshot.element.address);
    Check(evidence.ready && evidence.active_focus &&
              evidence.reason == CaptureMenuReason::Ready,
          "each exact current menu is admitted");
    Check(!EvaluateCaptureMenuSnapshot(menu, Snapshot{}, true).ready,
          "unavailable menu stays closed even with an old READY latch");
  }

  auto snapshot = Menu(CaptureMenu::MainMenu);
  snapshot.lookup_status = Status::Missing;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::MainMenu, snapshot, true).ready,
        "absent menu is rejected");
  snapshot = Menu(CaptureMenu::MainMenu);
  snapshot.ancestry[0].id ^= 1u;
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::MainMenu, snapshot, true).reason ==
            CaptureMenuReason::AncestorMissing,
        "correct menu ID under a different parent is rejected");
  snapshot = Menu(CaptureMenu::MainMenu);
  snapshot.element.inherited_suppressed = true;
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::MainMenu, snapshot, true).reason ==
            CaptureMenuReason::Suppressed,
        "suppressed menu is rejected");
  snapshot = Menu(CaptureMenu::MainMenu);
  snapshot.element.suppression_status = Status::Unreadable;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::MainMenu, snapshot, true).ready,
        "unknown inherited suppression stays closed");
  snapshot = Menu(CaptureMenu::SelectSkater);
  snapshot.focus[0].id ^= 1u;
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).reason ==
            CaptureMenuReason::Focus,
        "focus on a different element does not admit skater selection");
  snapshot = Menu(CaptureMenu::SelectSkater);
  snapshot.focus[0].exclusion = 1;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).ready,
        "excluded focus record is rejected");
  snapshot.focus[1] = snapshot.focus[0];
  snapshot.focus[1].exclusion = 0;
  snapshot.focus_count = 2;
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).ready,
        "a separate active exact focus record is sufficient");
  snapshot.focus_status[0] = Status::Truncated;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).ready,
        "incomplete focus traversal stays closed");
  snapshot = Menu(CaptureMenu::SelectSkater);
  snapshot.focus_count = snapshot.focus.size() + 1;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).ready,
        "oversized focus count is rejected before indexing");
  snapshot = Menu(CaptureMenu::SelectSkater);
  snapshot.ancestor_count = snapshot.ancestry.size() + 1;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::SelectSkater, snapshot, true).ready,
        "oversized ancestor count is rejected before indexing");

  snapshot = Menu(CaptureMenu::FreeSkateReady);
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::FreeSkateReady, snapshot, false).reason ==
            CaptureMenuReason::ReadyLatch,
        "READY requires observed create completion");
  snapshot.ancestry[0].id = CaptureMenuRouteFor(CaptureMenu::SelectSkater).ancestor;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::FreeSkateReady, snapshot, true).ready,
        "stale completion cannot admit a reused menu under the wrong root");
  for (const auto script : {0xC13C34E2u, 0xE982CF82u, 0xFEB64820u, 0x1F196273u}) {
    Check(CaptureMenuLifecycleRevokesReady(script),
          "READY and main-menu lifecycle starts revoke old completion");
  }
  Check(!CaptureMenuLifecycleRevokesReady(0x12345678u),
        "unrelated scripts do not revoke completion");

  snapshot = Menu(CaptureMenu::IntroMovie);
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::IntroMovie, snapshot, false).reason ==
            CaptureMenuReason::IntroMovieStage,
        "original focused press-Start anchor does not prove movie-control stage");
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::IntroMovie, snapshot, false,
                                   0x5000u).reason ==
            CaptureMenuReason::IntroMovieLifetime,
        "same QB ID at another address does not satisfy captured incarnation");
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::IntroMovie, snapshot, false,
                                   0x4000u).ready,
        "completed movie-control incarnation with active focus is ready");
  snapshot.focus[0].exclusion = 1;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::IntroMovie, snapshot, false,
                                    0x4000u).ready,
        "same movie-control incarnation still needs current active focus");
  snapshot = Menu(CaptureMenu::IntroMovie);
  snapshot.lookup_status = Status::Missing;
  Check(!EvaluateCaptureMenuSnapshot(CaptureMenu::IntroMovie, snapshot, false,
                                    0x4000u).ready,
        "stale movie-control address and focus cannot admit a destroyed anchor");
  for (const auto script : {0x6F90EE60u, 0xE41BF591u, 0xFEB64820u, 0x1F196273u}) {
    Check(CaptureMenuLifecycleRevokesIntroMovie(script),
          "intro and main-menu lifecycle starts revoke movie-control identity");
  }
  Check(!CaptureMenuLifecycleRevokesIntroMovie(0x12345678u),
        "unrelated scripts do not revoke movie-control identity");
  static_assert(static_cast<unsigned>(CaptureMenu::IntroMovie) == 4u);

  CaptureMenuVmReturnState before{true, kCaptureFreeSkateReadyCreate, 0u,
                                  0x82001000u, 0u, 0u};
  CaptureMenuVmReturnState after{true, kCaptureFreeSkateReadyCreate, 0u, 0u,
                                 0u, 0u};
  Check(CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "queued top-level READY completion is reachable at ENDSCRIPT");
  Check(!CaptureMenuVmCompleted(0x8220FB9Cu, before, after),
        "RETURN and unrelated callers cannot impersonate exact ENDSCRIPT seam");
  after.pc = 0x82002000u;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "conditional top-level continuation is not completion");
  after.pc = 0;
  after.valid = false;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "unreadable post-state cannot publish completion");
  after.valid = true;
  before.pc = 0;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "already-finished VM cannot produce another completion");

  before = {true, kCaptureIntroMovieCreate, 2u, 0x82001000u,
            0xE41BF591u, 0x82003000u};
  after = {true, 0xE41BF591u, 1u, 0x82003000u, 0u, 0u};
  Check(CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "nested caching-finished completion restores the exact movie caller");
  before.script = kCaptureFreeSkateReadyCreate;
  Check(CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "READY also supports a proven nested return");
  before.script = kCaptureIntroMovieCreate;
  after.depth = 0;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "popping more than one frame cannot publish completion");
  after.depth = 1;
  after.pc ^= 4u;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "wrong restored continuation cannot publish completion");
  after.pc ^= 4u;
  after.script ^= 1u;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "wrong restored caller cannot publish completion");
  after.script ^= 1u;
  before.parent_script = after.script = 0x12345678u;
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "caching script completed under another caller is not the intro stage");
  before = {true, kCaptureIntroMovieCreate, 0u, 0x82001000u, 0u, 0u};
  after = {true, kCaptureIntroMovieCreate, 0u, 0u, 0u, 0u};
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "standalone caching script lacks the required natural movie caller");
  before = {true, kCaptureFreeSkateReadyCreate, kCaptureMenuVmDepthLimit + 1u,
            0x82001000u, 0xE41BF591u, 0x82003000u};
  after = {true, 0xE41BF591u, kCaptureMenuVmDepthLimit, 0x82003000u, 0u, 0u};
  Check(!CaptureMenuVmCompleted(0x8220FB34u, before, after),
        "over-budget VM depth cannot enter the bounded witness");

  snapshot = Menu(CaptureMenu::MainMenu);
  snapshot.disposition = Status::Partial;
  snapshot.mapping_status = Status::Unavailable;
  Check(EvaluateCaptureMenuSnapshot(CaptureMenu::MainMenu, snapshot, false).ready,
        "unrelated draw mapping is not a menu-readiness requirement");
#if !defined(THPS_TITLE_STATE_DIAGNOSTICS)
  Check(!CaptureMenuReady(CaptureMenu::MainMenu),
        "builds without the title-state bridge have a closed inline stub");
#endif
  return 0;
}
