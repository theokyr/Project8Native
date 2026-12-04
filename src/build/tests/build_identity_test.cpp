#include "build_identity.h"

#include <string_view>

int main() {
    const auto& identity = thps_p8::build_identity();

    if (identity.qualification != "unqualified" ||
        identity.sdk == "unknown" || identity.platform.empty() ||
        identity.architecture.empty() || identity.compiler.empty() ||
        identity.configuration.empty() || identity.feature_schema != "1") {
        return 1;
    }

    // Identity strings are package/report data. They must not disclose a
    // builder's source layout or Git branch even in a dirty local build.
    for (const std::string_view field : {
             identity.qualification, identity.sdk, identity.platform,
             identity.architecture, identity.compiler,
             identity.configuration, identity.feature_schema,
             identity.source_date_epoch}) {
        if (field.find("/home/") != std::string_view::npos ||
            field.find("\\Users\\") != std::string_view::npos ||
            field.find("refs/heads/") != std::string_view::npos) {
            return 2;
        }
    }

    const thps_p8::BuildIdentity unqualified{
        .qualification = "unqualified",
        .sdk = "rexglue-1.2.3",
        .platform = "TestOS",
        .architecture = "test64",
        .compiler = "TestCC-4.5",
        .configuration = "Release",
        .feature_schema = "7",
        .source_date_epoch = "",
    };
    if (thps_p8::build_identity_summary(unqualified) !=
        "build-identity: "
        "qualification=unqualified "
        "sdk=rexglue-1.2.3 target=TestOS/test64 compiler=TestCC-4.5 "
        "config=Release feature_schema=7") {
        return 3;
    }

    auto reproducible = unqualified;
    reproducible.source_date_epoch = "1700000000";
    if (thps_p8::build_identity_summary(reproducible) !=
        "build-identity: "
        "qualification=unqualified "
        "sdk=rexglue-1.2.3 target=TestOS/test64 compiler=TestCC-4.5 "
        "config=Release feature_schema=7 source_date_epoch=1700000000") {
        return 4;
    }
}
