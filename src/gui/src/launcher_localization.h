#pragma once

#include <string>
#include <string_view>
#include <functional>
#include <span>
#include <vector>

#include "localization_catalog.h"
#include "program_version.h"

namespace thps {

CatalogEntries LauncherEnglishCatalog();
std::string LocalizeProgramVersion(const LocalizationCatalog& catalog,
                                   ProgramVersionStatus status,
                                   std::string_view version_id,
                                   std::string_view product_version = {});
bool IsDeveloperLauncherLocale(std::string_view locale);

struct LauncherLocaleCliResult {
  bool ok = false;
  std::string locale = "en";
  std::vector<std::string_view> remaining_arguments;
  std::string error;
};

// Consumes only a pre-`--` developer UI locale. Everything else retains its
// exact view and order for the profile parser and eventual child passthrough.
LauncherLocaleCliResult ParseLauncherLocaleCli(
    const std::vector<std::string_view>& arguments);

}  // namespace thps
