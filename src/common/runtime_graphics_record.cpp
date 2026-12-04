#include "runtime_graphics_record.h"

#include <charconv>
#include <cerrno>
#include <limits>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <aclapi.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace thps::runtime_graphics {
namespace {

constexpr std::string_view kPrefix =
    "{\"tool\":\"thps_p8\",\"schema_version\":1,\"backend\":\"vulkan\",";
constexpr std::string_view kVendor = "\"vulkan_vendor_id\":";
constexpr std::string_view kDevice = ",\"vulkan_device_id\":";
constexpr std::string_view kDriver = ",\"vulkan_driver_id\":";
constexpr std::string_view kDriverVersion =
    ",\"vulkan_driver_version_raw\":";
constexpr std::string_view kApiVersion =
    ",\"vulkan_api_version_packed\":";
constexpr std::string_view kSuffix = "}\n";

bool Take(std::string_view* input, std::string_view literal) {
  if (!input->starts_with(literal)) return false;
  input->remove_prefix(literal.size());
  return true;
}

bool TakeUnsigned(std::string_view* input, std::uint32_t* value) {
  if (input->empty() || input->front() < '0' || input->front() > '9')
    return false;
  const char* begin = input->data();
  const char* end = begin;
  while (end != input->data() + input->size() && *end >= '0' && *end <= '9')
    ++end;
  if (end - begin > 1 && *begin == '0') return false;
  const auto parsed = std::from_chars(begin, end, *value);
  if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
  input->remove_prefix(static_cast<std::size_t>(end - begin));
  return true;
}

bool TakeOptionalUnsigned(std::string_view* input,
                          std::optional<std::uint32_t>* value) {
  if (Take(input, "null")) {
    value->reset();
    return true;
  }
  std::uint32_t parsed = 0;
  if (!TakeUnsigned(input, &parsed)) return false;
  *value = parsed;
  return true;
}

std::optional<Snapshot> Parse(std::string_view bytes) {
  std::uint32_t vendor = 0;
  std::uint32_t device = 0;
  std::optional<std::uint32_t> driver;
  std::uint32_t driver_version = 0;
  std::uint32_t api_version = 0;
  if (!Take(&bytes, kPrefix) || !Take(&bytes, kVendor) ||
      !TakeUnsigned(&bytes, &vendor) ||
      !Take(&bytes, kDevice) ||
      !TakeUnsigned(&bytes, &device) ||
      !Take(&bytes, kDriver) ||
      !TakeOptionalUnsigned(&bytes, &driver) ||
      !Take(&bytes, kDriverVersion) ||
      !TakeUnsigned(&bytes, &driver_version) ||
      !Take(&bytes, kApiVersion) ||
      !TakeUnsigned(&bytes, &api_version) || bytes != kSuffix) {
    return std::nullopt;
  }
  return Snapshot(Backend::Vulkan, vendor, device, driver, driver_version,
                  api_version);
}

std::optional<std::filesystem::path> AbsoluteNormalized(
    const std::filesystem::path& path) {
  if (path.empty() || path.filename().empty()) return std::nullopt;
  std::error_code ec;
  auto absolute = std::filesystem::absolute(path, ec).lexically_normal();
  if (ec || absolute.empty() || absolute.filename().empty()) return std::nullopt;
  for (const auto& component : absolute.relative_path()) {
    if (component == "." || component == "..") return std::nullopt;
  }
  return absolute;
}

#ifdef _WIN32

class Handle final {
 public:
  Handle() = default;
  explicit Handle(HANDLE value) : value_(value) {}
  ~Handle() { reset(); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  Handle(Handle&& other) noexcept
      : value_(std::exchange(other.value_, INVALID_HANDLE_VALUE)) {}
  Handle& operator=(Handle&& other) noexcept {
    if (this != &other) {
      reset();
      value_ = std::exchange(other.value_, INVALID_HANDLE_VALUE);
    }
    return *this;
  }
  HANDLE get() const { return value_; }
  explicit operator bool() const { return value_ != INVALID_HANDLE_VALUE; }
  void reset(HANDLE value = INVALID_HANDLE_VALUE) {
    if (*this) CloseHandle(value_);
    value_ = value;
  }

 private:
  HANDLE value_ = INVALID_HANDLE_VALUE;
};

class PrivateSecurity final {
 public:
  PrivateSecurity() {
    Handle token;
    HANDLE raw_token = INVALID_HANDLE_VALUE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token)) return;
    token.reset(raw_token);
    DWORD bytes = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
    if (!bytes || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return;
    token_user_.resize(bytes);
    if (!GetTokenInformation(token.get(), TokenUser, token_user_.data(), bytes,
                             &bytes)) {
      return;
    }
    const auto* user = reinterpret_cast<const TOKEN_USER*>(token_user_.data());
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = GENERIC_ALL;
    access.grfAccessMode = SET_ACCESS;
    access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = static_cast<LPWSTR>(user->User.Sid);
    if (SetEntriesInAclW(1, &access, nullptr, &acl_) != ERROR_SUCCESS) return;
    if (!InitializeSecurityDescriptor(&descriptor_, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&descriptor_, TRUE, acl_, FALSE) ||
        !SetSecurityDescriptorControl(&descriptor_, SE_DACL_PROTECTED,
                                      SE_DACL_PROTECTED)) {
      return;
    }
    attributes_.nLength = sizeof(attributes_);
    attributes_.lpSecurityDescriptor = &descriptor_;
    valid_ = true;
  }
  ~PrivateSecurity() {
    if (acl_) LocalFree(acl_);
  }
  SECURITY_ATTRIBUTES* get() { return valid_ ? &attributes_ : nullptr; }
  bool valid() const { return valid_; }

