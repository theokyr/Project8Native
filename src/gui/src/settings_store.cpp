#include "settings_store.h"
#include "setting_schema.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <system_error>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace thps {
namespace {

struct Line {
  std::string text;
  std::string ending;
  std::string section;
  std::string key;
};

std::string Trim(const std::string& value) {
  const std::size_t first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const std::size_t last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::size_t CommentStart(const std::string& value);

std::vector<Line> SplitLines(const std::string& source) {
  std::vector<Line> lines;
  std::size_t begin = 0;
  std::string section;
  while (begin < source.size()) {
    const std::size_t newline = source.find('\n', begin);
    const std::size_t end = newline == std::string::npos ? source.size() : newline;
    std::size_t text_end = end;
    std::string ending;
    if (newline != std::string::npos) {
      if (text_end > begin && source[text_end - 1] == '\r') {
        --text_end;
        ending = "\r\n";
      } else {
        ending = "\n";
      }
    }
    Line line{source.substr(begin, text_end - begin), ending, section, {}};
    const std::string trimmed = Trim(line.text);
    const std::size_t comment = CommentStart(trimmed);
    const std::string syntax = Trim(trimmed.substr(0, comment));
    if (syntax.size() >= 2 && syntax.front() == '[' && syntax.back() == ']') {
      section = Trim(syntax.substr(1, syntax.size() - 2));
      line.section = section;
    } else {
      const std::size_t eq = trimmed.find('=');
      if (eq != std::string::npos) line.key = Trim(trimmed.substr(0, eq));
    }
    lines.push_back(std::move(line));
    if (newline == std::string::npos) break;
    begin = newline + 1;
  }
  return lines;
}

std::size_t CommentStart(const std::string& value) {
  bool quoted = false;
  bool escaped = false;
  for (std::size_t i = 0; i < value.size(); ++i) {
    const char c = value[i];
    if (quoted && escaped) {
      escaped = false;
    } else if (quoted && c == '\\') {
      escaped = true;
    } else if (c == '"') {
      quoted = !quoted;
    } else if (c == '#' && !quoted) {
      return i;
    }
  }
  return std::string::npos;
}

std::optional<std::string> RawValue(const std::string& text) {
  const std::size_t eq = text.find('=');
  if (eq == std::string::npos) return std::nullopt;
  std::string value = text.substr(eq + 1);
  const std::size_t comment = CommentStart(value);
  if (comment != std::string::npos) value.resize(comment);
  value = Trim(value);
  if (value.empty()) return std::nullopt;
  return value;
}

bool ParseInteger(const std::string& raw, int* out) {
  const std::string value = Trim(raw);
  if (value.empty()) return false;
  long long parsed = 0;
  const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
      parsed < std::numeric_limits<int>::min() || parsed > std::numeric_limits<int>::max()) {
    return false;
  }
  *out = static_cast<int>(parsed);
  return true;
}

bool ParseBool(const std::string& raw, int* out) {
  const std::string value = Trim(raw);
  if (value == "true") {
    *out = 1;
    return true;
  }
  if (value == "false") {
    *out = 0;
    return true;
  }
  return false;
}

bool ParseString(const std::string& raw, std::string* out) {
  const std::string value = Trim(raw);
  if (value.size() < 2 || value.front() != '"' || value.back() != '"') return false;
  std::string decoded;
  for (std::size_t i = 1; i + 1 < value.size(); ++i) {
    const char c = value[i];
    if (c != '\\') {
      decoded.push_back(c);
      continue;
    }
    if (++i + 1 >= value.size()) return false;
    switch (value[i]) {
      case '\\': decoded.push_back('\\'); break;
      case '"': decoded.push_back('"'); break;
      case 'n': decoded.push_back('\n'); break;
      case 'r': decoded.push_back('\r'); break;
      case 't': decoded.push_back('\t'); break;
      default: return false;
    }
  }
  *out = std::move(decoded);
  return true;
}

std::string EscapeString(const std::string& value) {
  std::string escaped;
  for (char c : value) {
    switch (c) {
      case '\\': escaped += "\\\\"; break;
      case '"': escaped += "\\\""; break;
      case '\n': escaped += "\\n"; break;
      case '\r': escaped += "\\r"; break;
      case '\t': escaped += "\\t"; break;
      default: escaped.push_back(c); break;
    }
  }
  return escaped;
}

std::string ErrorText(const std::error_code& ec) {
  return ec ? ec.message() : std::string{};
}

std::filesystem::path UniqueSibling(const std::filesystem::path& file,
                                    const char* suffix) {
  static std::atomic<unsigned long long> sequence{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  return file.parent_path() /
         (file.filename().string() + suffix + "." + std::to_string(ticks) + "." +
          std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
}

bool FlushDirectory(const std::filesystem::path& directory, std::string* error) {
#ifdef _WIN32
  (void)directory;
  (void)error;
  // Windows MoveFileExW with MOVEFILE_WRITE_THROUGH below is the platform
  // durability boundary; opening directories for FlushFileBuffers is not a
  // supported equivalent.
  return true;
#else
  const std::filesystem::path dir = directory.empty() ? "." : directory;
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    *error = "open directory for fsync: " + std::string(std::strerror(errno));
    return false;
  }
  const bool ok = ::fsync(fd) == 0;
  if (!ok) *error = "fsync directory: " + std::string(std::strerror(errno));
  ::close(fd);
  return ok;
#endif
}

bool WriteFlushed(const std::filesystem::path& file, const std::string& data,
                  std::string* error) {
#ifdef _WIN32
  HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    *error = "create temporary file failed: " + std::to_string(GetLastError());
    return false;
  }
  DWORD written = 0;
  const bool wrote = data.size() <= std::numeric_limits<DWORD>::max() &&
      WriteFile(handle, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
      written == data.size();
  const bool flushed = wrote && FlushFileBuffers(handle);
  if (!flushed) *error = "write/flush temporary file failed: " + std::to_string(GetLastError());
  CloseHandle(handle);
  return flushed;
#else
  const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    *error = "create temporary file: " + std::string(std::strerror(errno));
    return false;
  }
  std::size_t offset = 0;
  while (offset < data.size()) {
    const ssize_t count = ::write(fd, data.data() + offset, data.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      *error = "write temporary file: " + std::string(std::strerror(errno));
      ::close(fd);
      return false;
    }
    offset += static_cast<std::size_t>(count);
  }
  if (::fsync(fd) != 0) {
    *error = "fsync temporary file: " + std::string(std::strerror(errno));
    ::close(fd);
    return false;
  }
  if (::close(fd) != 0) {
    *error = "close temporary file: " + std::string(std::strerror(errno));
    return false;
  }
  return true;
#endif
}

bool ReplaceFile(const std::filesystem::path& source,
                 const std::filesystem::path& destination, std::string* error) {
#ifdef _WIN32
  if (MoveFileExW(source.c_str(), destination.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
  *error = "atomic replace failed: " + std::to_string(GetLastError());
  return false;
#else
  if (::rename(source.c_str(), destination.c_str()) == 0) return true;
  *error = "atomic replace: " + std::string(std::strerror(errno));
  return false;
#endif
}

bool MoveFileNoReplace(const std::filesystem::path& source,
                       const std::filesystem::path& destination, std::string* error) {
#ifdef _WIN32
  if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
  *error = "move without replacement failed: " + std::to_string(GetLastError());
  return false;
#else
  // link+unlink provides same-filesystem, no-replace behavior. The destination
  // becomes durable before the original name is removed, so even a crash
  // between the operations retains the bytes under at least one name.
  if (::link(source.c_str(), destination.c_str()) != 0) {
    *error = "link quarantine file: " + std::string(std::strerror(errno));
    return false;
  }
  if (::unlink(source.c_str()) != 0) {
    const int unlink_error = errno;
    ::unlink(destination.c_str());
    *error = "unlink quarantined original: " + std::string(std::strerror(unlink_error));
    return false;
  }
  return true;
#endif
}

bool AtomicWrite(const std::filesystem::path& destination, const std::string& data,
                 std::string* error, bool* replaced = nullptr,
                 bool* durability_uncertain = nullptr,
                 const std::function<bool()>& fail_after_replace = {}) {
  const std::filesystem::path temp = UniqueSibling(destination, ".tmp");
  if (!WriteFlushed(temp, data, error)) {
    std::error_code ignored;
    std::filesystem::remove(temp, ignored);
    return false;
  }
  if (!ReplaceFile(temp, destination, error)) {
    std::error_code ignored;
    std::filesystem::remove(temp, ignored);
    return false;
  }
  if (replaced) *replaced = true;
  if (fail_after_replace && fail_after_replace()) {
    if (durability_uncertain) *durability_uncertain = true;
    *error = "injected directory flush failure after replacement";
    return false;
  }
  if (!FlushDirectory(destination.parent_path(), error)) {
    if (durability_uncertain) *durability_uncertain = true;
    return false;
  }
  return true;
}

std::filesystem::path Quarantine(const std::filesystem::path& file,
                                 const char* reason, std::string* error,
                                 bool* complete,
                                 const std::function<bool()>& fail_after_move = {}) {
  for (unsigned attempt = 0; attempt < 100; ++attempt) {
    std::filesystem::path destination = file;
    destination += std::string(".") + reason + (attempt ? "." + std::to_string(attempt) : "");
    std::error_code exists_ec;
    if (std::filesystem::exists(destination, exists_ec)) continue;
    if (exists_ec) {
      *error = "inspect quarantine destination: " + ErrorText(exists_ec);
      return {};
    }
    std::string move_error;
    if (!MoveFileNoReplace(file, destination, &move_error)) {
      *error = "quarantine: " + move_error;
      return {};
    }
    if (fail_after_move && fail_after_move()) {
      *error = "injected directory flush failure after quarantine move";
      return destination;
    }
    if (!FlushDirectory(file.parent_path(), error)) return destination;
    *complete = true;
    return destination;
  }
  *error = "quarantine: no unused destination name";
  return {};
}

std::string ReplaceValueKeepTrivia(const std::string& line, const std::string& value) {
  const std::size_t eq = line.find('=');
  if (eq == std::string::npos) return line;
  const std::size_t comment = CommentStart(line.substr(eq + 1));
  std::string suffix;
  if (comment != std::string::npos) {
    const std::size_t absolute = eq + 1 + comment;
    std::size_t whitespace = absolute;
    while (whitespace > eq + 1 && (line[whitespace - 1] == ' ' || line[whitespace - 1] == '\t'))
      --whitespace;
    suffix = line.substr(whitespace);
  }
  return line.substr(0, eq + 1) + " " + value + suffix;
}

// A [requested] row whose value is a well-formed string this build does not offer: written by
// another (newer) version. See the forward rule above LoadSettingsStoreImpl.
bool IsForeignRequestedValue(std::string_view id, const std::string& text) {
  const std::optional<std::string> raw = RawValue(Trim(text));
  std::string scalar;
  return raw && ParseString(*raw, &scalar) &&
         !setting_schema::NormalizeCurrentLauncherScalar(id, scalar);
}

std::string RenderDocument(const settings_transaction::Values& values,
                           const SettingsStoreDocument* basis) {
  std::vector<Line> lines = basis ? SplitLines(basis->source_text) : std::vector<Line>{};
  bool schema_emitted = false;
  bool requested_emitted = false;
  std::ostringstream out;
  const auto emit_values = [&]() {
    // Canonical file order is the product schema's page/row order, not the
    // incidental lexical ordering of Values' map representation.
    for (const auto& definition : setting_schema::CurrentLauncherSettings()) {
      const auto value = values.find(definition.stable_id);
      if (value == values.end()) continue;
      out << '"' << EscapeString(value->first) << "\" = \""
          << EscapeString(value->second) << "\"\n";
    }
  };
  for (Line& line : lines) {
    const std::string trimmed = Trim(line.text);
    if (line.section.empty() && line.key == "schema_version") {
      if (!schema_emitted) {
        out << ReplaceValueKeepTrivia(line.text, std::to_string(kSettingsStoreSchemaVersion)) << line.ending;
        schema_emitted = true;
      }
      continue;
    }
    const std::size_t comment = CommentStart(trimmed);
    const std::string syntax = Trim(trimmed.substr(0, comment));
    if (syntax == "[requested]" && !requested_emitted) {
      out << line.text << line.ending;
      if (line.ending.empty()) out << '\n';
      emit_values();
      requested_emitted = true;
      continue;
    }
    std::string key = line.key;
    if (line.section == "requested") ParseString(key, &key);
    const auto lookup = setting_schema::LookupCurrentLauncherSetting(key);
    if (lookup && line.section == "requested" && !lookup->matched_alias &&
        !values.contains(std::string(lookup->canonical_id)) &&
        IsForeignRequestedValue(lookup->canonical_id, line.text)) {
      out << line.text << line.ending;  // another version's value: kept for it
      continue;
    }
    if (lookup && ((line.section == "display" && lookup->matched_alias) ||
                   (line.section == "requested" && !lookup->matched_alias)))
      continue;  // Replace every owned legacy/canonical row below.
    out << line.text << line.ending;
  }
  std::string rendered = out.str();
  if (!rendered.empty() && rendered.back() != '\n') rendered.push_back('\n');
  if (!schema_emitted)
    rendered.insert(0, "schema_version = " + std::to_string(kSettingsStoreSchemaVersion) + "\n");
  if (!values.empty() && !requested_emitted) {
    rendered += "\n[requested]\n";
    std::ostringstream canonical;
    for (const auto& definition : setting_schema::CurrentLauncherSettings()) {
      const auto value = values.find(definition.stable_id);
      if (value == values.end()) continue;
      canonical << '"' << EscapeString(value->first) << "\" = \""
                << EscapeString(value->second) << "\"\n";
    }
    rendered += canonical.str();
  }
  return rendered;
}

}  // namespace

// Forward rule (players may keep several versions side by side, all reading this one file):
//  - schema_version stays 2 (settings_store.h);
//  - an unknown stable ID, section or comment is ignored and kept byte-for-byte on save;
//  - a known ID with a well-formed value this build does not offer is ignored (default used)
//    and kept on save unless the player changes that setting here (result.ignored);
//  - a new setting gets a new stable ID. Never widen an existing ID's values: launchers up to
//    1.0.0-beta3 quarantine the whole file over one unknown value (test_settings_store).
SettingsLoadResult LoadSettingsStoreImpl(
    const std::filesystem::path& file, bool quarantine_invalid,
    const SettingsTransactionHooks* hooks = nullptr) {
  SettingsLoadResult result;
  std::error_code exists_ec;
  if (!std::filesystem::exists(file, exists_ec)) {
    if (exists_ec) {
      result.status = SettingsLoadStatus::IoError;
      result.diagnostics.push_back({{}, 0, "inspect settings file: " + ErrorText(exists_ec)});
    }
    return result;
  }

  std::ifstream input(file, std::ios::binary);
  if (!input) {
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, "open settings file failed"});
    return result;
  }
  result.document.source_text.assign(std::istreambuf_iterator<char>(input), {});
  if (input.bad()) {
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, "read settings file failed"});
    return result;
  }

  bool saw_schema = false;
  std::string section;
  std::unordered_map<std::string, std::size_t> known_lines;
  std::unordered_map<std::string, std::size_t> setting_lines;
  bool saw_legacy_setting = false;
  bool saw_canonical_setting = false;
  const std::vector<Line> lines = SplitLines(result.document.source_text);
  for (std::size_t index = 0; index < lines.size(); ++index) {
    const Line& line = lines[index];
    const std::size_t number = index + 1;
    const std::string trimmed = Trim(line.text);
    if (trimmed.empty() || trimmed.front() == '#') continue;
    if (trimmed.front() == '[') {
      const std::size_t comment = CommentStart(trimmed);
      const std::string syntax = Trim(trimmed.substr(0, comment));
      if (syntax.size() < 3 || syntax.back() != ']' ||
          Trim(syntax.substr(1, syntax.size() - 2)).empty()) {
        result.diagnostics.push_back({{}, number, "malformed section header"});
      } else {
        section = Trim(syntax.substr(1, syntax.size() - 2));
      }
      continue;
    }
    const std::size_t eq = trimmed.find('=');
    if (eq == std::string::npos || Trim(trimmed.substr(0, eq)).empty()) {
      result.diagnostics.push_back({{}, number, "expected key = value"});
      continue;
    }
    const std::string key = Trim(trimmed.substr(0, eq));
    const std::optional<std::string> value = RawValue(trimmed);
    if (!value) {
      result.diagnostics.push_back({key, number, "missing value"});
      continue;
    }
    const std::string qualified = section.empty() ? key : section + "." + key;
    if (qualified == "schema_version" &&
        !known_lines.emplace(qualified, number).second) {
      result.diagnostics.push_back({qualified, number, "duplicate key"});
      continue;
    }
    if (qualified == "schema_version") {
      int version = 0;
      if (!ParseInteger(*value, &version) || version < 1) {
        result.diagnostics.push_back({qualified, number, "expected a positive integer"});
      } else {
        saw_schema = true;
        result.document.schema_version = static_cast<std::uint32_t>(version);
      }
    } else {
      std::string lookup_key = key;
      bool candidate = section == "display";
      if (section == "requested") {
        candidate = ParseString(key, &lookup_key);
        if (!candidate)
          result.diagnostics.push_back({qualified, number, "expected a quoted stable-ID key"});
      }
      const auto lookup = candidate
          ? setting_schema::LookupCurrentLauncherSetting(lookup_key)
          : std::optional<setting_schema::SettingLookup>{};
      const bool allowed_shape = lookup &&
          ((section == "display" && lookup->matched_alias) ||
           (section == "requested" && !lookup->matched_alias));
      if (allowed_shape) {
        if (section == "display") saw_legacy_setting = true;
        if (section == "requested") saw_canonical_setting = true;
        const std::string canonical(lookup->canonical_id);
        if (!setting_lines.emplace(canonical, number).second) {
          result.diagnostics.push_back({canonical, number,
                                        "duplicate canonical or migration-alias setting"});
          result.document.values.erase(canonical);
          continue;
        }
        std::string scalar;
        bool decoded = false;
        if (section == "requested") {
          decoded = ParseString(*value, &scalar);
        } else if (lookup->definition->value_type == setting_schema::ValueType::StringEnum) {
          decoded = ParseString(*value, &scalar);
        } else if (lookup->definition->value_type == setting_schema::ValueType::Integer) {
          int integer = 0;
          decoded = ParseInteger(*value, &integer) && integer >= 0;
          if (decoded) scalar = std::to_string(integer);
        } else {
          int boolean = -1;
          decoded = ParseBool(*value, &boolean);
          if (decoded) scalar = boolean ? "true" : "false";
        }
        const auto normalized = decoded
            ? setting_schema::NormalizeCurrentLauncherScalar(canonical, scalar)
            : std::optional<std::string>{};
        if (!normalized && decoded && section == "requested") {
          // Forward rule: a well-formed value this build does not offer is another version's
          // choice, not damage. Use the default here and keep the line (RenderDocument).
          result.ignored.push_back({canonical, number, "value not offered by this version"});
        } else if (!normalized) {
          result.diagnostics.push_back({canonical, number,
                                        section == "requested"
                                            ? "expected a quoted canonical scalar"
                                            : "legacy value violates the setting schema"});
          result.document.values.erase(canonical);
        } else {
          result.document.values[canonical] = *normalized;
        }
      }
    }
  }
  // The launcher shipped schema-less [display] files before this store
  // existed. Treat that exact owned shape as legacy v0, retain its source as
  // the rewrite basis, and let the next successful save insert schema v1.
  // Missing schema is not permission to accept an arbitrary malformed file:
  // all known values above are still parsed strictly and diagnosed per key.
  if (!saw_schema) result.document.schema_version = 0;
  if (result.document.schema_version <= 1 && saw_canonical_setting)
    result.diagnostics.push_back(
        {"requested", 0, "store v0/v1 may contain known settings only in [display]"});
  if (result.document.schema_version == 2 && saw_legacy_setting)
    result.diagnostics.push_back(
        {"display", 0, "store v2 may contain known settings only in [requested]"});

  if (saw_schema && result.document.schema_version > kSettingsStoreSchemaVersion) {
    result.status = SettingsLoadStatus::NewerVersion;
  } else if (!result.diagnostics.empty()) {
    result.status = SettingsLoadStatus::InvalidOrCorrupt;
  } else {
    result.status = SettingsLoadStatus::Valid;
    return result;
  }

  if (!quarantine_invalid) return result;
  std::string quarantine_error;
  result.quarantine_path = Quarantine(
      file, result.status == SettingsLoadStatus::NewerVersion ? "newer" : "corrupt",
      &quarantine_error, &result.quarantine_complete,
      hooks ? hooks->fail_directory_flush_after_quarantine
            : std::function<bool()>{});
  if (!quarantine_error.empty())
    result.diagnostics.push_back({{}, 0, quarantine_error});
  return result;
}

