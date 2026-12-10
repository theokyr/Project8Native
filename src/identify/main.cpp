// thps_p8_identify - the SDK-side worker for the launcher.
//
// Two jobs the GUI cannot do itself, because the GUI links no SDK at all and
// must never learn to read a disc image:
//
//   --identify_disc=<image>            answer "is this the right disc?" as JSON
//   --identify_disc=<image> --extract_to=<dir>   copy the game data out
//
// Why a sibling binary rather than a mode on `thps_p8`, which is the obvious
// shape: REX_DEFINE_APP only registers an app creator, and `main` lives
// inside the SDK runtime, so adding a flag to the game would mean taking over
// its entry point. That is a change to the thing most likely to break, for no
// gain the launcher can see. The property that matters is unchanged: identity is
// answered by something that links the SDK, and the GUI only spawns and parses.
// The game's own dump gate shares common/supported_dumps.h with this tool rather
// than carrying a second copy of the rule.
//
// Ordering matters and is the point: identity is answered from the *mounted*
// image in about 58 ms, before a single byte is copied. A disc that is not the
// supported release is refused without writing 4.7 GB first.

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <memory>
#include <span>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// Not optional. windows.h defines min and max as macros, and the SDK's own
// headers call std::min - so without this the first SDK include fails with
// "expected unqualified-id" pointing into minwindef.h, which reads as a broken
// SDK rather than a macro collision.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <rex/crypto/sha256.h>
#if THPS_P8_IDENTIFY_UPSTREAM
// The upstream SDK has no DiscImageDevice and no single runtime library. The GDFX reader is a module
// (librexfilesystem) that rex::Init loads by name and the program asks for by interface, so this binary links
// librexbase only: rex::Init, REX_INTERFACE and the logger the module connects to.
#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/init.h>
#include <rex/module.h>
#else
#include <rex/filesystem/devices/disc_image_device.h>
#include <rex/memory/mapped_memory.h>
#include <rex/system/xio.h>
#endif

#include "common/supported_dumps.h"

