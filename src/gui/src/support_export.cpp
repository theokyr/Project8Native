#include "support_export.h"

#include "../../common/runtime_graphics_record.h"
#include "setting_schema.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps {
namespace {

constexpr std::size_t kMaximumSourceBytes = 64 * 1024;
constexpr std::size_t kMaximumJsonDepth = 32;

enum class SourceStatus { Available, Missing, Unreadable, Invalid };

struct LaunchOutcome {
  SourceStatus status = SourceStatus::Missing;
  std::string tool;
  std::uint32_t schema_version = 0;
  int exit_status = 0;
  bool signalled = false;
};

std::string JsonString(std::string_view value) {
  std::string result = "\"";
  for (const unsigned char character : value) {
    switch (character) {
      case '\\': result += "\\\\"; break;
      case '"': result += "\\\""; break;
      case '\b': result += "\\b"; break;
      case '\f': result += "\\f"; break;
      case '\n': result += "\\n"; break;
      case '\r': result += "\\r"; break;
      case '\t': result += "\\t"; break;
      default:
        if (character < 0x20) {
          constexpr char kHex[] = "0123456789abcdef";
          result += "\\u00";
          result += kHex[character >> 4];
          result += kHex[character & 0xf];
        } else {
          result += static_cast<char>(character);
        }
    }
  }
  result += '"';
  return result;
}

std::string_view StatusName(SourceStatus status) {
  switch (status) {
    case SourceStatus::Available: return "available";
    case SourceStatus::Missing: return "missing";
    case SourceStatus::Unreadable: return "unreadable";
    case SourceStatus::Invalid: return "invalid";
  }
  return "invalid";
}

class JsonReader final {
 public:
  explicit JsonReader(std::string_view source) : source_(source) {}

  bool BeginObject() {
    Space();
    return Consume('{');
  }

  bool NextMember(std::string* key, bool* done) {
    Space();
    if (Consume('}')) {
      *done = true;
      return true;
    }
    if (!first_member_ && !Consume(',')) return false;
    first_member_ = false;
    Space();
    if (!String(key)) return false;
    Space();
    if (!Consume(':')) return false;
    *done = false;
    return true;
  }