SettingsLoadResult LoadSettingsStore(const std::filesystem::path& file) {
  SettingsStoreTransaction transaction(file);
  if (!transaction.locked()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, transaction.error()});
    return result;
  }
  return transaction.Load();
}

SettingsWriteResult SaveSettingsStoreUnlocked(
    const std::filesystem::path& file,
    const settings_transaction::Values& values,
    const SettingsStoreDocument* basis,
    const SettingsTransactionHooks* hooks) {
  SettingsWriteResult result;
  settings_transaction::Values sparse_values;
  for (const auto& [id, value] : values) {
    const auto normalized = setting_schema::NormalizeCurrentLauncherScalar(id, value);
    if (!normalized || *normalized != value) {
      result.error = "refusing to persist invalid or non-canonical setting: " + id;
      return result;
    }
    const auto lookup = setting_schema::LookupCurrentLauncherSetting(id);
    if (lookup->definition->default_value.semantics !=
            setting_schema::DefaultSemantics::ProductDefault ||
        value != lookup->definition->default_value.value)
      sparse_values.emplace(id, value);
  }
  std::error_code ec;
  const std::filesystem::path parent = file.parent_path();
  if (!parent.empty()) std::filesystem::create_directories(parent, ec);
  if (ec) {
    result.error = "create settings directory: " + ErrorText(ec);
    return result;
  }

  // Never use the public quarantining loader for backup validation: saving an
  // invalid current file must leave it untouched if the final write fails.
  const bool exists = std::filesystem::exists(file, ec);
  if (exists && !ec) {
    std::ifstream current(file, std::ios::binary);
    const std::string current_text((std::istreambuf_iterator<char>(current)), {});
    if (!current) {
      result.error = "read existing settings before save";
      return result;
    }
    if (!basis || current_text != basis->source_text) {
      result.error = "settings changed since the loaded basis";
      result.disposition = SettingsWriteDisposition::BasisChanged;
      return result;
    }
    if (hooks && hooks->after_basis_compare) hooks->after_basis_compare();
    // The lock prevents cooperating writers; recheck also catches an external
    // writer that ignored the advisory lock during the injected seam.
    std::ifstream recheck(file, std::ios::binary);
    const std::string rechecked((std::istreambuf_iterator<char>(recheck)), {});
    if (!recheck || rechecked != current_text) {
      result.error = "settings changed after basis comparison";
      result.disposition = SettingsWriteDisposition::BasisRecheckMismatch;
      return result;
    }
    result.backup_path = file;
    result.backup_path += ".bak";
    if (!AtomicWrite(result.backup_path, current_text, &result.error)) return result;
  } else if (!ec && basis) {
    result.error = "settings disappeared since the loaded basis";
    result.disposition = SettingsWriteDisposition::BasisDisappeared;
    return result;
  }
  if (ec) {
    result.error = "inspect existing settings: " + ErrorText(ec);
    return result;
  }

  result.written_text = RenderDocument(sparse_values, basis);
  if (!AtomicWrite(file, result.written_text, &result.error,
                   &result.replaced, &result.durability_uncertain,
                   hooks ? hooks->fail_directory_flush_after_replace
                         : std::function<bool()>{}))
    return result;
  result.ok = true;
  return result;
}

