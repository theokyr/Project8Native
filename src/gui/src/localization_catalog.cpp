#include "localization_catalog.h"

#include <algorithm>
#include <array>
#include <iomanip>
#include <sstream>
#include <utility>

namespace thps {
namespace {

constexpr std::array<CatalogLayer, 3> kLookupOrder = {
    CatalogLayer::DeveloperOverride,
    CatalogLayer::DeliveredContent,
    CatalogLayer::Embedded,
};

bool ValidFieldName(std::string_view name) {
  if (name.empty()) return false;
  return std::all_of(name.begin(), name.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
  });
}

std::string PseudoLocalize(std::string_view input, bool mirrored) {
  static constexpr std::array<std::string_view, 26> kAccent = {
      "å", "ƀ", "ç", "đ", "ë", "ƒ", "ğ", "ĥ", "î",
      "ĵ", "ķ", "ĺ", "ṁ", "ñ", "ö", "þ", "ǫ", "ŕ",
      "š", "ŧ", "û", "ṽ", "ŵ", "ẋ", "ÿ", "ž",
  };
  // Spell directional controls as bytes so compilers can audit the source
  // without treating the source file itself as bidirectionally reordered.
  std::string result = mirrored ? "\342\200\256⟦" : "⟦";
  std::size_t visible = 0;
  bool in_field = false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (!in_field && c == '{') {
      if (i + 1 < input.size() && input[i + 1] == '{') {
        result += "{{";
        ++i;
        ++visible;
      } else {
        in_field = true;
        result.push_back('{');
      }
      continue;
    }
    if (in_field) {
      result.push_back(static_cast<char>(c));
      if (c == '}') in_field = false;
      continue;
    }
    if (c >= 'a' && c <= 'z') {
      result += kAccent[c - 'a'];
    } else if (c >= 'A' && c <= 'Z') {
      // Uppercase ASCII remains readable while still exercising expansion and
      // the non-ASCII lowercase path.
      result.push_back(static_cast<char>(c));
    } else {
      result.push_back(static_cast<char>(c));
    }
    if ((c & 0xc0) != 0x80) ++visible;
  }
  // Target 35% total expansion. Account for the visible wrapper so ordinary
  // UI strings land inside the 30-40% layout-stress band rather than adding
  // 35% padding on top of the wrapper.
  const std::size_t target_extra = (visible * 35 + 99) / 100;
  const std::size_t wrapper_width = mirrored ? 4 : 2;
  const std::size_t padding = target_extra > wrapper_width
                                  ? target_extra - wrapper_width
                                  : 0;
  result.append(padding, '~');
  result += mirrored ? "⟧\342\200\254" : "⟧";
  return result;
}

void AddUtf8Codepoints(std::string_view text, std::set<std::uint32_t>* output) {
  for (std::size_t i = 0; i < text.size();) {
    const auto first = static_cast<unsigned char>(text[i]);
    std::uint32_t value = 0;
    std::size_t count = 0;
    if (first < 0x80) {
      value = first;
      count = 1;
    } else if ((first & 0xe0) == 0xc0) {
      value = first & 0x1f;
      count = 2;
    } else if ((first & 0xf0) == 0xe0) {
      value = first & 0x0f;
      count = 3;
    } else if ((first & 0xf8) == 0xf0) {
      value = first & 0x07;
      count = 4;
    } else {
      output->insert(0xfffd);
      ++i;
      continue;
    }
    if (i + count > text.size()) {
      output->insert(0xfffd);
      break;
    }
    bool valid = true;
    for (std::size_t n = 1; n < count; ++n) {
      const auto next = static_cast<unsigned char>(text[i + n]);
      if ((next & 0xc0) != 0x80) {
        valid = false;
        break;
      }
      value = (value << 6) | (next & 0x3f);
    }
    const bool overlong = (count == 2 && value < 0x80) ||
                          (count == 3 && value < 0x800) ||
                          (count == 4 && value < 0x10000);
    if (!valid || overlong || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff)) {
      output->insert(0xfffd);
      ++i;
    } else {
      output->insert(value);
      i += count;
    }
  }
}

}  // namespace

