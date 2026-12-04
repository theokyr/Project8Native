#include "environment.h"

#include <cctype>
#include <cstdlib>

namespace thps {
namespace {

bool Set(const EnvLookup& env, const char* name) {
  const char* value = env ? env(name) : nullptr;
  return value && value[0] != '\0';
}

bool ContainsGamescope(std::string_view text) {
  constexpr std::string_view needle = "gamescope";
  if (text.size() < needle.size()) return false;
  for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
    bool match = true;
    for (std::size_t j = 0; j < needle.size(); ++j) {
      if (std::tolower(static_cast<unsigned char>(text[i + j])) != needle[j]) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

}  // namespace

bool InGamescope(const EnvLookup& env) {
  if (Set(env, "GAMESCOPE_WAYLAND_DISPLAY")) return true;
  const char* desktop = env ? env("XDG_CURRENT_DESKTOP") : nullptr;
  return desktop && ContainsGamescope(desktop);
}

bool HasDisplaySession(const EnvLookup& env) {
#if defined(__linux__)
  return Set(env, "DISPLAY") || Set(env, "WAYLAND_DISPLAY");
#else
  (void)env;
  return true;
#endif
}

bool CanOpenFolder(const EnvLookup& env) {
  return !InGamescope(env) && HasDisplaySession(env);
}

EnvLookup ProcessEnvironment() {
  return [](const char* name) { return std::getenv(name); };
}

}  // namespace thps