SettingsWriteResult RestoreSettingsStoreBasis(
    const std::filesystem::path& file, const SettingsStoreDocument& basis) {
  SettingsStoreTransaction transaction(file);
  const SettingsLoadResult current = transaction.ReadBack();
  if (current.status != SettingsLoadStatus::Valid &&
      current.status != SettingsLoadStatus::InvalidOrCorrupt &&
      current.status != SettingsLoadStatus::NewerVersion) {
    SettingsWriteResult result;
    result.error = "cannot establish current settings bytes for rollback";
    return result;
  }
  return transaction.RestoreBasis(basis, current.document.source_text);
}

SettingsWriteResult ResetSettingsStoreUnlocked(const std::filesystem::path& file) {
  SettingsWriteResult result;
  std::error_code ec;
  const std::filesystem::file_status status = std::filesystem::symlink_status(file, ec);
  if (ec && ec != std::errc::no_such_file_or_directory) {
    result.error = "inspect settings file: " + ErrorText(ec);
    return result;
  }
  if (!ec && std::filesystem::exists(status) &&
      !std::filesystem::is_regular_file(status) && !std::filesystem::is_symlink(status)) {
    result.error = "settings path is not a removable file";
    return result;
  }
  ec.clear();
  const bool removed = std::filesystem::remove(file, ec);
  if (ec) {
    result.error = "remove settings file: " + ErrorText(ec);
    return result;
  }
  if (removed && !FlushDirectory(file.parent_path(), &result.error)) return result;
  result.ok = true;
  return result;
}

