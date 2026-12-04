#!/usr/bin/env bash
# Cross-builds Project8Native for macOS arm64 (Apple Silicon) on a Linux host (clang 23, ld64.lld, llvm-* tools).
# Toolchain file: macos-arm64.cmake beside this script.
#
#   macos_build.sh [step ...]      steps run in the order given; default: all
#     sysroot     copy the macOS SDK + darwin compiler-rt builtins + MoltenVK / Vulkan-Headers from a Mac (ssh $MAC_HOST)
#     deps        Vulkan loader, SDL3 + SDL3_image (stb only: no libpng/libjxl/... dylibs at all) for the launcher, static FreeType
#     sdk         rexglue-thp8 (branch thp8/macos-port) Release -> $ROOT/sdk-prefix
#     game        thps_p8 + thps_p8_launch + thps_p8_pipeline_cook + bring-up shaders (Release, codegen by the Linux prefix's rexglue)
#     gui         thps_p8_gui (+ Project8Recomp entry)
#     identify    thps_p8_identify (upstream SDK generation)
#     translators thps_p8_translate + thp8-shader-translator
#     all         every build step above (not sysroot)
#
# Environment: ROOT ($THP8_PORT_ROOT/mac: sysroot, rt, brew, src), OUT_ROOT (default ROOT: build/, deps/, sdk-prefix/ go
# there, so a clean build can sit beside an earlier one), WT (the game worktree), SDK_SRC (the rexglue-thp8 worktree; the SDK writes
# its archives into SDK_SRC/out/mac-arm64, so a clean build needs its own worktree), JOBS (<= 6), LINUX_SDK (the Linux prefix whose
# bin/rexglue runs codegen), MAC_HOST (ssh host of a Mac, sysroot step only), THP8_MAC_MIN (deployment target, default 14.0). Everything runs at nice 19.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
ROOT="${ROOT:-$PORT_ROOT/mac}"
R="$(cd "$HERE/../.." && pwd)"   # the source root: recomp/ here, src/ in the public tree
SDK_SRC="${SDK_SRC:-$ROOT/sdk-wt}"
LINUX_SDK="${LINUX_SDK:-}"   # a Linux SDK prefix; its bin/rexglue runs codegen (game step)
MAC_HOST="${MAC_HOST:-}"
JOBS="${JOBS:-6}"; (( JOBS <= 6 )) || JOBS=6
TC="$HERE/macos-arm64.cmake"
OUT_ROOT="${OUT_ROOT:-$ROOT}"
SRC="$ROOT/src" B="$OUT_ROOT/build" DEPS="$OUT_ROOT/deps" PREFIX="$OUT_ROOT/sdk-prefix" BREW="$ROOT/brew"
MVK="$BREW/molten-vk/1.4.2" VKH="$BREW/vulkan-headers/1.4.341.0"
PLUME="${PLUME:-}"   # the pinned Plume (recomp/config/plume-pin.json)
read -r -a SDK_CMAKE_EXTRA <<<"${SDK_CMAKE_EXTRA:-}"
read -r -a GAME_CMAKE_EXTRA <<<"${GAME_CMAKE_EXTRA:-}"

export THP8_MAC_SDK="${THP8_MAC_SDK:-$ROOT/sysroot/MacOSX26.5.sdk}"
export THP8_MAC_RT="${THP8_MAC_RT:-$ROOT/rt/libclang_rt.osx.a}"
# macOS 14 (Sonoma) and later. Apple libc++'s floating-point std::from_chars is 26.0+, so the launcher and the cvar shim parse floats
# through a strtod_l wrapper on Apple (recomp/common/float_from_chars.h); the toolchain makes any other newer-than-target API an error.
export THP8_MAC_MIN="${THP8_MAC_MIN:-14.0}"
export THP8_MAC_PREFIX="$DEPS:$PREFIX:$VKH:$MVK"

# Pinned dependency versions. SDL3 / SDL3_image are the Linux launcher's (build-container/build.sh); the loader matches the headers.
SDL3_TAG=release-3.2.18 SDL3_IMAGE_TAG=release-3.2.4 FREETYPE_TAG=VER-2-13-3 VULKAN_LOADER_TAG=v1.4.341

