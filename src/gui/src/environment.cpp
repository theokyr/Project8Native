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

bool InDesktopWrapper(const EnvLookup& env) {
  const char* value = env ? env("THPS_P8_DESKTOP_SESSION") : nullptr;
  return value && std::string_view(value) == "1";
}

bool CanOpenFolder(const EnvLookup& env) {
  if (!HasDisplaySession(env)) return false;
  return !InGamescope(env) || InDesktopWrapper(env);
}

std::vector<std::string> OuterSessionEnvironment(const std::vector<std::string>& entries) {
  auto lookup = [&entries](const char* name) -> const char* {
    const std::string_view key(name);
    for (const std::string& entry : entries)
      if (entry.size() > key.size() && entry.compare(0, key.size(), key) == 0 &&
          entry[key.size()] == '=')
        return entry.c_str() + key.size() + 1;
    return nullptr;
  };
  if (!InDesktopWrapper(lookup)) return entries;
  static constexpr struct {
    const char* name;
    const char* saved;
  } kRestored[] = {{"DISPLAY", "THPS_P8_OUTER_DISPLAY"},
                   {"WAYLAND_DISPLAY", "THPS_P8_OUTER_WAYLAND_DISPLAY"},
                   {"XDG_CURRENT_DESKTOP", "THPS_P8_OUTER_XDG_CURRENT_DESKTOP"},
                   {"XDG_SESSION_TYPE", "THPS_P8_OUTER_XDG_SESSION_TYPE"}};
  auto named = [](const std::string& entry, std::string_view name) {
    return entry.size() > name.size() && entry.compare(0, name.size(), name) == 0 &&
           entry[name.size()] == '=';
  };
  std::vector<std::string> out;
  out.reserve(entries.size());
  for (const std::string& entry : entries) {
    bool drop = named(entry, "GAMESCOPE_WAYLAND_DISPLAY");
    for (const auto& r : kRestored) drop = drop || named(entry, r.name);
    if (!drop) out.push_back(entry);
  }
  for (const auto& r : kRestored) {
    const char* value = lookup(r.saved);
    if (value && *value) out.push_back(std::string(r.name) + "=" + value);
  }
  return out;
}

std::string FileUri(std::string_view absolute_path) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string uri = "file://";
  for (const char c : absolute_path) {
    const auto byte = static_cast<unsigned char>(c);
    if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        c == '-' || c == '.' || c == '_' || c == '~' || c == '/') {
      uri += c;
    } else {
      uri += '%';
      uri += kHex[byte >> 4];
      uri += kHex[byte & 0xF];
    }
  }
  return uri;
}

EnvLookup ProcessEnvironment() {
  return [](const char* name) { return std::getenv(name); };
}

}  // namespace thps
