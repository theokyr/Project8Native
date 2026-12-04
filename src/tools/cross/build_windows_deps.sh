#!/usr/bin/env bash
# Cross-build the Windows x86-64 third-party prefix the Windows build links against:
#
#   SDL3        the SDK's own pinned source (rexglue-thp8 thirdparty/sdl3, release-3.4.14), shared, with the renderer ON. One SDL3.dll
#               serves the launcher (needs SDL_Renderer for RmlUi) and the game (the SDK builds SDL with render OFF; a superset build
#               of the same source is ABI-compatible). On Linux the two need separate copies (launcher-lib/); a Windows folder cannot
#               hold two SDL3.dll, and nothing needs two.
#   SDL3_image  release-3.2.4, shared, stb backend (the Linux recipe, tools/build-container/build.sh build_deps)
#   FreeType    VER-2-13-2 (the Linux launcher's Ubuntu 24.04 libfreetype 2.13.2), static, no external codecs
#   zlib        v1.3.1, static (the player's native inflate; Linux links the container's libz.a, 1.3)
#
# Usage: build_windows_deps.sh            (env: WIN_ROOT, default $THP8_PORT_ROOT/win; SDK_SRC, the SDK worktree; JOBS <= 6)
# Sources are cloned into $WIN_ROOT/src once; the prefix is $WIN_ROOT/deps. Builds run at nice 19.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
WIN_ROOT="${WIN_ROOT:-$PORT_ROOT/win}"
SDK_SRC="${SDK_SRC:-$WIN_ROOT/sdk-wt}"
SRC="$WIN_ROOT/src" B="$WIN_ROOT/build/deps" P="$WIN_ROOT/deps"
JOBS="${JOBS:-6}"; (( JOBS <= 6 )) || JOBS=6
TC="$HERE/windows-clang.cmake"
export THP8_XWIN="${THP8_XWIN:-$WIN_ROOT/xwin-sysroot}"   # the toolchain file and the compiler wrappers read it
mkdir -p "$SRC" "$B" "$P"
clone() {  # <dir> <tag> <url>
  [[ -d "$SRC/$1/.git" ]] || git clone -q --depth 1 --branch "$2" "$3" "$SRC/$1"
}
clone SDL_image release-3.2.4 https://github.com/libsdl-org/SDL_image.git
clone freetype VER-2-13-2 https://gitlab.freedesktop.org/freetype/freetype.git
clone zlib v1.3.1 https://github.com/madler/zlib.git
[[ -f "$SDK_SRC/thirdparty/sdl3/CMakeLists.txt" ]] || { echo "build_windows_deps: no SDL3 source at $SDK_SRC/thirdparty/sdl3" >&2; exit 2; }

common=(-G Ninja -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_PREFIX_PATH="$P"
        -DTHP8_WIN_DEPS="$P" -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3)
step() {  # <name> <source> [cmake args...]
  local n="$1" s="$2"; shift 2
  echo "==> $n"
  nice -n 19 cmake -S "$s" -B "$B/$n" "${common[@]}" "$@"
  nice -n 19 cmake --build "$B/$n" --parallel "$JOBS"
  cmake --install "$B/$n"
}
[[ -f "$P/bin/SDL3.dll" ]] || step SDL3 "$SDK_SRC/thirdparty/sdl3" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
  -DSDL_RENDER=ON -DSDL_VULKAN=ON -DSDL_GPU=ON
[[ -f "$P/bin/SDL3_image.dll" ]] || step SDL_image "$SRC/SDL_image" -DSDLIMAGE_SAMPLES=OFF -DSDLIMAGE_TESTS=OFF -DSDLIMAGE_INSTALL=ON -DSDLIMAGE_DEPS_SHARED=OFF \
  -DSDLIMAGE_VENDORED=OFF -DSDLIMAGE_BACKEND_STB=ON -DSDLIMAGE_BACKEND_WIC=OFF -DSDLIMAGE_AVIF=OFF -DSDLIMAGE_JXL=OFF -DSDLIMAGE_TIF=OFF \
  -DSDLIMAGE_WEBP=OFF -DSDLIMAGE_JPG=ON -DSDLIMAGE_PNG=ON -DSDL3_DIR="$P/cmake"
step freetype "$SRC/freetype" -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON \
  -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
step zlib "$SRC/zlib" -DZLIB_BUILD_EXAMPLES=OFF
ls -la "$P/bin" "$P/lib"