# The toolchain file's availability errors, repeated for the dependencies whose CMAKE_C_FLAGS are given here (that drops *_FLAGS_INIT).
THP8_MAC_AVAILABILITY_FLAGS="-Werror=unguarded-availability -Werror=unguarded-availability-new"
say() { printf '\n\033[36m==> %s\033[0m\n' "$*"; }
cm() { nice -n 19 cmake "$@"; }
build() { nice -n 19 cmake --build "$1" --parallel "$JOBS" "${@:2}"; }
clone() {  # <dir> <url> <tag>
  [[ -d "$SRC/$1" ]] || git clone --depth 1 --branch "$3" "$2" "$SRC/$1"
  [[ "$(git -C "$SRC/$1" describe --tags --exact-match 2>/dev/null)" == "$3" ]] || { echo "$SRC/$1 is not at $3" >&2; exit 2; }
}
xcm() { cm -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release "$@"; }
# The C / Objective-C dependencies (no C++: CMAKE_CXX_FLAGS would replace the toolchain's libc++ header flag): no build-machine paths in
# __FILE__ strings (SDL's asserts), nothing compiled in under the dependency prefix.
DEPFLAGS="-ffile-prefix-map=$SRC=. -ffile-prefix-map=$B=./build $THP8_MAC_AVAILABILITY_FLAGS"
xdep() { xcm "-DCMAKE_C_FLAGS=$DEPFLAGS" "-DCMAKE_OBJC_FLAGS=$DEPFLAGS" "$@"; }

step_sysroot() {
  : "${MAC_HOST:?set MAC_HOST to the ssh host of a Mac with the Command Line Tools and Homebrew llvm, molten-vk, vulkan-headers}"
  say "sysroot: SDK, compiler-rt builtins, MoltenVK 1.4.2, Vulkan-Headers 1.4.341 from $MAC_HOST"
  mkdir -p "$ROOT/sysroot" "$ROOT/rt" "$BREW"
  [[ -d "$THP8_MAC_SDK" ]] || ssh "$MAC_HOST" 'cd /Library/Developer/CommandLineTools/SDKs && tar -cf - MacOSX26.5.sdk' |
    tar -C "$ROOT/sysroot" -xf - 2>/dev/null
  [[ -f "$THP8_MAC_RT" ]] || scp -q "$MAC_HOST:/opt/homebrew/opt/llvm/lib/clang/*/lib/darwin/libclang_rt.osx.a" "$THP8_MAC_RT"
  # MoltenVK: Homebrew's bottle (minos 12.0, system frameworks only). 1.4.1 presented black (recomp/notes/macos-native.md).
  [[ -d "$MVK" && -d "$VKH" ]] || ssh "$MAC_HOST" 'cd /opt/homebrew/Cellar && tar -chf - molten-vk/1.4.2 vulkan-headers/1.4.341.0' |
    tar -C "$BREW" -xf - 2>/dev/null
  ls -la "$THP8_MAC_SDK/SDKSettings.json" "$THP8_MAC_RT" "$MVK/lib/libMoltenVK.dylib" "$VKH/include/vulkan/vulkan_core.h"
}