  bool String(std::string* out) {
    Space();
    if (!Consume('"')) return false;
    out->clear();
    while (position_ < source_.size()) {
      const unsigned char character = source_[position_++];
      if (character == '"') return true;
      if (character < 0x20) return false;
      if (character != '\\') {
        out->push_back(static_cast<char>(character));
        continue;
      }
      if (position_ >= source_.size()) return false;
      switch (source_[position_++]) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          unsigned value = 0;
          if (!HexQuad(&value)) return false;
          // Support-report identity fields are intentionally printable ASCII.
          // Preserve non-ASCII as a sentinel that the allowlist rejects.
          if (value <= 0x7f) {
            out->push_back(static_cast<char>(value));
          } else {
            out->push_back(static_cast<char>(0x80));
          }
          break;
        }
        default: return false;
      }
    }
    return false;
  }

  bool Integer(long long* out) {
    Space();
    const std::size_t begin = position_;
    if (position_ < source_.size() && source_[position_] == '-') ++position_;
    if (position_ >= source_.size()) return false;
    if (source_[position_] == '0') {
      ++position_;
      if (position_ < source_.size() && source_[position_] >= '0' &&
          source_[position_] <= '9') return false;
    } else {
      if (source_[position_] < '1' || source_[position_] > '9') return false;
      while (position_ < source_.size() && source_[position_] >= '0' &&
             source_[position_] <= '9') ++position_;
    }
    const auto parsed = std::from_chars(source_.data() + begin,
                                        source_.data() + position_, *out);
    return parsed.ec == std::errc{} &&
           parsed.ptr == source_.data() + position_;
  }

  bool Boolean(bool* out) {
    Space();
    if (source_.substr(position_, 4) == "true") {
      position_ += 4;
      *out = true;
      return true;
    }
    if (source_.substr(position_, 5) == "false") {
      position_ += 5;
      *out = false;
      return true;
    }
    return false;
  }

  bool SkipValue(std::size_t depth = 0) {
    if (depth > kMaximumJsonDepth) return false;
    Space();
    if (position_ >= source_.size()) return false;
    if (source_[position_] == '"') {
      std::string ignored;
      return String(&ignored);
    }
    if (source_[position_] == '{') {
      ++position_;
      Space();
      if (Consume('}')) return true;
      while (true) {
        std::string ignored;
        if (!String(&ignored)) return false;
        Space();
        if (!Consume(':') || !SkipValue(depth + 1)) return false;
        Space();
        if (Consume('}')) return true;
        if (!Consume(',')) return false;
      }
    }
    if (source_[position_] == '[') {
      ++position_;
      Space();
      if (Consume(']')) return true;
      while (true) {
        if (!SkipValue(depth + 1)) return false;
        Space();
        if (Consume(']')) return true;
        if (!Consume(',')) return false;
      }
    }
    if (source_.substr(position_, 4) == "true" ||
        source_.substr(position_, 4) == "null") {
      position_ += 4;
      return true;
    }
    if (source_.substr(position_, 5) == "false") {
      position_ += 5;
      return true;
    }
    return SkipNumber();
  }

  bool Finished() {
    Space();
    return position_ == source_.size();
  }

 private:
  void Space() {
    while (position_ < source_.size() &&
           (source_[position_] == ' ' || source_[position_] == '\t' ||
            source_[position_] == '\r' || source_[position_] == '\n')) {
      ++position_;
    }
  }

  bool Consume(char wanted) {
    if (position_ >= source_.size() || source_[position_] != wanted) return false;
    ++position_;
    return true;
  }

  bool HexQuad(unsigned* out) {
    if (source_.size() - position_ < 4) return false;
    unsigned value = 0;
    for (unsigned index = 0; index < 4; ++index) {
      const unsigned char character = source_[position_++];
      value <<= 4;
      if (character >= '0' && character <= '9') value += character - '0';
      else if (character >= 'a' && character <= 'f') value += character - 'a' + 10;
      else if (character >= 'A' && character <= 'F') value += character - 'A' + 10;
      else return false;
    }
    *out = value;
    return true;
  }

  bool SkipNumber() {
    const std::size_t begin = position_;
    if (position_ < source_.size() && source_[position_] == '-') ++position_;
    if (position_ >= source_.size()) return false;
    if (source_[position_] == '0') {
      ++position_;
    } else {
      if (source_[position_] < '1' || source_[position_] > '9') return false;
      while (position_ < source_.size() && source_[position_] >= '0' &&
             source_[position_] <= '9') ++position_;
    }
    if (position_ < source_.size() && source_[position_] == '.') {
      ++position_;
      const std::size_t digits = position_;
      while (position_ < source_.size() && source_[position_] >= '0' &&
             source_[position_] <= '9') ++position_;
      if (digits == position_) return false;
    }
    if (position_ < source_.size() &&
        (source_[position_] == 'e' || source_[position_] == 'E')) {
      ++position_;
      if (position_ < source_.size() &&
          (source_[position_] == '+' || source_[position_] == '-')) ++position_;
      const std::size_t digits = position_;
      while (position_ < source_.size() && source_[position_] >= '0' &&
             source_[position_] <= '9') ++position_;
      if (digits == position_) return false;
    }
    return position_ != begin;
  }

  std::string_view source_;
  std::size_t position_ = 0;
  bool first_member_ = true;
};

SourceStatus ReadBounded(const std::filesystem::path& path, std::string* bytes) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    return ec == std::errc::no_such_file_or_directory ? SourceStatus::Missing
                                                       : SourceStatus::Unreadable;
  }
  if (size > kMaximumSourceBytes) return SourceStatus::Invalid;
  std::ifstream input(path, std::ios::binary);
  if (!input) return SourceStatus::Unreadable;
  bytes->resize(static_cast<std::size_t>(size));
  input.read(bytes->data(), static_cast<std::streamsize>(bytes->size()));
  if (input.bad() || static_cast<std::size_t>(input.gcount()) != bytes->size())
    return SourceStatus::Unreadable;
  char extra = 0;
  if (input.get(extra)) return SourceStatus::Invalid;
  return SourceStatus::Available;
}

