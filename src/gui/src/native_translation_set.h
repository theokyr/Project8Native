// The per-user native translated shader set: where it lives, what names it, and
// how a reader decides it can be trusted.
//
// Standard library only, so the launcher GUI and the process supervisor
// (thps_p8_launch, which links no UI and no SDK) compile the same file and
// cannot disagree about the layout or the receipt.
//
// Layout under a store root (<user data root>/native-translations):
//
//   <set-key>/translated_<vs>_<ps>.{vert.spv,frag.spv,json,abi}   the set
//   <set-key>/manifest.tsv      name<TAB>sha256 per file, sorted (the tool's --manifest)
//   <set-key>/receipt.json      inputs, counts, manifest sha256; written LAST
//   <set-key>.partial/          work directory; never selected, removed on any failure
//   active.json                 selector: {"set_key": ...}; replaced by atomic rename. Read by
//                               launchers up to 1.0.0-beta3 and by the supervisor's
//                               @TRANSLATIONS@ fallback; the launcher now finds its set by key and
//                               writes this only when it names no valid set (side by side)
//   .lock                       one preparation at a time (advisory, released by the OS)
//
// A set is "valid" when its receipt parses, names its own directory as its key,
// is internally consistent (the key is the hash of the inputs it records), and
// the number of translated_* files equals the receipt's count. That is the cheap
// check made on every launch. Hashing all ~17k files is the full check, made on
// request and after an unclean exit.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace thps::native_translation {

inline constexpr std::string_view kReceiptSchema = "thp8.native-translation-receipt/v1";
inline constexpr std::string_view kActiveSchema = "thp8.native-translation-active/v1";
// Part of the set key. Bump when the step's own behaviour changes in a way the
// other inputs do not capture (layout, receipt meaning).
inline constexpr std::string_view kStepVersion = "1";
inline constexpr const char* kStoreDirName = "native-translations";
inline constexpr const char* kReceiptName = "receipt.json";
inline constexpr const char* kManifestName = "manifest.tsv";
inline constexpr const char* kActiveName = "active.json";
inline constexpr const char* kLockName = ".lock";
inline constexpr const char* kPartialSuffix = ".partial";
// The launch.args placeholder package_native_release.py leaves for the launcher.
inline constexpr std::string_view kTranslationsPlaceholder = "@TRANSLATIONS@";

// --- SHA-256 -------------------------------------------------------------------

class Sha256 {
 public:
  Sha256();
  void Update(const void* data, std::size_t size);
  // Finishes the hash; the object must not be used afterwards.
  std::string HexDigest();

 private:
  void Block(const unsigned char* block);
  std::uint32_t state_[8];
  unsigned char buffer_[64];
  std::uint64_t total_ = 0;
  std::size_t buffered_ = 0;
};

[[nodiscard]] std::string Sha256Hex(std::string_view bytes);
// Streams the file. `size` (optional) receives its length.
[[nodiscard]] bool Sha256File(const std::filesystem::path& path, std::string* hex,
                              std::uint64_t* size = nullptr);
[[nodiscard]] bool IsHex64(std::string_view text);

// --- set key -------------------------------------------------------------------

// Everything that, when it changes, must select a different set.
struct SetKeyInputs {
  std::string recipe_sha256;      // the shipped pair recipe (which pairs)
  std::string translator_sha256;  // the translating tool (how)
  std::string game_data_sha256;   // MaterialLibrary.bin.xen of the player's disc (from what)
  std::string sdk_identity;       // build-id.json sdk_rev, or empty
  std::string step_version = std::string(kStepVersion);

  friend bool operator==(const SetKeyInputs&, const SetKeyInputs&) = default;
};

// 32 lowercase hex characters (the first half of a SHA-256 over the canonical
// input text). Directory-name sized and path-safe by construction.
[[nodiscard]] std::string ComputeSetKey(const SetKeyInputs& inputs);
[[nodiscard]] bool IsSetKey(std::string_view text);

// --- receipt -------------------------------------------------------------------

// The receipts' JSON shape: "key": "value" / "key": 123, one per line, braces on
// their own lines; values never escaped. False on anything else (a duplicate key
// included). Shared with the pipeline cook's receipt (native_pipeline_cook.h).
[[nodiscard]] bool ParseFlatJson(std::string_view text,
                                 std::map<std::string, std::string>* strings,
                                 std::map<std::string, std::uint64_t>* numbers);

struct Receipt {
  std::string set_key;
  SetKeyInputs inputs;
  std::uint64_t pairs = 0;
  std::uint64_t files = 0;
  std::uint64_t bytes = 0;
  std::uint64_t unavailable = 0;  // recipe pairs the disc cannot produce (listed, not failed)
  std::string manifest_sha256;
};

