// The game's input driver on the upstream rexglue SDK (THPS_P8_SDK_UPSTREAM only; merge doc 7.6.2).
//
// The fork took a whole input system from RuntimeConfig::input_factory, so the app appended its drivers (the scripted
// pad of rexglue_script_input.h, the dev console's poll observer) to the default list. Upstream picks input drivers
// by name from the hid.drivers setting, out of the IDriverModule registrations of the connected modules. So the game
// registers one in-process module (OnRegisterModules) serving the input driver "thp8_script", and the app puts it
// first in hid.drivers (OnConfigure, title layer): "thp8_script,sdl3".
//
// The driver is inert - no device, no cost - unless --input_json / --input_json_file names a script or the app set a
// poll observer (dev_console). Then, as on the fork:
//   - the scripted pad is merged with the physical pads into user 0 (hid.shared_pads, set at the title layer when the
//     driver starts; the fork's InputSystem merged every driver into slot 0);
//   - --input_script_exclusive keeps the physical pads off user 0 instead (the scripted device is enumerated first and
//     takes ordinal 0; the fork excluded them from the system altogether);
//   - the poll observer runs on the guest's input-polling thread on every user-0 poll, and contributes no state.
// Not carried over: a script's explicit keystroke entries (an upstream driver has no keystroke call; the input system
// makes keystrokes from pad edges, which covers the sequence mode's presses) and --input_record_file (the record tap
// nested the fork's whole input system; rexglue_input_record.h says so at startup).
#pragma once

#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <rex/app/app.h>
#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/pad.h>
#include <rex/module.h>
#include <rex/result.h>
#include <rex/settings_registry.h>

#include "rexglue_script_input.h"

// Header only, included by thps_p8_app.h alone: rexglue_script_input.h defines its flags and must stay in one TU.
namespace thps::upstream_input {

inline constexpr std::string_view kScriptDriverName = "thp8_script";

namespace detail {

inline std::function<rexglue_script_input::PollObserver()>& PollObserverSource() {
  static std::function<rexglue_script_input::PollObserver()> source;
  return source;
}

inline rex::hid::PadState ToPadState(const rex::input::X_INPUT_STATE& in) {
  rex::hid::PadState out;
  out.buttons = in.gamepad.buttons.get();
  out.left_trigger = in.gamepad.left_trigger;
  out.right_trigger = in.gamepad.right_trigger;
  out.thumb_lx = in.gamepad.thumb_lx.get();
  out.thumb_ly = in.gamepad.thumb_ly.get();
  out.thumb_rx = in.gamepad.thumb_rx.get();
  out.thumb_ry = in.gamepad.thumb_ry.get();
  return out;
}

// One upstream driver over the game's fork-shaped drivers: the scripted pad (device 1) and the poll observer
// (device 2). Each device answers through the fork driver that owns it.
class ScriptDriver final : public rex::hid::IInputDriver {
 public:
  std::string_view GetName() const override { return kScriptDriverName; }

  rex::Result<void> Initialize(rex::IDriverContext& context) override {
    // The command line has applied by now (drivers start after it), so the flags are final.
    (void)rexglue_script_input::Origin();
    const std::string script = rexglue_script_input::LoadScriptText();
    const bool exclusive = REXCVAR_GET(input_script_exclusive);
    if (exclusive && script.empty()) {
      // The fork threw from the input factory; fail the run the same way rather than play an empty pad.
      REXLOG_ERROR("script-input: exclusive mode requires a readable nonempty script");
      rex::app::RequestShutdown(1);
      return rex::Ok();
    }
    try {
      script_ = rexglue_script_input::LoadScriptDriver(script, exclusive);
    } catch (const std::exception& error) {
      REXLOG_ERROR("{}", error.what());
      rex::app::RequestShutdown(1);
      return rex::Ok();
    }
    if (auto& source = PollObserverSource()) observer_ = rexglue_script_input::MakePollObserverDriver(source());
    if (script_ || observer_) {
      // The fork merged every driver into slot 0; exclusive kept only the script there.
      auto& settings = context.GetSettingsRegistry();
      if (auto set = settings.SetText(rex::SettingLayer::kTitle, "hid.shared_pads", exclusive ? "false" : "true");
          !set) {
        REXLOG_WARN("script-input: hid.shared_pads not set: {}", set.error().GetDescription());
      }
      if (exclusive) REXLOG_INFO("script-input: exclusive fixture input; physical pads are kept off user 0");
    }
    return rex::Ok();
  }

  void Shutdown() override {
    script_.reset();
    observer_.reset();
  }

