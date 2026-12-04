#pragma once

#include <string>

#include "profile_paths.h"

namespace thps {

inline constexpr unsigned kDefaultProfileMigrationVersion = 2;

struct DefaultProfileMigrationSources {
  // Empty retains portable launcher's program-root/config source.
  std::filesystem::path launcher_root;
  // ReXGlue's legacy user root. Its safe top-level state is mapped directly
  // into the selected profile; cache/config/logs are deliberately excluded.
  std::filesystem::path user_data_root;
  // A portable install's own saves/ directory (beside the executable). Mapped
  // to <profile>/saves. Empty means not a source. The caller owns the
  // precedence rule against user_data_root/saves (both cannot be sources: they
  // would collide on the same destination).
  std::filesystem::path portable_saves_root;
  // Caller policy for an existing, unmarked destination that differs from the
  // sources. false (default): refuse and touch nothing. true: copy in every
  // source entry the destination lacks (existing files win, nothing is
  // overwritten or removed), then mark it adopted. The Deck wrapper's route
  // uses true: its earlier one-time copy of the pre-XDG userdata/ can leave a
  // partial profiles/default beside the real save in the legacy root.
  bool merge_into_existing = false;
};

struct ProfileMigrationResult {
  bool ok = false;
  bool adopted = false;
  std::string error;
};

// Adopts the portable default profile into an explicitly selected
// <profiles-root>/default directory. Named profiles and the legacy portable
// layout are deliberately no-ops. The source is copied, never moved.
ProfileMigrationResult AdoptPortableDefaultProfile(
    const ResolvedProfilePaths& paths,
    const DefaultProfileMigrationSources& sources = {});

}  // namespace thps