 private:
  std::vector<unsigned char> token_user_;
  PACL acl_ = nullptr;
  SECURITY_DESCRIPTOR descriptor_{};
  SECURITY_ATTRIBUTES attributes_{};
  bool valid_ = false;
};

bool MissingError(DWORD error) {
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool PinParentDirectories(const std::filesystem::path& absolute,
                          bool create,
                          PrivateSecurity* security,
                          std::vector<Handle>* handles,
                          bool* missing) {
  std::filesystem::path current = absolute.root_path();
  for (const auto& component : absolute.parent_path().relative_path()) {
    current /= component;
    HANDLE raw = CreateFileW(
        current.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE && create && MissingError(GetLastError())) {
      if (!security || !security->valid() ||
          (!CreateDirectoryW(current.c_str(), security->get()) &&
           GetLastError() != ERROR_ALREADY_EXISTS)) {
        return false;
      }
      raw = CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                        nullptr);
    }
    if (raw == INVALID_HANDLE_VALUE) {
      if (missing && MissingError(GetLastError())) *missing = true;
      return false;
    }
    Handle handle(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle.get(), &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
      return false;
    }
    handles->push_back(std::move(handle));
  }
  return true;
}

bool SameFile(const BY_HANDLE_FILE_INFORMATION& before,
              const BY_HANDLE_FILE_INFORMATION& after) {
  return before.dwVolumeSerialNumber == after.dwVolumeSerialNumber &&
         before.nFileIndexHigh == after.nFileIndexHigh &&
         before.nFileIndexLow == after.nFileIndexLow &&
         before.nFileSizeHigh == after.nFileSizeHigh &&
         before.nFileSizeLow == after.nFileSizeLow &&
         before.ftLastWriteTime.dwHighDateTime ==
             after.ftLastWriteTime.dwHighDateTime &&
         before.ftLastWriteTime.dwLowDateTime ==
             after.ftLastWriteTime.dwLowDateTime;
}

bool WriteAndReplace(const std::filesystem::path& destination,
                     std::string_view bytes) {
  PrivateSecurity security;
  if (!security.valid()) return false;
  std::vector<Handle> parents;
  bool missing = false;
  if (!PinParentDirectories(destination, true, &security, &parents, &missing))
    return false;
  const DWORD destination_attributes = GetFileAttributesW(destination.c_str());
  if (destination_attributes != INVALID_FILE_ATTRIBUTES &&
      ((destination_attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
       (destination_attributes & FILE_ATTRIBUTE_DIRECTORY))) {
    return false;
  }
  const auto temporary = destination.parent_path() /
      (L"." + destination.filename().wstring() + L".tmp." +
       std::to_wstring(GetCurrentProcessId()));
  const DWORD temporary_attributes = GetFileAttributesW(temporary.c_str());
  if (temporary_attributes != INVALID_FILE_ATTRIBUTES &&
      (temporary_attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    return false;
  }
  DeleteFileW(temporary.c_str());
  Handle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, security.get(),
                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!file) return false;
  DWORD written = 0;
  const bool wrote = bytes.size() <= std::numeric_limits<DWORD>::max() &&
      WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()),
                &written, nullptr) && written == bytes.size() &&
      FlushFileBuffers(file.get());
  file.reset();
  if (!wrote || !MoveFileExW(temporary.c_str(), destination.c_str(),
                             MOVEFILE_REPLACE_EXISTING |
                                 MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temporary.c_str());
    return false;
  }
  return true;
}

