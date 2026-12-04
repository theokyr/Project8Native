#pragma once

#include "retail_ui_probe.h"

namespace thps8::retail_ui {

enum class CaptureMenu { Intro, MainMenu, SelectSkater, FreeSkateReady, IntroMovie };

enum class CaptureMenuReason : std::uint32_t {
  NoGuestOwner, Lookup, Element, Identity, Hierarchy, Suppressed, Ancestry,
  AncestorMissing, Focus, ReadyLatch, OwnerChanged, Ready,
  IntroMovieStage, IntroMovieLifetime,
};

struct CaptureMenuRoute {
  const char *name = "unknown";
  std::uint32_t target = 0;
  std::uint32_t ancestor = 0;
};

[[nodiscard]] constexpr CaptureMenuRoute CaptureMenuRouteFor(
    CaptureMenu menu) noexcept {
  switch (menu) {
  case CaptureMenu::Intro: return {"intro", 0xDA9DFEC0u, 0};
  case CaptureMenu::MainMenu:
    return {"mainmenu", 0xEF88DDDAu, 0x105A3241u};
  case CaptureMenu::SelectSkater:
    return {"selectskater", 0x8EAD95E5u, 0x9F8159DFu};
  case CaptureMenu::FreeSkateReady:
    return {"freeskate-ready", 0x6249F70Eu, 0x9F6A7ECCu};
  case CaptureMenu::IntroMovie:
    return {"intro-movie", 0xDA9DFEC0u, 0};
  }
  return {};
}

inline constexpr std::uint32_t kCaptureFreeSkateReadyCreate = 0xC13C34E2u;
inline constexpr std::uint32_t kCaptureIntroMovieCreate = 0x6F90EE60u;
[[nodiscard]] constexpr bool CaptureMenuLifecycleRevokesReady(
    std::uint32_t script) noexcept {
  return script == kCaptureFreeSkateReadyCreate || script == 0xE982CF82u ||
         script == 0xFEB64820u || script == 0x1F196273u;
}

[[nodiscard]] constexpr bool CaptureMenuLifecycleRevokesIntroMovie(
    std::uint32_t script) noexcept {
  return script == kCaptureIntroMovieCreate || script == 0xE41BF591u ||
         script == 0xFEB64820u || script == 0x1F196273u;
}

struct CaptureMenuVmReturnState {
  bool valid = false;
  std::uint32_t script = 0;
  std::uint32_t depth = 0;
  std::uint32_t pc = 0;
  std::uint32_t parent_script = 0;
  std::uint32_t parent_pc = 0;
};
inline constexpr std::uint32_t kCaptureMenuVmDepthLimit = 64u;

// Source-bound ENDSCRIPT seam: nested returns restore one saved frame;
// top-level completion clears the PC without changing the script checksum.
[[nodiscard]] constexpr bool CaptureMenuVmCompleted(
    std::uint32_t link_register, const CaptureMenuVmReturnState &before,
    const CaptureMenuVmReturnState &after) noexcept {
  if (link_register != 0x8220FB34u || !before.valid || !after.valid ||
      before.pc == 0 || before.depth > kCaptureMenuVmDepthLimit ||
      after.depth > kCaptureMenuVmDepthLimit ||
      (before.script != kCaptureFreeSkateReadyCreate &&
       before.script != kCaptureIntroMovieCreate)) {
    return false;
  }
  if (before.script == kCaptureIntroMovieCreate &&
      (before.depth == 0 || before.parent_script != 0xE41BF591u)) {
    return false;
  }
  if (before.depth == 0) {
    return after.depth == 0 && after.script == before.script && after.pc == 0;
  }
  return before.parent_pc != 0 && after.depth == before.depth - 1 &&
         after.script == before.parent_script && after.pc == before.parent_pc;
}

struct CaptureMenuEvidence {
  bool ready = false;
  bool active_focus = false;
  bool intro_movie_identity = false;
  CaptureMenuReason reason = CaptureMenuReason::Lookup;
};

// Pure reduction of one bounded reader result. A stale READY completion cannot
// admit a missing, suppressed, unfocused, or differently parented current menu.
[[nodiscard]] inline CaptureMenuEvidence EvaluateCaptureMenuSnapshot(
    CaptureMenu menu, const Snapshot &snapshot, bool ready_latch,
    std::uint32_t intro_movie_anchor = 0) noexcept {
  const auto route = CaptureMenuRouteFor(menu);
  CaptureMenuEvidence result;
  if (route.target == 0 || snapshot.focus_count > snapshot.focus.size() ||
      snapshot.ancestor_count > snapshot.ancestry.size()) {
    return result;
  }
  // This matches retail sub_823908A0: exact ID and node+21 equal to zero.
  for (std::size_t i = 0; i < snapshot.focus_count; ++i) {
    const auto &focus = snapshot.focus[i];
    result.active_focus |= focus.id == route.target && focus.exclusion == 0 &&
        focus.slot < snapshot.focus_status.size() &&
        snapshot.focus_status[focus.slot] == Status::Complete;
  }
  if (snapshot.lookup_status != Status::Complete)
    return result;
  if (snapshot.element.status != Status::Complete) {
    result.reason = CaptureMenuReason::Element;
    return result;
  }
  if (snapshot.element.id != route.target) {
    result.reason = CaptureMenuReason::Identity;
    return result;
  }
  result.intro_movie_identity = intro_movie_anchor != 0 &&
                               snapshot.element.address == intro_movie_anchor;
  if (menu == CaptureMenu::IntroMovie) {
    if (intro_movie_anchor == 0) {
      result.reason = CaptureMenuReason::IntroMovieStage;
      return result;
    }
    if (!result.intro_movie_identity) {
      result.reason = CaptureMenuReason::IntroMovieLifetime;
      return result;
    }
  }
  if (snapshot.element.suppression_status != Status::Complete) {
    result.reason = CaptureMenuReason::Hierarchy;
    return result;
  }
  if (snapshot.element.inherited_suppressed) {
    result.reason = CaptureMenuReason::Suppressed;
    return result;
  }
  if (route.ancestor != 0) {
    if (snapshot.ancestry_status != Status::Complete) {
      result.reason = CaptureMenuReason::Ancestry;
      return result;
    }
    bool found = false;
    for (std::size_t i = 0; i < snapshot.ancestor_count; ++i) {
      found |= snapshot.ancestry[i].hierarchy_status == Status::Complete &&
               snapshot.ancestry[i].id == route.ancestor;
    }
    if (!found) {
      result.reason = CaptureMenuReason::AncestorMissing;
      return result;
    }
  }
  if (!result.active_focus) {
    result.reason = CaptureMenuReason::Focus;
    return result;
  }
  if (menu == CaptureMenu::FreeSkateReady && !ready_latch) {
    result.reason = CaptureMenuReason::ReadyLatch;
    return result;
  }
  result.ready = true;
  result.reason = CaptureMenuReason::Ready;
  return result;
}

// Diagnostic capture harness only. Call from a pumped guest-thread job; this
// takes a fresh bounded read of the retail menu and focus registries. No guest
// pointers escape and no guest calls or mutations are made. Player builds
// always return false.
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
[[nodiscard]] bool CaptureMenuReady(CaptureMenu menu) noexcept;
#else
[[nodiscard]] inline bool CaptureMenuReady(CaptureMenu) noexcept { return false; }
#endif

}  // namespace thps8::retail_ui