LaunchOutcome ReadLaunchOutcome(const std::filesystem::path& path) {
  LaunchOutcome result;
  std::string bytes;
  result.status = ReadBounded(path, &bytes);
  if (result.status != SourceStatus::Available) return result;

  JsonReader reader(bytes);
  if (!reader.BeginObject()) {
    result.status = SourceStatus::Invalid;
    return result;
  }
  bool saw_tool = false;
  bool saw_schema = false;
  bool saw_exit = false;
  bool saw_signalled = false;
  while (true) {
    std::string key;
    bool done = false;
    if (!reader.NextMember(&key, &done)) {
      result.status = SourceStatus::Invalid;
      return result;
    }
    if (done) break;
    if (key == "tool") {
      if (saw_tool || !reader.String(&result.tool)) {
        result.status = SourceStatus::Invalid;
        return result;
      }
      saw_tool = true;
    } else if (key == "schema_version") {
      long long value = 0;
      if (saw_schema || !reader.Integer(&value) || value < 0 ||
          value > std::numeric_limits<std::uint32_t>::max()) {
        result.status = SourceStatus::Invalid;
        return result;
      }
      result.schema_version = static_cast<std::uint32_t>(value);
      saw_schema = true;
    } else if (key == "exit_status") {
      long long value = 0;
      if (saw_exit || !reader.Integer(&value) || value < 0 || value > 255) {
        result.status = SourceStatus::Invalid;
        return result;
      }
      result.exit_status = static_cast<int>(value);
      saw_exit = true;
    } else if (key == "signalled") {
      if (saw_signalled || !reader.Boolean(&result.signalled)) {
        result.status = SourceStatus::Invalid;
        return result;
      }
      saw_signalled = true;
    } else if (!reader.SkipValue()) {
      result.status = SourceStatus::Invalid;
      return result;
    }
  }
  if (!reader.Finished() || !saw_tool || !saw_schema || !saw_exit ||
      !saw_signalled || result.tool != "thps_p8_launch" ||
      (result.schema_version != 1 && result.schema_version != 2) ||
      result.signalled != (result.exit_status > 128)) {
    result.status = SourceStatus::Invalid;
  }
  return result;
}

std::optional<std::string> KnownScalar(
    const settings_transaction::Values& values, std::string_view stable_id) {
  const auto value = values.find(stable_id);
  if (value == values.end()) return std::nullopt;
  return setting_schema::NormalizeCurrentLauncherScalar(stable_id, value->second);
}