struct SettingsStoreTransaction::Impl {
  std::filesystem::path file;
  SettingsTransactionHooks hooks;
  std::string error;
#ifdef _WIN32
  HANDLE handle = INVALID_HANDLE_VALUE;
  OVERLAPPED overlap{};
#else
  int fd = -1;
#endif
};

template <typename ImplType>
std::string InspectSettingsLeaf(const ImplType& impl) {
  std::filesystem::file_status status;
  std::error_code ec;
  if (impl.hooks.inspect_leaf) {
    ec = impl.hooks.inspect_leaf(impl.file, &status);
  } else {
    status = std::filesystem::symlink_status(impl.file, ec);
  }
  if (ec == std::errc::no_such_file_or_directory) return {};
  if (ec) return "inspect settings leaf: " + ErrorText(ec);
  if (std::filesystem::is_symlink(status))
    return "existing settings leaf may not be a symlink";
  return {};
}

std::filesystem::path PreviousSettingsPath(const std::filesystem::path& file) {
  std::filesystem::path previous = file;
  previous += ".bak";
  return previous;
}

std::string InspectPreviousSettingsLeaf(const std::filesystem::path& file) {
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(file, ec);
  if (ec == std::errc::no_such_file_or_directory) return {};
  if (ec) return "inspect previous settings leaf: " + ErrorText(ec);
  if (std::filesystem::is_symlink(status))
    return "previous settings leaf may not be a symlink";
  if (std::filesystem::exists(status) &&
      !std::filesystem::is_regular_file(status))
    return "previous settings leaf is not a regular file";
  return {};
}