step_deps() {
  mkdir -p "$SRC" "$B" "$DEPS"
  say "deps: Vulkan-Loader $VULKAN_LOADER_TAG"
  clone Vulkan-Loader https://github.com/KhronosGroup/Vulkan-Loader.git "$VULKAN_LOADER_TAG"
  if [[ ! -f "$DEPS/lib/libvulkan.1.dylib" ]]; then
    # Homebrew's loader is minos 26.0; this one is built for the package's deployment target (THP8_MAC_MIN). No layers / ICDs are found from the
    # system on a player's Mac except through the paths the presenter sets (VK_DRIVER_FILES = the bundled MoltenVK_icd.json).
    # SYSCONFDIR /etc: the loader's compiled-in search root (else it is the dependency prefix's etc/).
    xdep -S "$SRC/Vulkan-Loader" -B "$B/vulkan-loader" -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_INSTALL_SYSCONFDIR=/etc \
      -DVULKAN_HEADERS_INSTALL_DIR="$VKH" -DVulkanHeaders_DIR="$VKH/share/cmake/VulkanHeaders" \
      -DBUILD_TESTS=OFF -DUPDATE_DEPS=OFF -DLOADER_CODEGEN=OFF -DBUILD_STATIC_LOADER=OFF
    build "$B/vulkan-loader"; cmake --install "$B/vulkan-loader"
  fi
  say "deps: SDL3 $SDL3_TAG (launcher; render on) -> $DEPS/launcher"
  clone SDL https://github.com/libsdl-org/SDL.git "$SDL3_TAG"
  if [[ ! -f "$DEPS/launcher/lib/libSDL3.0.dylib" ]]; then
    xdep -S "$SRC/SDL" -B "$B/sdl3-launcher" -DCMAKE_INSTALL_PREFIX="$DEPS/launcher" \
      -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF
    build "$B/sdl3-launcher"; cmake --install "$B/sdl3-launcher"
  fi
  say "deps: SDL3_image $SDL3_IMAGE_TAG (stb backend only; no ImageIO, no codec dylibs)"
  clone SDL_image https://github.com/libsdl-org/SDL_image.git "$SDL3_IMAGE_TAG"
  if [[ ! -f "$DEPS/launcher/lib/libSDL3_image.0.dylib" ]]; then
    xdep -S "$SRC/SDL_image" -B "$B/sdl3-image" -DCMAKE_INSTALL_PREFIX="$DEPS/launcher" -DSDL3_DIR="$DEPS/launcher/lib/cmake/SDL3" \
      -DSDLIMAGE_SAMPLES=OFF -DSDLIMAGE_TESTS=OFF -DSDLIMAGE_INSTALL=ON \
      -DSDLIMAGE_DEPS_SHARED=OFF -DSDLIMAGE_VENDORED=OFF \
      -DSDLIMAGE_BACKEND_STB=ON -DSDLIMAGE_BACKEND_IMAGEIO=OFF \
      -DSDLIMAGE_AVIF=OFF -DSDLIMAGE_JXL=OFF -DSDLIMAGE_TIF=OFF \
      -DSDLIMAGE_WEBP=OFF -DSDLIMAGE_JPG=ON -DSDLIMAGE_PNG=ON
    build "$B/sdl3-image"; cmake --install "$B/sdl3-image"
  fi
  say "deps: FreeType $FREETYPE_TAG (static, no png/zlib/bzip2/brotli/harfbuzz)"
  clone freetype https://github.com/freetype/freetype.git "$FREETYPE_TAG"
  if [[ ! -f "$DEPS/lib/libfreetype.a" ]]; then
    xdep -S "$SRC/freetype" -B "$B/freetype" -DCMAKE_INSTALL_PREFIX="$DEPS" -DBUILD_SHARED_LIBS=OFF \
      -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
    build "$B/freetype"; cmake --install "$B/freetype"
  fi
  ls -la "$DEPS/lib" "$DEPS/launcher/lib"
}

step_sdk() {
  say "sdk: rexglue-thp8 $(git -C "$SDK_SRC" rev-parse --short HEAD) ($(git -C "$SDK_SRC" branch --show-current)) Release -> $PREFIX"
  # The Linux prefix's flags (build-container/build.sh build_sdk) less -march=x86-64-v3; clang's arm64-apple-macos default CPU is
  # apple-m1, the oldest Apple Silicon. Vulkan: the cross-built loader + Homebrew's MoltenVK 1.4.2; VMA from the pinned Plume.
  xcm -S "$SDK_SRC" -B "$B/rexglue-sdk" -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_CXX_STANDARD=23 \
    -DREXGLUE_BUILD_TESTS=OFF \
    -DVulkan_INCLUDE_DIR="$VKH/include" -DVulkan_LIBRARY="$(readlink -f "$DEPS/lib/libvulkan.1.dylib")" \
    -DVulkan_MoltenVK_INCLUDE_DIR="$MVK/include" -DVulkan_MoltenVK_LIBRARY="$MVK/lib/libMoltenVK.dylib" \
    -DREXGLUE_VMA_INCLUDE_DIR="${PLUME:?set PLUME to the plume-thp8 checkout}/contrib/VulkanMemoryAllocator/include" "${SDK_CMAKE_EXTRA[@]}"
  build "$B/rexglue-sdk"
  cmake --install "$B/rexglue-sdk"
}

