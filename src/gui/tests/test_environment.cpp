// Pure tables for the M6 helpers: environment gating of "open folder", the
// toast's lifetime, the scroll meter, and the fingerprint the scripted driver
// uses to compare saved and previewed support report bytes.

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "../src/environment.h"
#include "../src/screen_helpers.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

thps::EnvLookup Env(std::map<std::string, std::string> vars) {
  return [vars = std::move(vars)](const char* name) -> const char* {
    const auto it = vars.find(name);
    return it == vars.end() ? nullptr : it->second.c_str();
  };
}

void Gamescope() {
  Check(!thps::InGamescope(Env({})), "an empty environment is not gamescope");
  Check(thps::InGamescope(Env({{"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"}})),
        "Steam Game Mode exports GAMESCOPE_WAYLAND_DISPLAY");
  Check(!thps::InGamescope(Env({{"GAMESCOPE_WAYLAND_DISPLAY", ""}})),
        "an empty gamescope variable does not count");
  Check(thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "gamescope"}})),
        "XDG_CURRENT_DESKTOP is the fallback signal");
  Check(thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "KDE:Gamescope"}})),
        "the fallback is case-insensitive and substring-based");
  Check(!thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "KDE"}})),
        "Desktop Mode is not gamescope");
}

void OpenFolder() {
#if defined(__linux__)
  Check(!thps::HasDisplaySession(Env({})), "no DISPLAY and no WAYLAND_DISPLAY is headless");
  Check(thps::HasDisplaySession(Env({{"DISPLAY", ":0"}})), "X11 is a session");
  Check(thps::HasDisplaySession(Env({{"WAYLAND_DISPLAY", "wayland-0"}})), "Wayland is a session");
  Check(!thps::HasDisplaySession(Env({{"DISPLAY", ""}})), "an empty DISPLAY is not a session");
  Check(thps::CanOpenFolder(Env({{"DISPLAY", ":0"}})), "a desktop session can open a folder");
  Check(!thps::CanOpenFolder(Env({})), "a headless session cannot");
  Check(!thps::CanOpenFolder(Env({{"DISPLAY", ":0"}, {"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"}})),
        "gamescope cannot, even with a display");
  Check(!thps::CanOpenFolder(Env({{"WAYLAND_DISPLAY", "gamescope-0"},
                                  {"XDG_CURRENT_DESKTOP", "gamescope"}})),
        "gamescope by desktop name cannot");
#endif
  (void)thps::CanOpenFolder(nullptr);  // an empty lookup must not crash
}

void ToastLifetime() {
  thps::Toast toast;
  Check(!toast.VisibleAt(0) && toast.KeyAt(0).empty(), "nothing shows before a Show");
  toast.Show("launcher.toast.installed", 1000, 500);
  Check(toast.VisibleAt(1000) && toast.KeyAt(1499) == "launcher.toast.installed",
        "the message shows for its duration");
  Check(!toast.VisibleAt(1500), "and is gone at the deadline");
  toast.Show("a", 2000, 100);
  toast.Show("b", 2050, 100);
  Check(toast.KeyAt(2100) == "b" && !toast.VisibleAt(2150), "a newer message replaces the old");
  toast.Show("c", 0, -5);
  Check(!toast.VisibleAt(0), "a negative duration never shows");
  toast.Show("d", 10, 1000);
  toast.Clear();
  Check(!toast.VisibleAt(11), "Clear hides it at once");
}

void ScrollMeter() {
  Check(thps::ScrollPercent(0, 100, 100) == 0, "text that fits reads 0");
  Check(thps::ScrollPercent(0, 400, 100) == 0, "the top reads 0");
  Check(thps::ScrollPercent(150, 400, 100) == 50, "halfway reads 50");
  Check(thps::ScrollPercent(300, 400, 100) == 100, "the end reads 100");
  Check(thps::ScrollPercent(999, 400, 100) == 100 && thps::ScrollPercent(-5, 400, 100) == 0,
        "out-of-range offsets clamp");
}

void Fingerprint() {
  Check(thps::Fnv1a64("") == 14695981039346656037ull, "FNV-1a of nothing is the offset basis");
  Check(thps::Fnv1a64("a") == 0xaf63dc4c8601ec8cull, "FNV-1a of 'a' matches the reference value");
  Check(thps::Fnv1a64("{\n}\n") != thps::Fnv1a64("{\n}"), "a trailing newline changes the hash");
}

}  // namespace

int main() {
  Gamescope();
  OpenFolder();
  ToastLifetime();
  ScrollMeter();
  Fingerprint();
  return failures == 0 ? 0 : 1;
}