std::string RenderReport(const ResolvedProgramVersion& build,
                         const std::array<LaunchOutcome, 5>& launches,
                         const settings_transaction::Values& requested,
                         const settings_transaction::Values& effective,
                         const SupportDumpProbeResult& dump_probe,
                         const runtime_graphics::ReadResult& graphics,
                         const GraphicsPreflightSummary& preflight) {
  const LaunchOutcome& launch = launches.front();
  std::ostringstream out;
  out << "{\n"
      << "  \"schema_version\": " << kSupportReportSchemaVersion << ",\n"
      << "  \"product\": \"Tony Hawk's Project 8 Recomp\",\n"
      << "  \"build\": {\n"
      << "    \"status\": "
      << JsonString(ProgramVersionStatusName(build.status()));
  if (build.status() == ProgramVersionStatus::Available) {
    out << ",\n    \"build_id\": " << JsonString(build.build_id());
    if (build.program_build_id()) {
      out << ",\n    \"program_build_id\": "
          << JsonString(*build.program_build_id());
    }
    if (build.workspace_rev()) {
      out << ",\n    \"workspace_rev\": " << JsonString(*build.workspace_rev());
    }
    if (build.sdk_rev()) {
      out << ",\n    \"sdk_rev\": " << JsonString(*build.sdk_rev());
    }
    if (build.toolchain()) {
      out << ",\n    \"toolchain\": " << JsonString(*build.toolchain());
    }
  }
  out << "\n  },\n"
      << "  \"dump_verdict\": {\"status\": \""
      << (dump_probe.available() ? "available" : "unavailable") << '"';
  if (const auto verdict = dump_probe.verdict()) {
    out << ", \"verdict\": " << JsonString(SupportDumpVerdictName(*verdict));
  }
  out << "},\n"
      << "  \"backend_gpu\": {\"status\": \""
      << runtime_graphics::SourceStatusName(graphics.status) << '"';
  if (graphics.status == runtime_graphics::SourceStatus::Available &&
      graphics.snapshot) {
    const auto& snapshot = *graphics.snapshot;
    out << ", \"source\": \"last_successfully_published_setup\""
        << ", \"backend\": \""
        << runtime_graphics::BackendName(snapshot.backend) << '"'
        << ", \"vulkan_vendor_id\": " << snapshot.vulkan_vendor_id
        << ", \"vulkan_device_id\": " << snapshot.vulkan_device_id
        << ", \"vulkan_driver_id\": ";
    if (snapshot.vulkan_driver_id) out << *snapshot.vulkan_driver_id;
    else out << "null";
    out << ", \"vulkan_driver_version_raw\": "
        << snapshot.vulkan_driver_version_raw
        << ", \"vulkan_api_version_packed\": "
        << snapshot.vulkan_api_version_packed;
  }
  out << "},\n"
      << "  \"graphics_preflight\": {\"status\": \""
      << (preflight.status == GraphicsPreflightSummary::Status::Passed   ? "passed"
          : preflight.status == GraphicsPreflightSummary::Status::Failed ? "failed"
                                                                         : "not_run")
      << '"';
  if (preflight.status != GraphicsPreflightSummary::Status::NotRun) {
    if (preflight.device) {
      out << ", \"vulkan_vendor_id\": " << preflight.vendor_id
          << ", \"vulkan_device_id\": " << preflight.device_id
          << ", \"vulkan_driver_version_raw\": " << preflight.driver_version
          << ", \"vulkan_api_version_packed\": " << preflight.api_version;
    }
    out << ", \"missing\": [";
    for (std::size_t i = 0; i < preflight.missing.size(); ++i)
      out << (i ? ", " : "") << JsonString(preflight.missing[i]);
    out << ']';
  }
  out << "},\n"
      << "  \"last_launch\": {\n"
      << "    \"status\": " << JsonString(StatusName(launch.status));
  if (launch.status == SourceStatus::Available) {
    out << ",\n    \"tool\": " << JsonString(launch.tool)
        << ",\n    \"schema_version\": " << launch.schema_version
        << ",\n    \"exit_status\": " << launch.exit_status
        << ",\n    \"signalled\": " << (launch.signalled ? "true" : "false");
  }
  out << "\n  },\n"
      << "  \"recent_log\": [";
  bool first_launch = true;
  for (const LaunchOutcome& recent : launches) {
    if (recent.status == SourceStatus::Missing) continue;
    if (!first_launch) out << ',';
    first_launch = false;
    out << "\n    {\"status\": " << JsonString(StatusName(recent.status));
    if (recent.status == SourceStatus::Available) {
      out << ", \"exit_status\": " << recent.exit_status
          << ", \"signalled\": "
          << (recent.signalled ? "true" : "false");
    }
    out << '}';
  }
  out << (first_launch ? "]" : "\n  ]") << ",\n"
      << "  \"settings\": [";
  bool first = true;
  for (const setting_schema::SettingDefinition& definition :
       setting_schema::CurrentLauncherSettings()) {
    if (!first) out << ',';
    first = false;
    const auto requested_value = KnownScalar(requested, definition.stable_id);
    const auto effective_value = KnownScalar(effective, definition.stable_id);
    out << "\n    {\"id\": " << JsonString(definition.stable_id)
        << ", \"requested\": ";
    if (requested_value) out << JsonString(*requested_value);
    else out << "null";
    out << ", \"effective\": ";
    if (effective_value) out << JsonString(*effective_value);
    else out << "null";
    out << '}';
  }
  out << "\n  ],\n"
      << "  \"omissions\": [\n";
  constexpr std::array<std::string_view, 3> kOmissions = {
      "mod_manifest", "screenshot", "crash_breadcrumb"};
  for (std::size_t index = 0; index < kOmissions.size(); ++index) {
    out << "    {\"id\": " << JsonString(kOmissions[index])
        << ", \"reason\": \"not_collected\"}"
        << (index + 1 == kOmissions.size() ? "\n" : ",\n");
  }
  out << "  ]\n}\n";
  return out.str();
}