NamedFormatResult FormatNamed(std::string_view pattern,
                              const FormatArguments& arguments) {
  std::string output;
  output.reserve(pattern.size());
  for (std::size_t i = 0; i < pattern.size();) {
    if (pattern[i] == '{') {
      if (i + 1 < pattern.size() && pattern[i + 1] == '{') {
        output.push_back('{');
        i += 2;
        continue;
      }
      const auto end = pattern.find('}', i + 1);
      if (end == std::string_view::npos) return {std::string(pattern), false};
      const auto name = pattern.substr(i + 1, end - i - 1);
      if (!ValidFieldName(name)) return {std::string(pattern), false};
      const auto argument = arguments.find(name);
      if (argument == arguments.end()) return {std::string(pattern), false};
      output += argument->second;
      i = end + 1;
      continue;
    }
    if (pattern[i] == '}') {
      if (i + 1 < pattern.size() && pattern[i + 1] == '}') {
        output.push_back('}');
        i += 2;
        continue;
      }
      return {std::string(pattern), false};
    }
    output.push_back(pattern[i++]);
  }
  return {std::move(output), true};
}

LocalizationCatalog::LocalizationCatalog(CatalogEntries embedded_english,
                                         MissingKeyMode missing_mode)
    : missing_mode_(missing_mode) {
  catalogs_["en"][CatalogLayer::Embedded] = std::move(embedded_english);
}

std::string LocalizationCatalog::locale() const {
  std::lock_guard lock(mutex_);
  return locale_;
}

LocalizationCatalog::Revision LocalizationCatalog::revision() const {
  std::lock_guard lock(mutex_);
  return revision_;
}

MissingKeyMode LocalizationCatalog::missing_key_mode() const {
  std::lock_guard lock(mutex_);
  return missing_mode_;
}

void LocalizationCatalog::ChangedLocked(std::vector<ChangeListener>* listeners) {
  ++revision_;
  listeners->reserve(listeners_.size());
  for (const auto& [id, listener] : listeners_) {
    (void)id;
    listeners->push_back(listener);
  }
}

void LocalizationCatalog::Notify(Revision revision,
                                 const std::vector<ChangeListener>& listeners) {
  for (const auto& listener : listeners) {
    if (listener) listener(revision);
  }
}

void LocalizationCatalog::SetLocale(std::string locale) {
  if (locale.empty()) locale = "en";
  std::vector<ChangeListener> listeners;
  Revision changed_revision = 0;
  {
    std::lock_guard lock(mutex_);
    if (locale_ == locale) return;
    locale_ = std::move(locale);
    ChangedLocked(&listeners);
    changed_revision = revision_;
  }
  Notify(changed_revision, listeners);
}

void LocalizationCatalog::SetMissingKeyMode(MissingKeyMode mode) {
  std::vector<ChangeListener> listeners;
  Revision changed_revision = 0;
  {
    std::lock_guard lock(mutex_);
    if (missing_mode_ == mode) return;
    missing_mode_ = mode;
    ChangedLocked(&listeners);
    changed_revision = revision_;
  }
  Notify(changed_revision, listeners);
}

void LocalizationCatalog::ReplaceLayer(std::string locale, CatalogLayer layer,
                                       CatalogEntries entries) {
  if (locale.empty()) locale = "en";
  std::vector<ChangeListener> listeners;
  Revision changed_revision = 0;
  {
    std::lock_guard lock(mutex_);
    auto& destination = catalogs_[locale][layer];
    if (destination == entries) return;
    destination = std::move(entries);
    ChangedLocked(&listeners);
    changed_revision = revision_;
  }
  Notify(changed_revision, listeners);
}

