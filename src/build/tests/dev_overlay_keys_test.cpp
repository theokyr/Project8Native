// dev_overlay_keys.h against the SDK's real settings registry and key parser: on the player path every SDK
// overlay bind resolves to no key, both when the game sets it before the bind table registers (the window
// opens later) and after; --thps_dev_surfaces gives the SDK's keys back; a higher layer still wins; the value
// survives the bind table re-registering (a window closed and opened again).

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <rex/input_keys.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

#include "../src/dev_overlay_keys.h"

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
  }
}

// The SDK's bind table owner (src/ui/overlay/bind_table.h, BindOwner): scope ui.bind, one string setting per
// overlay with the SDK's default chord.
class BindOwnerMirror final : public rex::SettingOwner {
 public:
  BindOwnerMirror(std::string_view leaf, std::string_view sdk_key)
      : rex::SettingOwner("ui.bind"), chord(this, leaf, std::string(sdk_key), "mirror", rex::kKeyChord) {}
  rex::Setting<std::string> chord;
};

std::string_view Leaf(std::string_view setting) { return setting.substr(setting.rfind('.') + 1); }

bool TitleSet(std::string_view name, std::string_view chord) {
  return bool(REX_SETTINGS().SetText(rex::SettingLayer::kTitle, name, chord));
}

rex::VirtualKey BoundKey(const BindOwnerMirror& owner) {
  auto chord = rex::ParseKeyChord(owner.chord.Get());
  return chord ? chord->key : rex::VirtualKey::kF24;  // an unparsable chord is a failure below
}

std::vector<std::unique_ptr<BindOwnerMirror>> RegisterAll() {
  std::vector<std::unique_ptr<BindOwnerMirror>> owners;
  for (const auto& bind : thps::dev_overlay_keys::kSdkOverlayBinds) {
    owners.push_back(std::make_unique<BindOwnerMirror>(Leaf(bind.setting), bind.sdk_key));
    Check(bool(REX_SETTINGS().Register(*owners.back())), std::string(bind.setting) + " registers");
  }
  return owners;
}

void UnregisterAll(std::vector<std::unique_ptr<BindOwnerMirror>>& owners) {
  for (auto& owner : owners) REX_SETTINGS().Unregister(*owner);
  owners.clear();
}

}  // namespace

int main() {
  using thps::dev_overlay_keys::Apply;
  using thps::dev_overlay_keys::kSdkOverlayBinds;

  // The SDK's own defaults parse to the keys ui_system.cpp binds.
  const rex::VirtualKey sdk_keys[] = {rex::VirtualKey::kF3, rex::VirtualKey::kOem3, rex::VirtualKey::kF4,
                                      rex::VirtualKey::kF7};
  for (size_t i = 0; i < kSdkOverlayBinds.size(); ++i) {
    auto chord = rex::ParseKeyChord(kSdkOverlayBinds[i].sdk_key);
    Check(chord && chord->key == sdk_keys[i], std::string(kSdkOverlayBinds[i].sdk_key) + " parses to the SDK key");
  }
  // An empty chord is "no key": the bind table's Process never matches kNone.
  {
    auto none = rex::ParseKeyChord("");
    Check(none && none->key == rex::VirtualKey::kNone, "an empty chord parses to no key");
  }

  // 1. Player path, game sets the binds before the window registers them (OnConfigure order).
  Check(Apply(false, TitleSet) == 4, "player path sets four binds");
  auto owners = RegisterAll();
  for (const auto& owner : owners)
    Check(BoundKey(*owner) == rex::VirtualKey::kNone, owner->chord.GetName() + " has no key on the player path");

  // 2. The window closes and opens again: the bind table unregisters and registers; still no key.
  UnregisterAll(owners);
  owners = RegisterAll();
  for (const auto& owner : owners)
    Check(BoundKey(*owner) == rex::VirtualKey::kNone, owner->chord.GetName() + " has no key after re-registering");

  // 3. Dev opt-in (OnInit with --thps_dev_surfaces=true), binds already registered: the SDK's keys come back.
  Check(Apply(true, TitleSet) == 4, "dev path sets four binds");
  for (size_t i = 0; i < owners.size(); ++i)
    Check(BoundKey(*owners[i]) == sdk_keys[i], owners[i]->chord.GetName() + " has the SDK key with dev surfaces");

  // 4. Back to the player path while registered, then one key opted in by hand at the command-line layer.
  Check(Apply(false, TitleSet) == 4, "player path again");
  Check(bool(REX_SETTINGS().SetText(rex::SettingLayer::kCommandLine, "ui.bind.console", "Backtick")),
        "command line sets ui.bind.console");
  Check(Apply(false, TitleSet) == 4, "the title layer does not fail under a higher layer");
  for (size_t i = 0; i < owners.size(); ++i) {
    const bool console = owners[i]->chord.GetName() == "ui.bind.console";
    Check(BoundKey(*owners[i]) == (console ? rex::VirtualKey::kOem3 : rex::VirtualKey::kNone),
          owners[i]->chord.GetName() + (console ? " keeps the command-line key" : " stays unbound"));
  }
  UnregisterAll(owners);

  if (failures) {
    std::fprintf(stderr, "dev_overlay_keys_test: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("dev_overlay_keys_test: ok\n");
  return 0;
}
