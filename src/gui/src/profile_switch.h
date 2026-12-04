#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "profile_cli.h"

namespace thps {

struct ProfileSwitchAuthority {
  std::filesystem::path gui_executable;
  ProfileCliResult original;
  std::string developer_locale = "en";
};

struct ProfileSwitchArgvResult {
  std::vector<std::string> argv;
  std::string error;
  bool ok() const { return error.empty(); }
};

// Pure UI intent gate. At most one selection/create confirmation may be live;
// Confirm is consumable once and Cancel returns to the idle state.
class ProfileSwitchIntent final {
 public:
  bool BeginSelect(std::string name, std::string_view active_profile);
  bool BeginCreate();
  bool Confirm();
  void Cancel();
  bool pending() const { return kind_ != Kind::None; }
  bool creating() const { return kind_ == Kind::Create; }
  bool busy() const { return busy_; }
  const std::string& selected_name() const { return selected_name_; }

 private:
  enum class Kind { None, Select, Create };
  Kind kind_ = Kind::None;
  std::string selected_name_;
  bool busy_ = false;
};

bool CanSwitchProfiles(const ProfileSwitchAuthority& authority);

ProfileSwitchArgvResult BuildProfileSwitchArgv(
    const ProfileSwitchAuthority& authority, std::string_view active_profile,
    std::string_view selected_profile);

}  // namespace thps
