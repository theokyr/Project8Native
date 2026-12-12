// The AppImage's thumbnail cache entry: the name KIO and GLib compute (md5 of the escaped file://
// URI), tEXt chunks with valid CRCs right after IHDR, one entry per pool, and no rewrite when the
// bytes are already there.

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../src/appimage_thumbnail.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

namespace fs = std::filesystem;

std::vector<std::uint8_t> TinyPng() {
  // Signature + IHDR (1x1 RGBA) + IEND; the IDAT is irrelevant to chunk insertion.
  return {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n',
          0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0x1F, 0x15, 0xC4, 0x89,
          0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
}

std::string Slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  Check(thps::Md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e", "md5 of empty");
  Check(thps::Md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72", "md5 of abc");
  Check(thps::Md5Hex(std::string(100, 'a')) == "36a92cc94a9e0fa21f625f8bfb007adf", "md5 over two blocks");
  // The name KIO 6.28 computes for this path (QUrl::fromLocalFile(...).toEncoded(FullyEncoded)).
  Check(thps::FileUriForThumbnail("/home/deck/My Games/P8 [x]#1%.AppImage") ==
            "file:///home/deck/My%20Games/P8%20%5Bx%5D%231%25.AppImage",
        "uri escapes space, brackets, hash, percent");
  Check(thps::FileUriForThumbnail("/a/b-c_d.e~f!$&'()*+,;=:@") == "file:///a/b-c_d.e~f!$&'()*+,;=:@",
        "uri keeps unreserved and path sub-delims");
  Check(thps::FileUriForThumbnail("/d/\xC3\xA9") == "file:///d/%C3%A9", "uri escapes UTF-8 bytes");

  const std::vector<std::uint8_t> png = TinyPng();
  const auto tagged = thps::PngWithText(png, {{"Thumb::MTime", "42"}});
  // IHDR, then tEXt: length 15 ("Thumb::MTime" NUL "42"), type, data, CRC-32 over type+data.
  Check(tagged.size() == png.size() + 12 + 15, "one tEXt chunk added");
  Check(std::memcmp(&tagged[33], "\0\0\0\x0ftEXtThumb::MTime\0" "42", 4 + 4 + 15) == 0, "tEXt after IHDR");
  Check(tagged[56] == 0x80 && tagged[57] == 0xe6 && tagged[58] == 0xaf && tagged[59] == 0x7e, "tEXt CRC");
  Check(std::equal(png.begin() + 33, png.end(), tagged.begin() + 33 + 27), "rest of the PNG unchanged");
  Check(thps::PngWithText({1, 2, 3}, {{"k", "v"}}).empty(), "not a PNG: empty");

  const fs::path root = fs::temp_directory_path() / ("p8n-thumb-test-" + std::to_string(::getpid()));
  fs::create_directories(root / "src");
  const fs::path appimage = root / "Project8Native test.AppImage";
  std::ofstream(appimage, std::ios::binary) << "not really an AppImage";
  for (const char* name : {"128.png", "256.png"}) {
    std::ofstream out(root / "src" / name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
  }
  const thps::AppImageThumbnailSources sources{root / "src" / "128.png", root / "src" / "256.png"};
#if defined(__linux__)
  Check(thps::WriteAppImageThumbnails(appimage, root / "thumbnails", sources) == 4, "four pools written");
  const std::string uri = thps::FileUriForThumbnail(fs::canonical(appimage));
  const std::string name = thps::Md5Hex(uri) + ".png";
  for (const char* pool : {"normal", "large", "x-large", "xx-large"}) {
    const std::string bytes = Slurp(root / "thumbnails" / pool / name);
    Check(bytes.find("Thumb::URI" + std::string(1, '\0') + uri) != std::string::npos, "Thumb::URI");
    Check(bytes.find("Thumb::MTime") != std::string::npos && bytes.find("Thumb::Size") != std::string::npos,
          "Thumb::MTime and Thumb::Size");
    Check((fs::status(root / "thumbnails" / pool / name).permissions() & fs::perms::others_read) == fs::perms::none,
          "private file");
  }
  Check(thps::WriteAppImageThumbnails(appimage, root / "thumbnails", sources) == 0, "unchanged: nothing rewritten");
  Check(thps::WriteAppImageThumbnails(root / "missing.AppImage", root / "thumbnails", sources) == 0, "no file: nothing");
#endif
  std::error_code ec;
  fs::remove_all(root, ec);
  if (failures) return 1;
  std::puts("appimage_thumbnail: ok");
  return 0;
}