std::filesystem::path TemporarySibling(const std::filesystem::path& file) {
  static std::atomic<unsigned long long> sequence{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  return file.parent_path() /
         (".report.json.tmp." + std::to_string(ticks) + "." +
          std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
}

bool HasLinkOrReparseComponent(const std::filesystem::path& path,
                               std::string* error) {
  std::filesystem::path current = path.root_path();
  for (const auto& component : path.relative_path()) {
    current /= component;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(current, ec);
    if (ec == std::errc::no_such_file_or_directory) continue;
    if (ec) {
      *error = "could not inspect support report directory";
      return true;
    }
    if (status.type() == std::filesystem::file_type::not_found) continue;
    if (std::filesystem::is_symlink(status)) {
      *error = "support report directory contains a link";
      return true;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(current.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
      *error = "support report directory contains an unreadable or reparse component";
      return true;
    }
#endif
  }
  return false;
}

#ifdef _WIN32
bool WriteAndReplace(const std::filesystem::path& temporary,
                     const std::filesystem::path& destination,
                     std::string_view bytes, std::string* error) {
  HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = "could not create temporary support report";
    return false;
  }
  DWORD written = 0;
  const bool wrote = bytes.size() <= std::numeric_limits<DWORD>::max() &&
      WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written,
                nullptr) && written == bytes.size();
  const bool flushed = wrote && FlushFileBuffers(file);
  CloseHandle(file);
  if (!flushed) {
    *error = "could not flush support report";
    DeleteFileW(temporary.c_str());
    return false;
  }
  if (HasLinkOrReparseComponent(destination.parent_path(), error)) {
    DeleteFileW(temporary.c_str());
    return false;
  }
  if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    *error = "could not publish support report";
    DeleteFileW(temporary.c_str());
    return false;
  }
  return true;
}
#else
bool WriteAndReplace(const std::filesystem::path& temporary,
                     const std::filesystem::path& destination,
                     std::string_view bytes, std::string* error) {
  const int file = ::open(temporary.c_str(),
                          O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (file < 0) {
    *error = "could not create temporary support report: " +
             std::string(std::strerror(errno));
    return false;
  }
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t written = ::write(file, bytes.data() + offset,
                                    bytes.size() - offset);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) {
      *error = "could not write support report: " +
               std::string(std::strerror(errno));
      ::close(file);
      ::unlink(temporary.c_str());
      return false;
    }
    offset += static_cast<std::size_t>(written);
  }
  const bool flushed = ::fsync(file) == 0;
  const bool closed = ::close(file) == 0;
  if (!flushed || !closed) {
    *error = "could not flush support report";
    ::unlink(temporary.c_str());
    return false;
  }
  if (HasLinkOrReparseComponent(destination.parent_path(), error)) {
    ::unlink(temporary.c_str());
    return false;
  }
  if (::rename(temporary.c_str(), destination.c_str()) != 0) {
    *error = "could not publish support report: " +
             std::string(std::strerror(errno));
    ::unlink(temporary.c_str());
    return false;
  }
  const int directory = ::open(destination.parent_path().c_str(),
                               O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory < 0 || ::fsync(directory) != 0) {
    if (directory >= 0) ::close(directory);
    *error = "support report was written but its directory could not be flushed";
    return false;
  }
  ::close(directory);
  return true;
}
#endif

}  // namespace

LastLaunchDisposition ReadLastLaunchDisposition(
    const ResolvedProfilePaths& paths) {
  const LaunchOutcome launch = ReadLaunchOutcome(paths.launch_breadcrumb());
  if (launch.status != SourceStatus::Available || launch.exit_status == 0)
    return LastLaunchDisposition::None;
  return launch.signalled ? LastLaunchDisposition::Signalled
                          : LastLaunchDisposition::Failed;
}

SupportReportPreview BuildSupportReportPreview(
    const ResolvedProfilePaths& paths,
    const settings_transaction::Snapshot& settings,
    const SupportDumpProbeResult& dump_probe,
    const GraphicsPreflightSummary& graphics_preflight) {
  std::array<LaunchOutcome, 5> launches;
  for (std::size_t generation = 0; generation < launches.size(); ++generation) {
    std::filesystem::path breadcrumb = paths.launch_breadcrumb();
    if (generation != 0) breadcrumb += "." + std::to_string(generation);
    launches[generation] = ReadLaunchOutcome(breadcrumb);
  }
  const runtime_graphics::ReadResult graphics =
      runtime_graphics::Read(paths.runtime_graphics_record());
  return SupportReportPreview(
      RenderReport(paths.program_version(), launches, settings.requested,
                   settings.effective, dump_probe, graphics, graphics_preflight),
      dump_probe);
}

SupportExportResult ExportSupportReport(const ResolvedProfilePaths& paths,
                                        const SupportReportPreview& preview) {
  SupportExportResult result;
  if (!preview.exportable()) {
    result.error = "support report preview is not exportable";
    return result;
  }

  const std::filesystem::path destination =
      paths.diagnostics_root() / result.relative_output;

  if (HasLinkOrReparseComponent(destination.parent_path(), &result.error))
    return result;
  std::error_code ec;
  std::filesystem::create_directories(destination.parent_path(), ec);
  if (ec) {
    result.error = "could not create support report directory: " + ec.message();
    return result;
  }
  if (HasLinkOrReparseComponent(destination.parent_path(), &result.error))
    return result;
  const std::filesystem::path temporary = TemporarySibling(destination);
  if (!WriteAndReplace(temporary, destination, preview.bytes(), &result.error))
    return result;
  // WriteAndReplace performs its own no-follow exclusive temporary creation.
  // Recheck the fixed parent after publication so a discovered replacement is
  // reported instead of being presented as a contained successful export.
  if (HasLinkOrReparseComponent(destination.parent_path(), &result.error))
    return result;
  result.ok = true;
  return result;
}

}  // namespace thps
