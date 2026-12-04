#include "program_version.h"

#include <cstddef>
#include <fstream>
#include <system_error>
#include <utility>

namespace thps {
namespace {

constexpr std::size_t kMaximumSourceBytes = 64 * 1024;
constexpr std::size_t kMaximumJsonDepth = 32;
constexpr std::size_t kMaximumIdentityBytes = 128;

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
          // Program identity fields are printable ASCII. Preserve non-ASCII as
          // a sentinel so the allowlist below rejects it.
          out->push_back(value <= 0x7f ? static_cast<char>(value)
                                      : static_cast<char>(0x80));
          break;
        }
        default: return false;
      }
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

ProgramVersionStatus ReadBounded(const std::filesystem::path& path,
                                 std::string* bytes) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    return ec == std::errc::no_such_file_or_directory
               ? ProgramVersionStatus::Missing
               : ProgramVersionStatus::Unreadable;
  }
  if (size > kMaximumSourceBytes) return ProgramVersionStatus::Invalid;
  std::ifstream input(path, std::ios::binary);
  if (!input) return ProgramVersionStatus::Unreadable;
  bytes->resize(static_cast<std::size_t>(size));
  input.read(bytes->data(), static_cast<std::streamsize>(bytes->size()));
  if (input.bad() || static_cast<std::size_t>(input.gcount()) != bytes->size())
    return ProgramVersionStatus::Unreadable;
  char extra = 0;
  if (input.get(extra)) return ProgramVersionStatus::Invalid;
  return ProgramVersionStatus::Available;
}

bool SafeIdentifier(std::string_view value) {
  if (value.empty() || value.size() > kMaximumIdentityBytes) return false;
  for (const unsigned char character : value) {
    const bool safe = (character >= 'a' && character <= 'z') ||
                      (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') ||
                      character == '.' || character == '_' ||
                      character == '+' || character == '-';
    if (!safe) return false;
  }
  return true;
}

bool SafeToolchain(std::string_view value) {
  return value == "portable-build (ubuntu 24.04, clang-20)";
}

}  // namespace

std::string_view ProgramVersionStatusName(ProgramVersionStatus status) noexcept {
  switch (status) {
    case ProgramVersionStatus::Available: return "available";
    case ProgramVersionStatus::Missing: return "missing";
    case ProgramVersionStatus::Unreadable: return "unreadable";
    case ProgramVersionStatus::Invalid: return "invalid";
  }
  return "invalid";
}

ResolvedProgramVersion::ResolvedProgramVersion(
    ProgramVersionStatus status, std::string build_id,
    std::optional<std::string> program_build_id,
    std::optional<std::string> workspace_rev,
    std::optional<std::string> sdk_rev,
    std::optional<std::string> toolchain,
    std::optional<std::string> product_version)
    : status_(status),
      version_id_(program_build_id.value_or(build_id)),
      build_id_(std::move(build_id)),
      program_build_id_(std::move(program_build_id)),
      workspace_rev_(std::move(workspace_rev)),
      sdk_rev_(std::move(sdk_rev)),
      toolchain_(std::move(toolchain)),
      product_version_(std::move(product_version)) {}

ResolvedProgramVersion ResolvedProgramVersion::Capture(
    const std::filesystem::path& program_root) {
  ProgramVersionStatus status;
  std::string bytes;
  status = ReadBounded(program_root / "build-id.json", &bytes);
  if (status != ProgramVersionStatus::Available) {
    return {status, {}, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
  }

  std::string build_id;
  std::optional<std::string> program_build_id;
  std::optional<std::string> workspace_rev;
  std::optional<std::string> sdk_rev;
  std::optional<std::string> toolchain;
  std::optional<std::string> product_version;
  JsonReader reader(bytes);
  if (!reader.BeginObject()) {
    return {ProgramVersionStatus::Invalid, {}, std::nullopt, std::nullopt,
            std::nullopt, std::nullopt};
  }
  bool saw_build_id = false;
  bool saw_program_build_id = false;
  bool saw_workspace_rev = false;
  bool saw_sdk_rev = false;
  bool saw_toolchain = false;
  bool saw_product_version = false;
  while (true) {
    std::string key;
    bool done = false;
    if (!reader.NextMember(&key, &done)) {
      status = ProgramVersionStatus::Invalid;
      break;
    }
    if (done) break;
    if (key == "build_id") {
      if (saw_build_id || !reader.String(&build_id)) {
        status = ProgramVersionStatus::Invalid;
        break;
      }
      saw_build_id = true;
    } else if (key == "program_build_id") {
      std::string value;
      if (saw_program_build_id || !reader.String(&value)) {
        status = ProgramVersionStatus::Invalid;
        break;
      }
      program_build_id = std::move(value);
      saw_program_build_id = true;
    } else if (key == "product_version") {
      std::string value;
      if (saw_product_version || !reader.String(&value)) {
        status = ProgramVersionStatus::Invalid;
        break;
      }
      product_version = std::move(value);
      saw_product_version = true;
    } else if (key == "workspace_rev" || key == "sdk_rev" ||
               key == "toolchain") {
      bool* seen = key == "workspace_rev" ? &saw_workspace_rev
                   : key == "sdk_rev" ? &saw_sdk_rev
                                        : &saw_toolchain;
      std::optional<std::string>* destination =
          key == "workspace_rev" ? &workspace_rev
          : key == "sdk_rev" ? &sdk_rev
                               : &toolchain;
      std::string value;
      if (*seen || !reader.String(&value)) {
        status = ProgramVersionStatus::Invalid;
        break;
      }
      *destination = std::move(value);
      *seen = true;
    } else if (!reader.SkipValue()) {
      status = ProgramVersionStatus::Invalid;
      break;
    }
  }
  if (status == ProgramVersionStatus::Available &&
      (!reader.Finished() || !saw_build_id || !SafeIdentifier(build_id) ||
       (program_build_id && !SafeIdentifier(*program_build_id)) ||
       (workspace_rev && !SafeIdentifier(*workspace_rev)) ||
       (sdk_rev && !SafeIdentifier(*sdk_rev)) ||
       (toolchain && !SafeToolchain(*toolchain)) ||
       (product_version && !SafeIdentifier(*product_version)))) {
    status = ProgramVersionStatus::Invalid;
  }
  if (status == ProgramVersionStatus::Invalid) {
    return {status, {}, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
  }
  return {status, std::move(build_id), std::move(program_build_id),
          std::move(workspace_rev), std::move(sdk_rev), std::move(toolchain),
          std::move(product_version)};
}

}  // namespace thps