SettingsStoreTransaction::SettingsStoreTransaction(
    std::filesystem::path file, SettingsTransactionHooks hooks)
    : impl_(std::make_unique<Impl>()) {
  std::error_code canonical_ec;
  const std::filesystem::path supplied = std::move(file);
  std::filesystem::path parent = supplied.parent_path();
  if (parent.empty()) parent = ".";
  const std::filesystem::path canonical_parent =
      std::filesystem::weakly_canonical(parent, canonical_ec);
  if (canonical_ec) {
    impl_->error = "resolve settings parent: " + ErrorText(canonical_ec);
    return;
  }
  impl_->file = canonical_parent / supplied.filename();
  impl_->hooks = std::move(hooks);
  std::error_code ec;
  if (!impl_->file.parent_path().empty())
    std::filesystem::create_directories(impl_->file.parent_path(), ec);
  if (ec) {
    impl_->error = "create settings lock directory: " + ErrorText(ec);
    return;
  }
  std::filesystem::path lock_path = impl_->file;
  lock_path += ".lock";
#ifdef _WIN32
  impl_->handle = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (impl_->handle == INVALID_HANDLE_VALUE ||
      !LockFileEx(impl_->handle, LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD,
                  &impl_->overlap)) {
    impl_->error = "lock settings transaction failed: " +
                   std::to_string(GetLastError());
    if (impl_->handle != INVALID_HANDLE_VALUE) CloseHandle(impl_->handle);
    impl_->handle = INVALID_HANDLE_VALUE;
  }
#else
  impl_->fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  int lock_result = -1;
  if (impl_->fd >= 0) {
    if (impl_->hooks.after_blocked_lock_attempt) {
      do {
        lock_result = ::flock(impl_->fd, LOCK_EX | LOCK_NB);
      } while (lock_result != 0 && errno == EINTR);
      if (lock_result != 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) {
        impl_->hooks.after_blocked_lock_attempt();
        do {
          lock_result = ::flock(impl_->fd, LOCK_EX);
        } while (lock_result != 0 && errno == EINTR);
      }
    } else {
      do {
        lock_result = ::flock(impl_->fd, LOCK_EX);
      } while (lock_result != 0 && errno == EINTR);
    }
  }
  if (impl_->fd < 0 || lock_result != 0) {
    impl_->error = "lock settings transaction: " + std::string(std::strerror(errno));
    if (impl_->fd >= 0) ::close(impl_->fd);
    impl_->fd = -1;
  }
#endif
}