namespace {

#if !THPS_P8_IDENTIFY_UPSTREAM
constexpr const char* kMountPath = "\\Device\\Harddisk0\\Partition1";
#endif

// The SDK logs to stdout, not stderr - "[error] [fs] Failed to verify disc
// image header" lands in the middle of what is supposed to be a machine-
// readable channel, and any consumer doing a real JSON parse chokes on it.
//
// So stdout is taken away from the SDK before it can write there: fd 1 is
// pointed at stderr for the whole run, and this FILE* keeps the original. Every
// byte this program means as output goes through it; every byte the SDK emits
// goes to stderr where diagnostics belong. Nothing is lost, and the contract
// with the launcher becomes "stdout is JSON and PROGRESS lines, always".
FILE* g_out = stdout;

void ClaimStdout() {
#if defined(_WIN32)
  const int out_fd = _fileno(stdout);
  const int err_fd = _fileno(stderr);
  if (out_fd < 0 || err_fd < 0) return;
  const int real = _dup(out_fd);
  if (real < 0) return;
  if (_dup2(err_fd, out_fd) < 0) {
    _close(real);
    return;
  }
  if (FILE* f = _fdopen(real, "w")) {
    g_out = f;
  } else {
    _close(real);
  }
#else
  const int real = ::dup(STDOUT_FILENO);
  if (real < 0) return;  // nothing sane to do; leave the channel as it is
  if (::dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
    ::close(real);
    return;
  }
  if (FILE* f = ::fdopen(real, "w")) {
    g_out = f;
  } else {
    ::close(real);
  }
#endif
}

void EmitJson(const char* verdict, const std::string& detail) {
  std::fprintf(g_out, "{\n  \"verdict\": \"%s\",\n  \"detail\": \"%s\"\n}\n", verdict,
               detail.c_str());
  std::fflush(g_out);
}

// The same thing, plus what we actually saw.
//
// A rejected disc is the one case where the person holding it can tell us
// something we cannot find out ourselves: whether another regional release
// exists and what its executable hashes to. Printing the observed hash and size
// turns "it says no" into a complete report they can paste into an issue,
// without sending - or being asked for - a single byte of the game.
void EmitJsonObserved(const char* verdict, const std::string& detail, const std::string& sha256,
                      uint64_t size) {
  std::fprintf(g_out,
               "{\n"
               "  \"verdict\": \"%s\",\n"
               "  \"detail\": \"%s\",\n"
               "  \"observed_sha256\": \"%s\",\n"
               "  \"observed_size\": %llu\n"
               "}\n",
               verdict, detail.c_str(), sha256.c_str(), (unsigned long long)size);
  std::fflush(g_out);
}

enum class InstalledXexVerdict {
  Accepted,
  WrongBuild,
  Unknown,
  Missing,
  Unreadable,
};

const char* InstalledXexVerdictName(InstalledXexVerdict verdict) {
  switch (verdict) {
    case InstalledXexVerdict::Accepted: return "accepted";
    case InstalledXexVerdict::WrongBuild: return "wrong_build";
    case InstalledXexVerdict::Unknown: return "unknown";
    case InstalledXexVerdict::Missing: return "missing";
    case InstalledXexVerdict::Unreadable: return "unreadable";
  }
  return "unreadable";
}

void EmitInstalledXexJson(InstalledXexVerdict verdict) {
  // This mode feeds a previewable privacy-bounded support report. Its stdout
  // is deliberately less informative than interactive disc identification:
  // no path, hash, size, bytes, diagnostic, or worker stderr is represented.
  std::fprintf(g_out, "{\"verdict\":\"%s\"}",
               InstalledXexVerdictName(verdict));
  std::fflush(g_out);
}

bool IsAllowlistedXexSize(std::uint64_t size) {
  for (const auto& dump : thps::identify::kSupportedDumps) {
    if (dump.xex_size == size) return true;
  }
  return false;
}

InstalledXexVerdict VerdictForBytes(std::string_view bytes) {
  const std::string digest = rex::crypto::sha256(bytes);
  for (const auto& dump : thps::identify::kSupportedDumps) {
    if (dump.sha256 == digest) return InstalledXexVerdict::Accepted;
  }
  return InstalledXexVerdict::WrongBuild;
}

#if defined(_WIN32)
InstalledXexVerdict IdentifyInstalledXex(const std::filesystem::path& path) {
  HANDLE file = ::CreateFileW(
      path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    const DWORD error = ::GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
               ? InstalledXexVerdict::Missing
               : InstalledXexVerdict::Unreadable;
  }

  BY_HANDLE_FILE_INFORMATION information{};
  if (!::GetFileInformationByHandle(file, &information) ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
      (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    ::CloseHandle(file);
    return InstalledXexVerdict::Unreadable;
  }

  const std::uint64_t size =
      (static_cast<std::uint64_t>(information.nFileSizeHigh) << 32) |
      information.nFileSizeLow;
  if (!IsAllowlistedXexSize(size)) {
    ::CloseHandle(file);
    return InstalledXexVerdict::Unknown;
  }
  std::string bytes(static_cast<std::size_t>(size), '\0');
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const std::size_t remaining = bytes.size() - offset;
    const DWORD wanted = static_cast<DWORD>(
        remaining > std::numeric_limits<DWORD>::max()
            ? std::numeric_limits<DWORD>::max()
            : remaining);
    DWORD got = 0;
    if (!::ReadFile(file, bytes.data() + offset, wanted, &got, nullptr) ||
        got == 0) {
      ::CloseHandle(file);
      return InstalledXexVerdict::Unreadable;
    }
    offset += got;
  }
  char extra = 0;
  DWORD got = 0;
  const bool stable_end =
      ::ReadFile(file, &extra, 1, &got, nullptr) && got == 0;
  BY_HANDLE_FILE_INFORMATION after{};
  const bool stable_identity =
      ::GetFileInformationByHandle(file, &after) &&
      after.dwVolumeSerialNumber == information.dwVolumeSerialNumber &&
      after.nFileIndexHigh == information.nFileIndexHigh &&
      after.nFileIndexLow == information.nFileIndexLow &&
      after.nFileSizeHigh == information.nFileSizeHigh &&
      after.nFileSizeLow == information.nFileSizeLow &&
      (after.dwFileAttributes &
       (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0;
  ::CloseHandle(file);
  if (!stable_end || !stable_identity)
    return InstalledXexVerdict::Unreadable;
  return VerdictForBytes(bytes);
}
#else
InstalledXexVerdict IdentifyInstalledXex(const std::filesystem::path& path) {
  const int file =
      ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (file < 0) {
    return errno == ENOENT || errno == ENOTDIR
               ? InstalledXexVerdict::Missing
               : InstalledXexVerdict::Unreadable;
  }

  struct stat status {};
  if (::fstat(file, &status) != 0 || !S_ISREG(status.st_mode) ||
      status.st_size < 0) {
    ::close(file);
    return InstalledXexVerdict::Unreadable;
  }
  const std::uint64_t size = static_cast<std::uint64_t>(status.st_size);
  if (!IsAllowlistedXexSize(size)) {
    ::close(file);
    return InstalledXexVerdict::Unknown;
  }

  std::string bytes(static_cast<std::size_t>(size), '\0');
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t got = ::read(file, bytes.data() + offset,
                               bytes.size() - offset);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) {
      ::close(file);
      return InstalledXexVerdict::Unreadable;
    }
    offset += static_cast<std::size_t>(got);
  }
  char extra = 0;
  ssize_t got = 0;
  do {
    got = ::read(file, &extra, 1);
  } while (got < 0 && errno == EINTR);
  struct stat after {};
  const bool stable_identity =
      ::fstat(file, &after) == 0 && S_ISREG(after.st_mode) &&
      after.st_dev == status.st_dev && after.st_ino == status.st_ino &&
      after.st_size == status.st_size;
  ::close(file);
  if (got != 0 || !stable_identity) return InstalledXexVerdict::Unreadable;
  return VerdictForBytes(bytes);
}
#endif

// A disc image is untrusted input. An entry naming `..` or an absolute path
// would let a crafted image write outside the install directory, so the walk
// refuses rather than sanitising - there is no legitimate reason for either to
// appear in a retail disc.
bool IsUnsafeComponent(std::string_view name) {
  return name.empty() || name == "." || name == ".." || name.find('/') != std::string_view::npos ||
         name.find('\\') != std::string_view::npos;
}

#if !THPS_P8_IDENTIFY_UPSTREAM
bool IsDirectory(const rex::filesystem::Entry* e) {
  return (e->attributes() & rex::system::X_FILE_ATTRIBUTE_DIRECTORY) != 0;
}

uint64_t CountBytes(const rex::filesystem::Entry* dir) {
  uint64_t total = 0;
  for (const auto& child : dir->children()) {
    total += IsDirectory(child.get()) ? CountBytes(child.get()) : child->size();
  }
  return total;
}

bool ExtractTree(rex::filesystem::Entry* dir, const std::filesystem::path& out, uint64_t total,
                 uint64_t* done, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  if (ec) {
    *error = "could not create " + out.string();
    return false;
  }

  for (const auto& child : dir->children()) {
    const std::string name = child->name();
    if (IsUnsafeComponent(name)) {
      *error = "the disc image contains an unsafe path component";
      return false;
    }
    const std::filesystem::path target = out / name;

    if (IsDirectory(child.get())) {
      if (!ExtractTree(child.get(), target, total, done, error)) return false;
      continue;
    }

    auto mapped = child->OpenMapped(rex::memory::MappedMemory::Mode::kRead);
    if (!mapped) {
      *error = "could not read " + name + " from the disc image";
      return false;
    }
    std::ofstream file(target, std::ios::binary | std::ios::trunc);
    if (!file) {
      *error = "could not write " + target.string();
      return false;
    }
    const char* data = reinterpret_cast<const char*>(mapped->data());
    size_t remaining = mapped->size();
    size_t offset = 0;
    while (remaining > 0) {
      const size_t chunk = remaining < (4u << 20) ? remaining : (4u << 20);
      file.write(data + offset, static_cast<std::streamsize>(chunk));
      if (!file) {
        *error = "ran out of room writing " + target.string();
        return false;
      }
      offset += chunk;
      remaining -= chunk;
      *done += chunk;
      // One line per chunk on stdout. The launcher reads these to move a bar;
      // nothing else parses them, so the format stays trivially greppable.
      std::fprintf(g_out, "PROGRESS %.4f %llu %llu\n",
                   total ? double(*done) / double(total) : 1.0, (unsigned long long)*done,
                   (unsigned long long)total);
      std::fflush(g_out);
    }
  }
  return true;
}

#endif

// Looks the observed executable up in the shared table. On no match it has
// already said everything the person needs (JSON on stdout, the report on
// stderr) and returns null: the caller only has to exit 1.
const thps::identify::SupportedDump* MatchOrReport(const std::string& digest, uint64_t xex_size) {
  for (const auto& row : thps::identify::kSupportedDumps) {
    if (row.sha256 == digest) return &row;
  }

  // Same game, different release is a distinct outcome from a different game
  // entirely, and the two want different sentences on screen. Without a XEX
  // header parser here, size is the available proxy for "this is the same
  // title, built differently" - it is deliberately conservative.
  bool same_title_shape = false;
  for (const auto& row : thps::identify::kSupportedDumps) {
    if (xex_size == row.xex_size) same_title_shape = true;
  }
  EmitJsonObserved(same_title_shape ? "SAME_TITLE_WRONG_BUILD" : "NOT_THIS_GAME",
                   "that disc is not the supported release", digest, xex_size);
  // Said on the diagnostic channel too, because the person who most needs to
  // read this is looking at a terminal, not parsing JSON.
  std::fprintf(stderr,
               "\n"
               "This disc is not a release this port knows about.\n"
               "\n"
               "  default.xex sha256: %s\n"
               "  default.xex size:   %llu bytes\n"
               "\n"
               "If you believe this is a legitimate retail disc - a PAL or NTSC-J release,\n"
               "say - those two lines are exactly what we need to add support for it.\n"
               "Open an issue with them. Do not send the file itself.\n"
               "\n",
               digest.c_str(), (unsigned long long)xex_size);
  return nullptr;
}

void EmitExact(const thps::identify::SupportedDump& match, uint64_t files, uint64_t bytes) {
  std::fprintf(g_out,
               "{\n"
               "  \"verdict\": \"EXACT\",\n"
               "  \"release\": \"%s\",\n"
               "  \"files\": %llu,\n"
               "  \"bytes\": %llu\n"
               "}\n",
               std::string(match.release).c_str(), (unsigned long long)files,
               (unsigned long long)bytes);
}

void EmitExtracted(const thps::identify::SupportedDump& match, uint64_t done) {
  std::fprintf(g_out,
               "{\n"
               "  \"verdict\": \"EXACT\",\n"
               "  \"release\": \"%s\",\n"
               "  \"extracted_bytes\": %llu\n"
               "}\n",
               std::string(match.release).c_str(), (unsigned long long)done);
}

void EmitProgress(uint64_t done, uint64_t total) {
  // One line per chunk on stdout. The launcher reads these to move a bar;
  // nothing else parses them, so the format stays trivially greppable.
  std::fprintf(g_out, "PROGRESS %.4f %llu %llu\n", total ? double(done) / double(total) : 1.0,
               (unsigned long long)done, (unsigned long long)total);
  std::fflush(g_out);
}

#if THPS_P8_IDENTIFY_UPSTREAM

namespace fs = rex::filesystem;

// The upstream GDFX reader hands out a node table instead of a device. A node is
// a file when its attributes lack the directory bit.
bool IsDirNode(const fs::ContainerNode& node) {
  return (node.info.attributes & fs::FileAttributes::kDirectory) != fs::FileAttributes::kNone;
}

// Reads a whole file node. View is a copy-free span when the file is one
// extent; otherwise the bytes are gathered with Read.
bool ReadNode(const fs::IContainerImage& image, const fs::ContainerNode& node,
              std::string* bytes) {
  const std::span<const rex::u8> view = image.View(node);
  if (!view.empty() || node.info.size == 0) {
    bytes->assign(reinterpret_cast<const char*>(view.data()), view.size());
    return bytes->size() == node.info.size;
  }
  bytes->assign(static_cast<size_t>(node.info.size), '\0');
  size_t offset = 0;
  while (offset < bytes->size()) {
    auto got = image.Read(node, offset,
                          std::span<rex::u8>(reinterpret_cast<rex::u8*>(bytes->data()) + offset,
                                             bytes->size() - offset));
    if (!got || *got == 0) return false;
    offset += *got;
  }
  return true;
}

bool ExtractNodes(const fs::IContainerImage& image, const fs::ContainerNode& dir,
                  const std::filesystem::path& out, uint64_t total, uint64_t* done,
                  std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  if (ec) {
    *error = "could not create " + out.string();
    return false;
  }
  const auto nodes = image.GetNodes();
  for (const rex::u32 index : dir.children) {
    if (index >= nodes.size()) {
      *error = "that disc image could not be read";
      return false;
    }
    const fs::ContainerNode& child = nodes[index];
    const std::string& name = child.info.name;
    if (IsUnsafeComponent(name)) {
      *error = "the disc image contains an unsafe path component";
      return false;
    }
    const std::filesystem::path target = out / name;
    if (IsDirNode(child)) {
      if (!ExtractNodes(image, child, target, total, done, error)) return false;
      continue;
    }
    std::ofstream file(target, std::ios::binary | std::ios::trunc);
    if (!file) {
      *error = "could not write " + target.string();
      return false;
    }
    // Chunked reads: the node may be larger than is sensible to hold at once,
    // and progress is reported per chunk.
    std::vector<char> chunk(4u << 20);
    uint64_t offset = 0;
    while (offset < child.info.size) {
      const size_t want =
          static_cast<size_t>(std::min<uint64_t>(chunk.size(), child.info.size - offset));
      auto got = image.Read(child, offset,
                            std::span<rex::u8>(reinterpret_cast<rex::u8*>(chunk.data()), want));
      if (!got || *got == 0) {
        *error = "could not read " + name + " from the disc image";
        return false;
      }
      file.write(chunk.data(), static_cast<std::streamsize>(*got));
      if (!file) {
        *error = "ran out of room writing " + target.string();
        return false;
      }
      offset += *got;
      *done += *got;
      EmitProgress(*done, total);
    }
  }
  return true;
}

int RunDisc(const std::string& image_path, const std::string& extract_to) {
  rex::Config config;
  config.modules = {"rexfilesystem"};
  if (!rex::Init(config)) {
    EmitJson("IO_ERROR", "the disc reader could not be started");
    return 1;
  }
  fs::IFileSystemFactory* files = REX_INTERFACE(fs::IFileSystemFactory);
  if (!files) {
    EmitJson("IO_ERROR", "the disc reader could not be started");
    return 1;
  }

  // A folder is searched for a package by OpenContainer. An image is a file.
  std::error_code ec;
  if (std::filesystem::is_directory(image_path, ec)) {
    EmitJson("NOT_A_DISC", "no Xbox 360 disc structure was found in that file");
    return 1;
  }
  auto opened = files->OpenContainer(image_path);
  if (!opened || (*opened)->GetType() != fs::ContainerType::kGDFX) {
    EmitJson("NOT_A_DISC", "no Xbox 360 disc structure was found in that file");
    return 1;
  }
  const std::unique_ptr<fs::IContainerImage> disc = std::move(*opened);

  const fs::ContainerNode* xex = disc->Find("default.xex");
  if (!xex || IsDirNode(*xex)) {
    EmitJson("NOT_THIS_GAME", "that disc image has no game executable on it");
    return 1;
  }
  std::string bytes;
  if (!ReadNode(*disc, *xex, &bytes)) {
    EmitJson("IO_ERROR", "the game executable on that disc could not be read");
    return 1;
  }
  const std::string digest = rex::crypto::sha256(bytes);
  const thps::identify::SupportedDump* match = MatchOrReport(digest, xex->info.size);
  if (!match) return 1;

  const auto nodes = disc->GetNodes();
  uint64_t file_count = 0;
  uint64_t total = 0;
  for (const fs::ContainerNode& node : nodes) {
    if (IsDirNode(node)) continue;
    ++file_count;
    total += node.info.size;
  }

  if (extract_to.empty()) {
    EmitExact(*match, file_count, total);
    return 0;
  }

  // Only ever reached on EXACT: nothing is copied until the disc is known to be
  // the right one.
  uint64_t done = 0;
  std::string error;
  if (!ExtractNodes(*disc, disc->GetRoot(), extract_to, total, &done, &error)) {
    EmitJson("IO_ERROR", error);
    return 1;
  }
  EmitExtracted(*match, done);
  return 0;
}

#else

int RunDisc(const std::string& image_path, const std::string& extract_to) {
  auto disc = std::make_unique<rex::filesystem::DiscImageDevice>(kMountPath, image_path);
  if (!disc->Initialize()) {
    EmitJson("NOT_A_DISC", "no Xbox 360 disc structure was found in that file");
    return 1;
  }

  rex::filesystem::Entry* xex = disc->ResolvePath("default.xex");
  if (!xex) {
    EmitJson("NOT_THIS_GAME", "that disc image has no game executable on it");
    return 1;
  }

  auto mapped = xex->OpenMapped(rex::memory::MappedMemory::Mode::kRead);
  if (!mapped) {
    EmitJson("IO_ERROR", "the game executable on that disc could not be read");
    return 1;
  }
  const std::string digest = rex::crypto::sha256(
      std::string_view(reinterpret_cast<const char*>(mapped->data()), mapped->size()));

  const thps::identify::SupportedDump* match = MatchOrReport(digest, xex->size());
  if (!match) return 1;

  if (extract_to.empty()) {
    EmitExact(*match, disc->file_count(), disc->total_file_size());
    return 0;
  }

  // Only ever reached on EXACT: nothing is copied until the disc is known to be
  // the right one.
  rex::filesystem::Entry* root = const_cast<rex::filesystem::Entry*>(disc->root());
  if (!root) {
    EmitJson("IO_ERROR", "that disc image could not be read");
    return 1;
  }
  const uint64_t total = CountBytes(root);
  uint64_t done = 0;
  std::string error;
  if (!ExtractTree(root, extract_to, total, &done, &error)) {
    EmitJson("IO_ERROR", error);
    return 1;
  }
  EmitExtracted(*match, done);
  return 0;
}

#endif

}  // namespace

