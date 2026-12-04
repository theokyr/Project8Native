#include "../src/localization_catalog.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

std::size_t Utf8Length(std::string_view text) {
  std::size_t result = 0;
  for (const unsigned char c : text) {
    if ((c & 0xc0) != 0x80) ++result;
  }
  return result;
}

}  // namespace

int main() {
  using namespace thps;

  const auto good = FormatNamed("Hello, {player}. {{safe}}", {{"player", "Alex"}});
  Check(good.formatted && good.text == "Hello, Alex. {safe}",
        "named fields and escaped braces format without printf semantics");
  Check(!FormatNamed("Hello, {player}", {}).formatted,
        "missing arguments fail without consuming unsafe values");
  Check(FormatNamed("Hello, {player}", {}).text == "Hello, {player}",
        "format failure preserves the untranslated pattern");
  Check(!FormatNamed("bad {field", {{"field", "x"}}).formatted,
        "malformed fields preserve the pattern");
  Check(!FormatNamed("bad {field!}", {{"field!", "x"}}).formatted,
        "field names use a deliberately small grammar");

  LocalizationCatalog catalog({
      {"menu.play", "Play"},
      {"welcome", "Welcome, {player}!"},
      {"wide", "Configure controller bindings"},
  });
  Check(catalog.Translate("menu.play") == "Play", "embedded English resolves");
  Check(catalog.Translate("missing.key") == "#missing.key",
        "development missing keys are visible");
  Check(catalog.Format("welcome", {{"player", "Alex"}}) == "Welcome, Alex!",
        "catalog formatting uses named arguments");
  Check(catalog.Format("welcome", {}) == "Welcome, {player}!",
        "catalog format failures degrade to the untranslated pattern");

  std::vector<LocalizationCatalog::Revision> changes;
  const auto subscription = catalog.Subscribe(
      [&](LocalizationCatalog::Revision revision) { changes.push_back(revision); });
  const auto initial_revision = catalog.revision();
  catalog.SetLocale("zz-test");
  Check(catalog.revision() == initial_revision + 1 && changes.back() == catalog.revision(),
        "locale changes revise and notify open surfaces");
  Check(catalog.Translate("menu.play") == "Play", "unknown locale falls back to English");

  catalog.ReplaceLayer("zz-test", CatalogLayer::DeliveredContent,
                       {{"menu.play", "Localized Play"}});
  Check(catalog.Translate("menu.play") == "Localized Play",
        "delivered locale data overrides fallback");
  catalog.ReplaceLayer("zz-test", CatalogLayer::DeveloperOverride,
                       {{"menu.play", "DEV PLAY"}});
  Check(catalog.Translate("menu.play") == "DEV PLAY",
        "developer data has explicit highest precedence");
  catalog.ClearLayer("zz-test", CatalogLayer::DeveloperOverride);
  Check(catalog.Translate("menu.play") == "Localized Play",
        "clearing an override reveals content");
  const auto after_clear = catalog.revision();
  catalog.ClearLayer("zz-test", CatalogLayer::DeveloperOverride);
  Check(catalog.revision() == after_clear, "no-op catalog changes do not invalidate surfaces");
  catalog.Unsubscribe(subscription);
  const auto notification_count = changes.size();
  catalog.SetLocale("en");
  Check(changes.size() == notification_count, "unsubscribed surfaces are not called");

  catalog.SetMissingKeyMode(MissingKeyMode::Empty);
  Check(catalog.Translate("missing.key").empty(), "release missing-key mode can be quiet");
  catalog.SetMissingKeyMode(MissingKeyMode::Visible);

  catalog.SetLocale("qps-ploc");
  const auto pseudo = catalog.Translate("wide");
  const auto source_length = Utf8Length("Configure controller bindings");
  const auto pseudo_length = Utf8Length(pseudo);
  Check(pseudo.find("Configure controller bindings") == std::string::npos,
        "expansion pseudo-locale exercises non-ASCII text");
  Check(pseudo_length >= source_length * 130 / 100,
        "expansion pseudo-locale grows strings by at least thirty percent");
  Check(pseudo_length <= source_length * 140 / 100,
        "expansion pseudo-locale stays within the forty-percent layout fixture");
  Check(catalog.Translate("welcome").find("{player}") != std::string::npos,
        "pseudo-localization preserves named format fields");
  catalog.SetLocale("qps-plocm");
  Check(catalog.Translate("menu.play").find("\342\200\256") != std::string::npos,
        "mirrored pseudo-locale supplies a directional layout fixture");

  catalog.ReplaceLayer("en", CatalogLayer::DeveloperOverride,
                       {{"unicode", "Skate Ω"}});
  const auto census = catalog.Census("en");
  Check(census.keys.front() == "menu.play" && census.keys.back() == "wide",
        "key census is sorted independently of insertion order");
  Check(!census.codepoints.empty() &&
            std::is_sorted(census.codepoints.begin(), census.codepoints.end()),
        "glyph census is sorted and deterministic");
  Check(std::find(census.codepoints.begin(), census.codepoints.end(), 0x03a9) !=
            census.codepoints.end(),
        "glyph census decodes non-ASCII codepoints");
  const auto first_tsv = catalog.RenderCensusTsv("en");
  const auto second_tsv = catalog.RenderCensusTsv("en");
  Check(first_tsv == second_tsv && first_tsv.starts_with("kind\tvalue\n"),
        "census serialization is stable and machine-readable");

  return 0;
}