SettingsStoreTransaction::~SettingsStoreTransaction() {
  if (!impl_) return;
#ifdef _WIN32
  if (impl_->handle != INVALID_HANDLE_VALUE) {
    UnlockFileEx(impl_->handle, 0, MAXDWORD, MAXDWORD, &impl_->overlap);
    CloseHandle(impl_->handle);
  }
#else
  if (impl_->fd >= 0) {
    ::flock(impl_->fd, LOCK_UN);
    ::close(impl_->fd);
  }
#endif
}

bool SettingsStoreTransaction::locked() const {
#ifdef _WIN32
  return impl_ && impl_->handle != INVALID_HANDLE_VALUE;
#else
  return impl_ && impl_->fd >= 0;
#endif
}

const std::string& SettingsStoreTransaction::error() const { return impl_->error; }

SettingsWriteResult SettingsStoreTransaction::Save(
    const settings_transaction::Values& values,
    const SettingsStoreDocument* basis) {
  SettingsWriteResult failure;
  if (!locked()) { failure.error = impl_->error; return failure; }
  failure.error = InspectSettingsLeaf(*impl_);
  if (!failure.error.empty()) return failure;
  return SaveSettingsStoreUnlocked(impl_->file, values, basis, &impl_->hooks);
}

SettingsLoadResult SettingsStoreTransaction::ReadBack() const {
  if (!locked()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, impl_->error});
    return result;
  }
  const std::string leaf_error = InspectSettingsLeaf(*impl_);
  if (!leaf_error.empty()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, leaf_error});
    return result;
  }
  SettingsLoadResult result = LoadSettingsStoreImpl(impl_->file, false);
  if (impl_->hooks.after_readback) impl_->hooks.after_readback(result);
  return result;
}