ReadResult ReadOpened(const std::filesystem::path& source) {
  ReadResult result;
  std::vector<Handle> parents;
  bool missing = false;
  if (!PinParentDirectories(source, false, nullptr, &parents, &missing)) {
    result.status = missing ? SourceStatus::Missing : SourceStatus::Unreadable;
    return result;
  }
  Handle file(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!file) {
    result.status = MissingError(GetLastError()) ? SourceStatus::Missing
                                                : SourceStatus::Unreadable;
    return result;
  }
  BY_HANDLE_FILE_INFORMATION before{};
  if (GetFileType(file.get()) != FILE_TYPE_DISK ||
      !GetFileInformationByHandle(file.get(), &before) ||
      (before.dwFileAttributes &
       (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
    result.status = SourceStatus::Unreadable;
    return result;
  }
  if (before.nFileSizeHigh != 0 || before.nFileSizeLow == 0 ||
      before.nFileSizeLow > kMaximumRecordBytes) {
    result.status = SourceStatus::Invalid;
    return result;
  }
  std::string bytes(before.nFileSizeLow, '\0');
  DWORD read = 0;
  if (!ReadFile(file.get(), bytes.data(), before.nFileSizeLow, &read, nullptr) ||
      read != before.nFileSizeLow) {
    result.status = SourceStatus::Unreadable;
    return result;
  }
  char extra = 0;
  DWORD extra_read = 0;
  if (!ReadFile(file.get(), &extra, 1, &extra_read, nullptr)) {
    result.status = SourceStatus::Unreadable;
    return result;
  }
  BY_HANDLE_FILE_INFORMATION after{};
  if (extra_read != 0 || !GetFileInformationByHandle(file.get(), &after) ||
      !SameFile(before, after)) {
    result.status = SourceStatus::Invalid;
    return result;
  }
  result.snapshot = Parse(bytes);
  result.status = result.snapshot ? SourceStatus::Available
                                  : SourceStatus::Invalid;
  return result;
}

#else

class FileDescriptor final {
 public:
  FileDescriptor() = default;
  explicit FileDescriptor(int value) : value_(value) {}
  ~FileDescriptor() { reset(); }
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;
  FileDescriptor(FileDescriptor&& other) noexcept
      : value_(std::exchange(other.value_, -1)) {}
  FileDescriptor& operator=(FileDescriptor&& other) noexcept {
    if (this != &other) {
      reset();
      value_ = std::exchange(other.value_, -1);
    }
    return *this;
  }
  int get() const { return value_; }
  explicit operator bool() const { return value_ >= 0; }
  void reset(int value = -1) {
    if (*this) ::close(value_);
    value_ = value;
  }

 private:
  int value_ = -1;
};

bool MissingErrno(int error) { return error == ENOENT; }

FileDescriptor OpenParentDirectory(const std::filesystem::path& absolute,
                                   bool create,
                                   bool* missing) {
  FileDescriptor directory(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (!directory) return {};
  for (const auto& component : absolute.parent_path().relative_path()) {
    int next = ::openat(directory.get(), component.c_str(),
                        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (next < 0 && create && errno == ENOENT) {
      if (::mkdirat(directory.get(), component.c_str(), 0700) != 0 &&
          errno != EEXIST) {
        return {};
      }
      next = ::openat(directory.get(), component.c_str(),
                      O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    }
    if (next < 0) {
      if (missing && MissingErrno(errno)) *missing = true;
      return {};
    }
    directory.reset(next);
  }
  return directory;
}

bool SameFile(const struct stat& before, const struct stat& after) {
  if (before.st_dev != after.st_dev || before.st_ino != after.st_ino ||
      before.st_size != after.st_size) {
    return false;
  }
#ifdef __APPLE__
  return before.st_mtimespec.tv_sec == after.st_mtimespec.tv_sec &&
         before.st_mtimespec.tv_nsec == after.st_mtimespec.tv_nsec &&
         before.st_ctimespec.tv_sec == after.st_ctimespec.tv_sec &&
         before.st_ctimespec.tv_nsec == after.st_ctimespec.tv_nsec;
#else
  return before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
         before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
         before.st_ctim.tv_sec == after.st_ctim.tv_sec &&
         before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
#endif
}

bool WriteAndReplace(const std::filesystem::path& destination,
                     std::string_view bytes) {
  bool missing = false;
  FileDescriptor directory = OpenParentDirectory(destination, true, &missing);
  if (!directory) return false;
  struct stat destination_info{};
  if (::fstatat(directory.get(), destination.filename().c_str(),
                &destination_info, AT_SYMLINK_NOFOLLOW) == 0) {
    if (!S_ISREG(destination_info.st_mode)) return false;
  } else if (errno != ENOENT) {
    return false;
  }
  const std::string temporary = "." + destination.filename().string() +
      ".tmp." + std::to_string(static_cast<unsigned long long>(::getpid()));
  struct stat temporary_info{};
  if (::fstatat(directory.get(), temporary.c_str(), &temporary_info,
                AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(temporary_info.st_mode)) {
    return false;
  }
  (void)::unlinkat(directory.get(), temporary.c_str(), 0);
  FileDescriptor file(::openat(directory.get(), temporary.c_str(),
                               O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC |
                                   O_NOFOLLOW,
                               0600));
  if (!file) return false;
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t wrote =
        ::write(file.get(), bytes.data() + offset, bytes.size() - offset);
    if (wrote < 0 && errno == EINTR) continue;
    if (wrote <= 0) break;
    offset += static_cast<std::size_t>(wrote);
  }
  if (offset != bytes.size() || ::fsync(file.get()) != 0) {
    file.reset();
    (void)::unlinkat(directory.get(), temporary.c_str(), 0);
    return false;
  }
  file.reset();
  if (::renameat(directory.get(), temporary.c_str(), directory.get(),
                 destination.filename().c_str()) != 0) {
    (void)::unlinkat(directory.get(), temporary.c_str(), 0);
    return false;
  }
  return ::fsync(directory.get()) == 0;
}

ReadResult ReadOpened(const std::filesystem::path& source) {
  ReadResult result;
  bool missing = false;
  FileDescriptor directory = OpenParentDirectory(source, false, &missing);
  if (!directory) {
    result.status = missing ? SourceStatus::Missing : SourceStatus::Unreadable;
    return result;
  }
  FileDescriptor file(::openat(directory.get(), source.filename().c_str(),
                               O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
  if (!file) {
    result.status = MissingErrno(errno) ? SourceStatus::Missing
                                       : SourceStatus::Unreadable;
    return result;
  }
  struct stat before{};
  if (::fstat(file.get(), &before) != 0 || !S_ISREG(before.st_mode)) {
    result.status = SourceStatus::Unreadable;
    return result;
  }
  if (before.st_size <= 0 ||
      static_cast<std::uintmax_t>(before.st_size) > kMaximumRecordBytes) {
    result.status = SourceStatus::Invalid;
    return result;
  }
  std::string bytes(static_cast<std::size_t>(before.st_size), '\0');
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t read =
        ::read(file.get(), bytes.data() + offset, bytes.size() - offset);
    if (read < 0 && errno == EINTR) continue;
    if (read <= 0) break;
    offset += static_cast<std::size_t>(read);
  }
  if (offset != bytes.size()) {
    result.status = SourceStatus::Unreadable;
    return result;
  }
  char extra = 0;
  ssize_t extra_read = -1;
  do {
    extra_read = ::read(file.get(), &extra, 1);
  } while (extra_read < 0 && errno == EINTR);
  struct stat after{};
  if (extra_read < 0 || extra_read > 0 || ::fstat(file.get(), &after) != 0 ||
      !SameFile(before, after)) {
    result.status = SourceStatus::Invalid;
    return result;
  }
  result.snapshot = Parse(bytes);
  result.status = result.snapshot ? SourceStatus::Available
                                  : SourceStatus::Invalid;
  return result;
}

#endif

}  // namespace

std::string_view BackendName(Backend backend) noexcept {
  switch (backend) {
    case Backend::Vulkan: return "vulkan";
  }
  return "unknown";
}

std::string_view SourceStatusName(SourceStatus status) noexcept {
  switch (status) {
    case SourceStatus::Available: return "available";
    case SourceStatus::Missing: return "missing";
    case SourceStatus::Unreadable: return "unreadable";
    case SourceStatus::Invalid: return "invalid";
  }
  return "invalid";
}

std::optional<Snapshot> CaptureActiveVulkan(
    const VulkanProperties* active_properties) noexcept {
  if (!active_properties) return std::nullopt;
  return Snapshot(Backend::Vulkan, active_properties->vendor_id,
                  active_properties->device_id, active_properties->driver_id,
                  active_properties->driver_version_raw,
                  active_properties->api_version_packed);
}

std::string Serialize(const Snapshot& snapshot) {
  if (snapshot.backend != Backend::Vulkan) return {};
  return std::string(kPrefix) + std::string(kVendor) +
         std::to_string(snapshot.vulkan_vendor_id) + std::string(kDevice) +
         std::to_string(snapshot.vulkan_device_id) + std::string(kDriver) +
         (snapshot.vulkan_driver_id
              ? std::to_string(*snapshot.vulkan_driver_id)
              : std::string("null")) +
         std::string(kDriverVersion) +
         std::to_string(snapshot.vulkan_driver_version_raw) +
         std::string(kApiVersion) +
         std::to_string(snapshot.vulkan_api_version_packed) +
         std::string(kSuffix);
}

bool Publish(const std::filesystem::path& destination,
             const Snapshot& snapshot) noexcept {
  try {
    const auto absolute = AbsoluteNormalized(destination);
    const std::string bytes = Serialize(snapshot);
    if (!absolute || bytes.empty() || bytes.size() > kMaximumRecordBytes)
      return false;
    return WriteAndReplace(*absolute, bytes);
  } catch (...) {
    return false;
  }
}

ReadResult Read(const std::filesystem::path& source) noexcept {
  try {
    const auto absolute = AbsoluteNormalized(source);
    if (!absolute) return {SourceStatus::Unreadable, std::nullopt};
    return ReadOpened(*absolute);
  } catch (...) {
    return {SourceStatus::Unreadable, std::nullopt};
  }
}

}  // namespace thps::runtime_graphics