int RunIdentify(int argc, char** argv) {
  // No ClaimStdout() here: main() already did it before forking, and doing it
  // twice would dup the *replaced* fd 1 - which is stderr by then - so every
  // byte of output would land on the diagnostic channel and stdout would be
  // empty. The child inherits g_out across fork, which is the whole point.
  std::string image;
  std::string installed_xex;
  std::string extract_to;
  bool json = false;
  bool installed_mode_arguments_valid = true;
  int installed_xex_arguments = 0;
  int json_arguments = 0;

  bool installed_mode_requested = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string_view(argv[i]).rfind("--identify_xex=", 0) == 0) {
      installed_mode_requested = true;
      break;
    }
  }

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg.rfind("--identify_disc=", 0) == 0) {
      image = std::string(arg.substr(std::strlen("--identify_disc=")));
      if (!installed_xex.empty()) installed_mode_arguments_valid = false;
    } else if (arg.rfind("--identify_xex=", 0) == 0) {
      installed_xex = std::string(arg.substr(std::strlen("--identify_xex=")));
      ++installed_xex_arguments;
      if (!image.empty() || !extract_to.empty())
        installed_mode_arguments_valid = false;
    } else if (arg.rfind("--extract_to=", 0) == 0) {
      extract_to = std::string(arg.substr(std::strlen("--extract_to=")));
      if (!installed_xex.empty()) installed_mode_arguments_valid = false;
    } else if (arg == "--json") {
      json = true;
      ++json_arguments;
    } else if (installed_mode_requested) {
      installed_mode_arguments_valid = false;
    }
  }

  if (installed_xex_arguments != 0) {
    if (!installed_mode_arguments_valid || installed_xex_arguments != 1 ||
        json_arguments != 1 || installed_xex.empty() || !image.empty() ||
        !extract_to.empty()) {
      return 2;
    }
    const InstalledXexVerdict verdict = IdentifyInstalledXex(installed_xex);
    EmitInstalledXexJson(verdict);
    return verdict == InstalledXexVerdict::Accepted ? 0 : 1;
  }

  (void)json;  // Disc JSON is the only output shape; the flag is symmetric.

  if (image.empty()) {
    std::fprintf(stderr, "usage: thps_p8_identify --identify_disc=<image> [--extract_to=<dir>] --json\n");
    return 2;
  }

  std::error_code ec;
  if (!std::filesystem::exists(image, ec)) {
    EmitJson("IO_ERROR", "that file could not be found");
    return 1;
  }

  return RunDisc(image, extract_to);
}