SettingsLoadResult SettingsStoreTransaction::Load() const {
  if (!locked()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, impl_->error});
    return result;
  }
  const std::string leaf_error = InspectSettingsLeaf(*impl_);
  if (!leaf_error.empty()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back(
        {{}, 0, leaf_error});
    return result;
  }
  return LoadSettingsStoreImpl(impl_->file, true, &impl_->hooks);
}

SettingsLoadResult SettingsStoreTransaction::LoadPrevious() const {
  if (!locked()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, impl_->error});
    return result;
  }
  const auto previous = PreviousSettingsPath(impl_->file);
  const std::string leaf_error = InspectPreviousSettingsLeaf(previous);
  if (!leaf_error.empty()) {
    SettingsLoadResult result;
    result.status = SettingsLoadStatus::IoError;
    result.diagnostics.push_back({{}, 0, leaf_error});
    return result;
  }
  return LoadSettingsStoreImpl(previous, false);
}

SettingsWriteResult SettingsStoreTransaction::RestoreBasis(
    const SettingsStoreDocument& basis, std::string_view expected_current) {
  SettingsWriteResult result;
  if (!locked()) { result.error = impl_->error; return result; }
  result.error = InspectSettingsLeaf(*impl_);
  if (!result.error.empty()) return result;
  if (impl_->hooks.before_rollback_compare) impl_->hooks.before_rollback_compare();
  std::ifstream current(impl_->file, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(current)), {});
  if (!current || bytes != expected_current) {
    result.error = "concurrent modification prevented settings rollback";
    return result;
  }
  result.written_text = basis.source_text;
  if (!AtomicWrite(impl_->file, basis.source_text, &result.error,
                   &result.replaced, &result.durability_uncertain)) return result;
  result.ok = true;
  return result;
}