# The shader tools and codegen run on this host: the pinned glslang / spirv-val (toolchain-exact, hash-checked by the build) and the
# Linux prefix's rexglue (same SDK commit as the libraries' fork base; its output is platform neutral - SIMDe vectors, the physical
# offset is a rexbase compile definition).
TOOLS_EXACT="${TOOLS_EXACT:-}"
GAME_B="$B/game-release"
step_game() {
  say "game: thps_p8 + thps_p8_launch + thps_p8_pipeline_cook + bring-up shaders (Release) -> $GAME_B"
  [[ -f "$R/config/thps_p8_manifest.local.toml" && -f "$R/generated/upstream/sources.cmake" ]] ||
    { echo "game: needs recomp/config/thps_p8_manifest.local.toml and recomp/generated/upstream (run the Linux game build once for codegen)" >&2; exit 2; }
  # build.sh build_game's Release flags (-O2 -g, native presenter, the pinned Plume and shader tools) and the upstream generation;
  # zlib is the SDK's libz (no libz.a exists in a macOS SDK); no LTO / PGO (the PGO profile is x86-64 Linux training data).
  xcm -S "$R/build" -B "$GAME_B" \
    "-DCMAKE_C_FLAGS_RELEASE=-O2 -g -DNDEBUG" "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -g -DNDEBUG" \
    "-DCMAKE_OBJC_FLAGS_RELEASE=-O2 -g -DNDEBUG" "-DCMAKE_OBJCXX_FLAGS_RELEASE=-O2 -g -DNDEBUG" \
    -DTHPS_NATIVE_PRESENTER=ON -DTHPS_PLUME_SOURCE_DIR="$PLUME" \
    ${TOOLS_EXACT:+-DTHPS_GLSLANG="$TOOLS_EXACT/glslangValidator" -DTHPS_SPIRV_VAL="$TOOLS_EXACT/spirv-val"} \
    -DCMAKE_PREFIX_PATH="$PREFIX" -DTHPS_P8_SDK_GENERATION=upstream \
    -DTHPS_P8_REXGLUE_HOST_EXECUTABLE="${LINUX_SDK:?set LINUX_SDK to a Linux SDK prefix}/bin/rexglue" \
    -DTHPS_P8_ZLIB_STATIC="$THP8_MAC_SDK/usr/lib/libz.tbd" \
    -DTHPS_P8_PGO= -DTHPS_P8_LTO= "${GAME_CMAKE_EXTRA[@]}"
  build "$GAME_B" --target thps_p8 --target thps_p8_launch --target thps_p8_native_bringup_shaders --target thps_p8_pipeline_cook
}

step_gui() {
  say "gui: thps_p8_gui + Project8Recomp (SDL3 $SDL3_TAG / SDL3_image stb from $DEPS/launcher, static FreeType) -> $B/gui"
  # build.sh build_gui's flags. SDL3_DIR / SDL3_image_DIR name the launcher's own SDL (THPS_P8_GUI_ISOLATED_SDL keeps the SDK's out).
  xcm -S "$R/gui" -B "$B/gui" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DSDL3_DIR="$DEPS/launcher/lib/cmake/SDL3" -DSDL3_image_DIR="$DEPS/launcher/lib/cmake/SDL3_image" \
    -DFREETYPE_INCLUDE_DIRS="$DEPS/include/freetype2" -DFREETYPE_LIBRARY="$DEPS/lib/libfreetype.a" \
    -DTHPS_P8_GUI_EMBED_SOURCE_ASSET_PATH=OFF -DTHPS_P8_GUI_TEST_HOOKS=OFF
  build "$B/gui" --target thps_p8_gui --target Project8Recomp --target thps_p8_gui_assets
}

step_identify() {
  say "identify: thps_p8_identify (upstream SDK $PREFIX) -> $B/identify"
  # build.sh build_identify_release's flags.
  xcm -S "$R/identify" -B "$B/identify" "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG" "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG" \
    -DTHPS_P8_SDK_ROOT="$PREFIX"
  build "$B/identify" --target thps_p8_identify
}

step_translators() {
  # The first-launch translator and the in-game miss-path translator, compiled from the SDK source in place against the SDK build's
  # own glslang archives (as the Linux recomp/tmp/*-upstream trees, whose cache names /src/rexglue-sdk/out/linux-amd64).
  local id; id="thp8-upstream-2026-11-macos-arm64-$(git -C "$SDK_SRC" rev-parse --short=8 HEAD)"
  local t
  for t in thps_p8_translate:thps_p8_translate shader_translator:thp8-shader-translator; do
    say "translators: ${t#*:} (SDK identity $id) -> $B/${t%%:*}"
    xcm -S "$R/tools/${t%%:*}" -B "$B/${t%%:*}" -DCMAKE_PREFIX_PATH="$PREFIX" \
      -DTHP8_SDK_SOURCE="$SDK_SRC" -DTHP8_SDK_IDENTITY="$id" -DTHP8_SDK_ARCHIVE_DIR="$SDK_SRC/out/mac-arm64" \
      -DVulkan_INCLUDE_DIR="$VKH/include" -DVulkan_LIBRARY="$DEPS/lib/libvulkan.1.dylib"
    build "$B/${t%%:*}" --target "${t#*:}"
  done
}

step="${1:-all}"
for step in "${@:-all}"; do
  case "$step" in
    sysroot) step_sysroot ;;
    deps) step_deps ;;
    sdk) step_sdk ;;
    game) step_game ;;
    gui) step_gui ;;
    identify) step_identify ;;
    translators) step_translators ;;
    all) step_deps; step_sdk; step_game; step_gui; step_identify; step_translators ;;
    *) echo "unknown step $step" >&2; exit 2 ;;
  esac
done
say "done: ${*:-all}"
