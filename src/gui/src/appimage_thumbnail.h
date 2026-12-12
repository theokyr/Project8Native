#pragma once

// The AppImage file's icon in a file manager, through the freedesktop thumbnail cache.
//
// Dolphin and the Plasma desktop draw an AppImage's own icon with kio-extras' appimagethumbnail,
// which needs libappimage.so.1.0. SteamOS does not ship it (its read-only image has the plugin and
// not the library), so the thumbnailer never loads and the file shows the generic icon. KIO reads
// the cache before it loads any thumbnailer, and a valid cache entry is shown as is. So the
// launcher, started from an AppImage, writes the entry for that file itself: the project mark,
// tagged with the file's URI, mtime and size (Thumbnail Managing Standard 0.9). The file shows
// the mark from the first time it has been run at that path; a moved or replaced file gets a new
// entry on its next run.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// file:// URI for an absolute local path, escaped the way KIO and GLib name thumbnails
// (QUrl::toEncoded(FullyEncoded), g_filename_to_uri): unreserved and !$&'()*+,;=:@/ kept, the rest %XX.
std::string FileUriForThumbnail(const std::filesystem::path& absolute_path);

// Lower-case hex MD5 of `bytes` (the cache file name is md5(uri).png).
std::string Md5Hex(std::string_view bytes);

// `png` with one tEXt chunk per (key, value) inserted after IHDR. Empty when `png` is not a PNG
// that starts with IHDR.
std::vector<std::uint8_t> PngWithText(const std::vector<std::uint8_t>& png,
                                      const std::vector<std::pair<std::string, std::string>>& text);

struct AppImageThumbnailSources {
  std::filesystem::path normal;  // 128 px: normal/
  std::filesystem::path large;   // 256 px: large/, and x-large/ and xx-large/ (never upscaled)
};

// Writes (or refreshes) the cache entries for `appimage` under `thumbnail_root` (normally
// $XDG_CACHE_HOME/thumbnails). Returns the number of files written; an entry that already holds
// the same bytes is left alone. Best effort: any failure only leaves the generic icon.
int WriteAppImageThumbnails(const std::filesystem::path& appimage,
                            const std::filesystem::path& thumbnail_root,
                            const AppImageThumbnailSources& sources);

// The launcher's call: does nothing unless this process was started from an AppImage ($APPIMAGE,
// set by the AppImage runtime) on Linux. `program_dir` is the folder holding thps_p8_gui.
void WriteOwnAppImageThumbnails(const std::filesystem::path& program_dir);

}  // namespace thps
