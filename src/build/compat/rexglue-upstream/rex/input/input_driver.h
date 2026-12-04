// Fork header name on the upstream SDK: the fork's InputDriver interface, kept for the game's scripted-input driver.
// upstream_input_drivers.cpp adapts one to rex::hid::IInputDriver and registers it as the input driver "thp8_script".
#pragma once
#include <cstdint>
#include <vector>

#include <rex/input/input.h>

namespace rex::ui {
class Window;
}  // namespace rex::ui

namespace rex::input {

class InputDriver {
 public:
  InputDriver(void* /*window*/, std::uint32_t /*user_index*/) {}
  virtual ~InputDriver() = default;
  virtual rex::X_STATUS Setup() = 0;
  virtual void EnumerateDevices(std::vector<DeviceInfo>& out) = 0;
  virtual rex::X_RESULT GetDeviceCapabilities(DeviceId id, std::uint32_t flags, X_INPUT_CAPABILITIES* out_caps) = 0;
  virtual rex::X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) = 0;
  virtual rex::X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) = 0;
  virtual rex::X_RESULT GetDeviceKeystroke(DeviceId id, std::uint32_t flags, X_INPUT_KEYSTROKE* out) = 0;
  virtual void OnWindowAvailable(rex::ui::Window*) {}
};

}  // namespace rex::input