// Set in the contained child so it knows to do the work rather than spawn
// another one. Only meaningful on Windows, which has no fork.
constexpr const char* kChildMarker = "THPS_P8_IDENTIFY_CONTAINED";

// The SDK's XDVDFS parser is not hardened against malformed input: a disc image
// truncated *after* its header but before its data walks entries that point past
// the end of the mapping and dies on SIGSEGV, with no chance for this program to
// say anything. A truncated dump has to fail closed, and "segfault" is not
// failing closed - it is indistinguishable from a bug in the launcher.
//
// So the parse runs in a child process. Anything that kills it becomes a verdict
// instead of a crash. This contains every malformed-input crash in that parser,
// not just the one truncation case that exposed it.
//
// Two mechanisms, one property. POSIX forks, which is free and needs no
// argument marshalling. Windows has no fork, so it re-runs this executable with
// a marker in the environment and the original command line handed straight
// back - GetCommandLineA rather than a rebuilt argv, so quoting cannot drift
// between the two.

int main(int argc, char** argv) {
  // Installed-XEX inspection does not invoke the SDK disc parser and needs no
  // crash-containment child. Keeping it outside that wrapper also guarantees
  // an abnormal probe cannot be rewritten as the disc mode's uppercase JSON.
  for (int index = 1; index < argc; ++index) {
    if (std::string_view(argv[index]).rfind("--identify_xex=", 0) == 0) {
      ClaimStdout();
      return RunIdentify(argc, argv);
    }
  }
#if defined(_WIN32)
  if (::GetEnvironmentVariableA(kChildMarker, nullptr, 0) != 0) {
    ClaimStdout();
    return RunIdentify(argc, argv);
  }

  if (!::SetEnvironmentVariableA(kChildMarker, "1")) {
    // Without the marker the child would spawn its own child forever. Refusing
    // is the only safe answer.
    EmitJson("IO_ERROR", "could not check that file");
    return 1;
  }

  // A crashing child must exit, not wait in a Windows Error Reporting dialog: the wait below is unbounded. The child
  // inherits the error mode.
  ::SetErrorMode(::GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

  STARTUPINFOA si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::string command = ::GetCommandLineA();
  if (!::CreateProcessA(nullptr, command.data(), nullptr, nullptr,
                        /*bInheritHandles=*/TRUE, /*flags=*/0, nullptr, nullptr, &si, &pi)) {
    EmitJson("IO_ERROR", "could not check that file");
    return 1;
  }
  ::CloseHandle(pi.hThread);
  ::WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 0;
  const BOOL got = ::GetExitCodeProcess(pi.hProcess, &code);
  ::CloseHandle(pi.hProcess);
  if (!got) {
    EmitJson("IO_ERROR", "could not check that file");
    return 1;
  }
  // Structured-exception codes are 0xC0000000-flagged. An access violation from
  // the parser lands here exactly as a SIGSEGV does on POSIX. Any other exception
  // (heap corruption, stack overflow) is a fault in this program, not a property
  // of the disc, and must not be reported as "not a disc".
  if ((code & 0xF0000000u) == 0xC0000000u) {
    std::fprintf(stderr, "thps_p8_identify: disc parse died with exception 0x%08lX\n",
                 (unsigned long)code);
    if (code == 0xC0000005u) {
      EmitJson("NOT_A_DISC",
               "that disc image looks incomplete - it may not have finished copying");
    } else {
      char detail[96];
      std::snprintf(detail, sizeof(detail), "the disc checker stopped unexpectedly (0x%08lX)",
                    (unsigned long)code);
      EmitJson("IO_ERROR", detail);
    }
    return 1;
  }
  return int(code);
#else
  ClaimStdout();
  const pid_t pid = ::fork();
  if (pid < 0) {
    EmitJson("IO_ERROR", "could not check that file");
    return 1;
  }
  if (pid == 0) {
    const int rc = RunIdentify(argc, argv);
    std::fflush(g_out);
    std::fflush(stdout);
    std::fflush(stderr);
    ::_exit(rc);
  }

  int status = 0;
  while (::waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      EmitJson("IO_ERROR", "could not check that file");
      return 1;
    }
  }
  if (WIFSIGNALED(status)) {
    std::fprintf(stderr, "thps_p8_identify: disc parse died on signal %d\n", WTERMSIG(status));
    EmitJson("NOT_A_DISC",
             "that disc image looks incomplete - it may not have finished copying");
    return 1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
}