void LocalizationCatalog::ClearLayer(std::string_view locale, CatalogLayer layer) {
  std::vector<ChangeListener> listeners;
  Revision changed_revision = 0;
  {
    std::lock_guard lock(mutex_);
    const auto catalog = catalogs_.find(locale);
    if (catalog == catalogs_.end() || catalog->second.erase(layer) == 0) return;
    if (catalog->second.empty()) catalogs_.erase(catalog);
    ChangedLocked(&listeners);
    changed_revision = revision_;
  }
  Notify(changed_revision, listeners);
}

bool LocalizationCatalog::IsPseudoLocale(std::string_view locale) {
  return locale == "qps-ploc" || locale == "qps-plocm";
}

std::string LocalizationCatalog::ResolveLocked(std::string_view locale,
                                               std::string_view key) const {
  const auto find_in_locale = [&](std::string_view candidate) -> const std::string* {
    const auto catalog = catalogs_.find(candidate);
    if (catalog == catalogs_.end()) return nullptr;
    for (const auto layer : kLookupOrder) {
      const auto entries = catalog->second.find(layer);
      if (entries == catalog->second.end()) continue;
      const auto value = entries->second.find(key);
      if (value != entries->second.end()) return &value->second;
    }
    return nullptr;
  };

  if (IsPseudoLocale(locale)) {
    const auto english = find_in_locale("en");
    if (english) return PseudoLocalize(*english, locale == "qps-plocm");
  } else if (const auto localized = find_in_locale(locale)) {
    return *localized;
  }
  if (locale != "en") {
    if (const auto english = find_in_locale("en")) return *english;
  }
  return missing_mode_ == MissingKeyMode::Visible ? "#" + std::string(key) : std::string{};
}

std::string LocalizationCatalog::Translate(std::string_view key) const {
  std::lock_guard lock(mutex_);
  return ResolveLocked(locale_, key);
}

std::string LocalizationCatalog::Format(std::string_view key,
                                        const FormatArguments& arguments) const {
  const auto pattern = Translate(key);
  return FormatNamed(pattern, arguments).text;
}

LocalizationCatalog::ListenerId LocalizationCatalog::Subscribe(ChangeListener listener) {
  std::lock_guard lock(mutex_);
  const auto id = next_listener_id_++;
  listeners_.emplace(id, std::move(listener));
  return id;
}

void LocalizationCatalog::Unsubscribe(ListenerId id) {
  std::lock_guard lock(mutex_);
  listeners_.erase(id);
}

std::set<std::string, std::less<>> LocalizationCatalog::KeysLocked() const {
  std::set<std::string, std::less<>> keys;
  for (const auto& [locale, layers] : catalogs_) {
    (void)locale;
    for (const auto& [layer, entries] : layers) {
      (void)layer;
      for (const auto& [key, value] : entries) {
        (void)value;
        keys.insert(key);
      }
    }
  }
  return keys;
}

CatalogCensus LocalizationCatalog::Census(std::string_view locale) const {
  std::lock_guard lock(mutex_);
  CatalogCensus census;
  const auto keys = KeysLocked();
  census.keys.assign(keys.begin(), keys.end());
  std::set<std::uint32_t> codepoints;
  for (const auto& key : census.keys) AddUtf8Codepoints(ResolveLocked(locale, key), &codepoints);
  census.codepoints.assign(codepoints.begin(), codepoints.end());
  return census;
}

std::string LocalizationCatalog::RenderCensusTsv(std::string_view locale) const {
  const auto census = Census(locale);
  std::ostringstream output;
  output << "kind\tvalue\n";
  for (const auto& key : census.keys) output << "key\t" << key << '\n';
  output << std::uppercase << std::hex << std::setfill('0');
  for (const auto codepoint : census.codepoints) {
    output << "glyph\tU+" << std::setw(codepoint <= 0xffff ? 4 : 6) << codepoint << '\n';
  }
  return output.str();
}

}  // namespace thps