[[nodiscard]] std::string RenderReceipt(const Receipt& receipt);
// Strict: unknown or missing keys, a bad hash, or a key that is not the hash of
// the recorded inputs all fail.
[[nodiscard]] bool ParseReceipt(std::string_view text, Receipt* out, std::string* error);

// --- reading a set ---------------------------------------------------------------

enum class SetCheck : std::uint8_t {
  Ok = 0,
  MissingDir,
  MissingReceipt,
  InvalidReceipt,  // unreadable, malformed, or its key is not the hash of its inputs
  KeyMismatch,     // not the directory's name, or not the expected key
  CountMismatch,   // fewer translated_* files than the receipt's count (more is the in-game miss path)
  ManifestMismatch,  // (full) manifest.tsv missing or not the receipt's hash
  HashMismatch,      // (full) a file's bytes are not what the manifest says
};

struct SetCheckResult {
  SetCheck check = SetCheck::MissingDir;
  std::string detail;  // short, for logs (never shown raw to a player)
  Receipt receipt;     // filled when the receipt parsed
  [[nodiscard]] bool ok() const { return check == SetCheck::Ok; }
};

// Number of regular files named translated_* directly inside `dir`.
[[nodiscard]] std::uint64_t CountSetFiles(const std::filesystem::path& dir);

// Receipt present and valid, names this directory, matches `expected_key` when
// given, and the file count matches. No file content is read besides the receipt.
[[nodiscard]] SetCheckResult CheckSetCheap(const std::filesystem::path& set_dir,
                                           std::string_view expected_key = {});

// Everything above plus manifest.tsv against the receipt and every file against
// the manifest. `progress(done, total)` is called about every 1% (may be null);
// `cancelled` (may be null) is polled between files, a true result returns
// HashMismatch with detail "cancelled".
[[nodiscard]] SetCheckResult VerifySetFull(
    const std::filesystem::path& set_dir, std::string_view expected_key,
    const std::function<void(std::uint64_t, std::uint64_t)>& progress = {},
    const std::function<bool()>& cancelled = {});

// --- active selector -------------------------------------------------------------

[[nodiscard]] std::filesystem::path SetDirectory(const std::filesystem::path& store,
                                                 std::string_view key);
[[nodiscard]] std::string RenderActive(std::string_view key);
// Empty string when absent or invalid (an invalid selector selects nothing).
[[nodiscard]] std::string ReadActiveKey(const std::filesystem::path& store);
// tmp file + fsync + rename over active.json.
[[nodiscard]] bool WriteActiveAtomic(const std::filesystem::path& store,
                                     std::string_view key, std::string* error);

// What the supervisor's preflight asks: is the set a launch argument names
// usable? `argument_value` is the value of --native_translation_dir (relative
// = under `user_data_root`; the @TRANSLATIONS@ placeholder = whatever
// active.json under `user_data_root` selects). Cheap check only.
struct PreflightResult {
  bool ok = false;
  std::filesystem::path set_dir;  // resolved, when ok
  std::string message;            // one player-facing sentence when not ok
  bool stale = false;             // refused because the set is not this install's (U1)
};

// The install the set must belong to (update-path gap U1). The supervisor fills
// it from the stage directory; the receipt's own recorded inputs are compared
// with these, so a set prepared for an earlier translator, recipe, SDK build or
// game data is refused instead of launched. An empty path skips that input (a
// developer harness without the shipped file); `sdk_identity` is always
// compared. Cost: three small files hashed once (the ~200 KB recipe, the
// translator and the ~5 MB MaterialLibrary), never the set's ~17k files.
struct PreflightInstall {
  std::filesystem::path recipe;
  std::filesystem::path translator;
  std::filesystem::path game_material;  // <game data root>/DATA/FXFILES/MaterialLibrary.bin.xen
  std::string sdk_identity;             // already reduced to the receipt alphabet
};
// `install` null keeps the old self-consistency-only check.
[[nodiscard]] PreflightResult PreflightTranslationDir(
    std::string_view argument_value, const std::filesystem::path& user_data_root,
    const PreflightInstall* install = nullptr);

// --- exclusive preparation lock ----------------------------------------------------

// One preparation at a time per store, across processes. Held for the lifetime
// of the object; the OS drops it if the process dies.
class StoreLock {
 public:
  StoreLock() = default;
  ~StoreLock();
  StoreLock(const StoreLock&) = delete;
  StoreLock& operator=(const StoreLock&) = delete;
  StoreLock(StoreLock&& other) noexcept;
  StoreLock& operator=(StoreLock&& other) noexcept;
  // Creates the store directory (mode 0700) when needed. False when another
  // holder has the lock (`busy` set) or the directory cannot be used.
  [[nodiscard]] static bool Acquire(const std::filesystem::path& store, StoreLock* out,
                                    bool* busy, std::string* error);
  [[nodiscard]] bool held() const { return handle_ >= 0; }
  void Release();

 private:
  std::intptr_t handle_ = -1;
};

}  // namespace thps::native_translation