  rex::u64 GetDeviceRevision() const override { return 1; }

  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    if (script_) {
      rex::hid::PadDevice device;
      device.id = kScriptDevice;
      device.name = "THP8 scripted input";
      device.info.type = rex::hid::PadType::kX360;
      out.push_back(std::move(device));
    }
    if (observer_) {
      rex::hid::PadDevice device;
      device.id = kObserverDevice;
      device.name = "THP8 guest-thread observer";
      out.push_back(std::move(device));
    }
  }

  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override {
    rex::input::InputDriver* driver = Owner(id);
    if (driver == nullptr) return NotConnected<rex::hid::PadState>();
    rex::input::X_INPUT_STATE state{};
    if (driver->GetDeviceState(ForkId(id), &state) != X_ERROR_SUCCESS) return NotConnected<rex::hid::PadState>();
    return ToPadState(state);
  }

  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override {
    rex::input::InputDriver* driver = Owner(id);
    if (driver == nullptr) return NotConnected<rex::hid::PadCapabilities>();
    rex::input::X_INPUT_CAPABILITIES caps{};
    if (driver->GetDeviceCapabilities(ForkId(id), 0, &caps) != X_ERROR_SUCCESS)
      return NotConnected<rex::hid::PadCapabilities>();
    rex::hid::PadCapabilities out;
    out.subtype = caps.sub_type;
    out.flags = caps.flags.get();
    out.supported.buttons = caps.gamepad.buttons.get();
    out.supported.left_trigger = caps.gamepad.left_trigger;
    out.supported.right_trigger = caps.gamepad.right_trigger;
    out.supported.thumb_lx = caps.gamepad.thumb_lx.get();
    out.supported.thumb_ly = caps.gamepad.thumb_ly.get();
    out.supported.thumb_rx = caps.gamepad.thumb_rx.get();
    out.supported.thumb_ry = caps.gamepad.thumb_ry.get();
    return out;
  }

  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID id, const rex::hid::PadVibration&) override {
    return Owner(id) != nullptr ? rex::Ok() : NotConnected<void>();
  }

 private:
  static constexpr rex::hid::PadDeviceID kScriptDevice{1};
  static constexpr rex::hid::PadDeviceID kObserverDevice{2};
  // The ids the fork drivers answer to (their own constants): the first device each enumerates.
  rex::input::DeviceId ForkId(rex::hid::PadDeviceID id) {
    std::vector<rex::input::DeviceInfo> devices;
    if (auto* driver = Owner(id)) {
      if (id == kScriptDevice && script_id_) return *script_id_;
      if (id == kObserverDevice && observer_id_) return *observer_id_;
      driver->EnumerateDevices(devices);
      const rex::input::DeviceId found = devices.empty() ? rex::input::DeviceId{} : devices.front().id;
      (id == kScriptDevice ? script_id_ : observer_id_) = found;
      return found;
    }
    return rex::input::DeviceId{};
  }
  rex::input::InputDriver* Owner(rex::hid::PadDeviceID id) const {
    if (id == kScriptDevice) return script_.get();
    if (id == kObserverDevice) return observer_.get();
    return nullptr;
  }
  template <typename T>
  static rex::Result<T> NotConnected() {
    return rex::Err<T>(rex::ErrorCategory::kNotFound, "device not connected");
  }

  std::unique_ptr<rex::input::InputDriver> script_;
  std::unique_ptr<rex::input::InputDriver> observer_;
  std::optional<rex::input::DeviceId> script_id_;
  std::optional<rex::input::DeviceId> observer_id_;
};

inline std::unique_ptr<rex::IDriver> CreateScriptDriver() { return std::make_unique<ScriptDriver>(); }

inline constexpr rex::DriverRegistration kRegistrations[] = {
    {rex::DriverType::kInput, kScriptDriverName, rex::GraphicsFamily::kNone, &CreateScriptDriver},
};

class InputModule final : public rex::IModule, public rex::IDriverModule {
 public:
  REX_MODULE_SERVES(rex::IDriverModule)
  std::string_view GetName() const override { return "thps_p8_input"; }
  rex::Result<void> Connect(rex::IInterfaceFactory&) override { return rex::Ok(); }
  void Disconnect() override {}
  rex::Result<void> Init() override { return rex::Ok(); }
  void Shutdown() override {}
  rex::IInterface* QueryInterface(std::string_view name, rex::u32 version) override {
    return rex::FindModuleInterface<rex::IDriverModule>(*this, name, version);
  }
  std::span<const rex::DriverRegistration> GetDrivers() const override { return kRegistrations; }
};

}  // namespace detail

// The module the app adds in OnRegisterModules. A process singleton.
inline rex::IModule& Module() {
  static detail::InputModule module;
  return module;
}

// Where the driver asks, when it starts (after the command line applies), for the dev console's guest-thread pump
// (thps_p8_app.h; empty when --dev_console is off). Set in OnConfigure, before the input module starts its drivers.
inline void SetPollObserverSource(std::function<rexglue_script_input::PollObserver()> source) {
  detail::PollObserverSource() = std::move(source);
}

}  // namespace thps::upstream_input
