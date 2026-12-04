#pragma once

#include <string>
#include <string_view>

namespace thps_p8 {

// Stable, privacy-safe metadata shared by diagnostics, support bundles, and
// future package manifests. Keep additions explicit so schema consumers can
// reject identities they do not understand.
struct BuildIdentity {
    std::string_view qualification;
    std::string_view sdk;
    std::string_view platform;
    std::string_view architecture;
    std::string_view compiler;
    std::string_view configuration;
    std::string_view feature_schema;
    std::string_view source_date_epoch;
};

[[nodiscard]] const BuildIdentity& build_identity() noexcept;
[[nodiscard]] std::string build_identity_summary(const BuildIdentity& identity);
[[nodiscard]] std::string build_identity_summary();

} // namespace thps_p8
