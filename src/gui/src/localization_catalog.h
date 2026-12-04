#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// Catalog data is layered without granting any locale implicit title support.
// A locale becomes useful only when callers provide a catalog for it. The only
// built-in locale is English; qps-ploc and qps-plocm are development tools.
enum class CatalogLayer : std::uint8_t {
  Embedded = 0,
  DeliveredContent = 1,
  DeveloperOverride = 2,
};

enum class MissingKeyMode : std::uint8_t {
  Empty,
  Visible,
};

using CatalogEntries = std::map<std::string, std::string, std::less<>>;
using FormatArguments = std::map<std::string, std::string, std::less<>>;

struct NamedFormatResult {
  std::string text;
  bool formatted = false;
};

struct CatalogCensus {
  std::vector<std::string> keys;
  std::vector<std::uint32_t> codepoints;
};

// Replaces {named} fields only. {{ and }} produce literal braces. Invalid
// patterns and absent arguments return the original pattern unchanged, making
// format failures safe and visible without printf-style type hazards.
NamedFormatResult FormatNamed(std::string_view pattern,
                              const FormatArguments& arguments);

class LocalizationCatalog final {
 public:
  using Revision = std::uint64_t;
  using ListenerId = std::uint64_t;
  using ChangeListener = std::function<void(Revision)>;

  explicit LocalizationCatalog(CatalogEntries embedded_english,
                               MissingKeyMode missing_mode = MissingKeyMode::Visible);

  std::string locale() const;
  Revision revision() const;
  MissingKeyMode missing_key_mode() const;

  // Locale identifiers are data selectors, not a declaration that the title
  // supports that language. Unknown locales simply use the English fallback.
  void SetLocale(std::string locale);
  void SetMissingKeyMode(MissingKeyMode mode);
  void ReplaceLayer(std::string locale, CatalogLayer layer, CatalogEntries entries);
  void ClearLayer(std::string_view locale, CatalogLayer layer);

  std::string Translate(std::string_view key) const;
  std::string Format(std::string_view key, const FormatArguments& arguments) const;

  ListenerId Subscribe(ChangeListener listener);
  void Unsubscribe(ListenerId id);

  // Both hooks are sorted and independent of unordered-container iteration.
  CatalogCensus Census(std::string_view locale) const;
  std::string RenderCensusTsv(std::string_view locale) const;

  static bool IsPseudoLocale(std::string_view locale);

 private:
  using Layers = std::map<CatalogLayer, CatalogEntries>;

  std::string ResolveLocked(std::string_view locale, std::string_view key) const;
  std::set<std::string, std::less<>> KeysLocked() const;
  void ChangedLocked(std::vector<ChangeListener>* listeners);
  static void Notify(Revision revision, const std::vector<ChangeListener>& listeners);

  mutable std::mutex mutex_;
  std::map<std::string, Layers, std::less<>> catalogs_;
  std::string locale_ = "en";
  MissingKeyMode missing_mode_;
  Revision revision_ = 1;
  ListenerId next_listener_id_ = 1;
  std::map<ListenerId, ChangeListener> listeners_;
};

}  // namespace thps