SettingsWriteResult SettingsStoreTransaction::RestorePrevious() {
  SettingsWriteResult result;
  if (!locked()) { result.error = impl_->error; return result; }

  const auto previous = PreviousSettingsPath(impl_->file);
  result.error = InspectPreviousSettingsLeaf(previous);
  if (!result.error.empty()) return result;
  const SettingsLoadResult backup = LoadSettingsStoreImpl(previous, false);
  if (backup.status != SettingsLoadStatus::Valid) {
    result.error = "previous settings are unavailable or invalid";
    return result;
  }

  result.error = InspectSettingsLeaf(*impl_);
  if (!result.error.empty()) return result;
  if (LoadSettingsStoreImpl(impl_->file, false).status !=
      SettingsLoadStatus::Missing) {
    result.error = "current settings appeared during recovery";
    result.disposition = SettingsWriteDisposition::BasisChanged;
    return result;
  }
  if (impl_->hooks.before_rollback_compare)
    impl_->hooks.before_rollback_compare();

  result.error = InspectSettingsLeaf(*impl_);
  if (!result.error.empty()) return result;
  if (LoadSettingsStoreImpl(impl_->file, false).status !=
      SettingsLoadStatus::Missing) {
    result.error = "concurrent modification prevented previous settings restore";
    result.disposition = SettingsWriteDisposition::BasisChanged;
    return result;
  }

  result.written_text = backup.document.source_text;
  if (!AtomicWrite(impl_->file, result.written_text, &result.error,
                   &result.replaced, &result.durability_uncertain,
                   impl_->hooks.fail_directory_flush_after_replace))
    return result;
  const SettingsLoadResult readback = LoadSettingsStoreImpl(impl_->file, false);
  if (readback.status != SettingsLoadStatus::Valid ||
      readback.document.source_text != backup.document.source_text) {
    result.error = "restored previous settings failed exact read-back";
    return result;
  }
  result.ok = true;
  return result;
}

SettingsWriteResult SettingsStoreTransaction::RestoreMissing(
    std::string_view expected_current) {
  SettingsWriteResult result;
  if (!locked()) { result.error = impl_->error; return result; }
  result.error = InspectSettingsLeaf(*impl_);
  if (!result.error.empty()) return result;
  if (impl_->hooks.before_rollback_compare) impl_->hooks.before_rollback_compare();
  std::ifstream current(impl_->file, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(current)), {});
  if (!current || bytes != expected_current) {
    result.error = "concurrent modification prevented sparse settings rollback";
    return result;
  }
  return ResetSettingsStoreUnlocked(impl_->file);
}

SettingsWriteResult SettingsStoreTransaction::Reset() {
  SettingsWriteResult result;
  if (!locked()) { result.error = impl_->error; return result; }
  result.error = InspectSettingsLeaf(*impl_);
  if (!result.error.empty()) return result;
  return ResetSettingsStoreUnlocked(impl_->file);
}

SettingsWriteResult SaveSettingsStore(
    const std::filesystem::path& file,
    const settings_transaction::Values& values,
    const SettingsStoreDocument* basis) {
  SettingsStoreTransaction transaction(file);
  return transaction.Save(values, basis);
}

SettingsLoadResult InspectPreviousSettingsStore(
    const std::filesystem::path& file) {
  SettingsStoreTransaction transaction(file);
  return transaction.LoadPrevious();
}

SettingsWriteResult RestorePreviousSettingsStore(
    const std::filesystem::path& file) {
  SettingsStoreTransaction transaction(file);
  return transaction.RestorePrevious();
}

SettingsWriteResult ResetSettingsStore(const std::filesystem::path& file) {
  SettingsStoreTransaction transaction(file);
  if (!transaction.locked()) {
    SettingsWriteResult result;
    result.error = transaction.error();
    return result;
  }
  return transaction.Reset();
}

}  // namespace thps
