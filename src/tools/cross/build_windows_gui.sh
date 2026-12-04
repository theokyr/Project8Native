#!/usr/bin/env bash
# Cross-build the Windows launcher (thps_p8_gui.exe, Project8Recomp.exe) and the disc worker (thps_p8_identify.exe).
#
# The launcher: tools/build-container/build.sh build_gui's flags (test hooks OFF, no embedded source asset path), SDL3 / SDL3_image from
# the Windows deps prefix (SDL3_DIR / SDL3_image_DIR, the GUI's isolation rule), FreeType static from the same prefix, RmlUi at the
# pinned commit from a local clone (FETCHCONTENT_SOURCE_DIR_RMLUI; the commit is checked). Must NOT see the SDK prefix.
# The disc worker: build.sh build_identify_release (Release -O2) against the Windows SDK prefix.
#
# The first-launch translators (thps_p8_translate.exe, thp8-shader-translator.exe): recomp/tools/thps_p8_translate/build_upstream.sh's
# flags against the Windows SDK prefix, the SDK worktree's sources and its glslang archives (out/win-amd64).
#
# Usage: build_windows_gui.sh [gui|identify|translators|all]   (env: WIN_ROOT, JOBS <= 6)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
R="$(cd "$HERE/../.." && pwd)"   # the source root: recomp/ here, src/ in the public tree
WIN_ROOT="${WIN_ROOT:-$PORT_ROOT/win}"
X="${THP8_XWIN:-$WIN_ROOT/xwin-sysroot}"; export THP8_XWIN="$X"   # the compiler wrappers in bin/ read it
SDK="${WIN_SDK_PREFIX:-$WIN_ROOT/sdk-prefix}" DEPS="$WIN_ROOT/deps" SRC="$WIN_ROOT/src"
BR="${WIN_BUILD:-$WIN_ROOT/build}"
JOBS="${JOBS:-6}"; (( JOBS <= 6 )) || JOBS=6
RMLUI_COMMIT=588874489295b5dcd13d9eaa002ea2d73b8addbf   # recomp/gui/CMakeLists.txt THPS_P8_RMLUI_COMMIT
step="${1:-all}"
tc=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/windows-clang.cmake" -DTHP8_XWIN="$X")
if [[ "$step" == gui || "$step" == all ]]; then
  [[ -d "$SRC/RmlUi/.git" ]] || git clone -q https://github.com/mikke89/RmlUi.git "$SRC/RmlUi"
  [[ "$(git -C "$SRC/RmlUi" rev-parse HEAD)" == "$RMLUI_COMMIT" ]] || git -C "$SRC/RmlUi" checkout -q "$RMLUI_COMMIT"
  B="$BR/gui"
  nice -n 19 cmake -S "$R/gui" -B "$B" "${tc[@]}" -DTHP8_WIN_DEPS="$DEPS" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo '-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG' '-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG' \
    '-DCMAKE_CXX_FLAGS=-DNOMINMAX -D_CRT_SECURE_NO_WARNINGS' -DSDL3_DIR="$DEPS/cmake" -DSDL3_image_DIR="$DEPS/cmake" -DFREETYPE_INCLUDE_DIRS="$DEPS/include/freetype2" \
    -DFREETYPE_LIBRARY="$DEPS/lib/freetype.lib" -DFETCHCONTENT_SOURCE_DIR_RMLUI="$SRC/RmlUi" -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    -DTHPS_P8_GUI_EMBED_SOURCE_ASSET_PATH=OFF -DTHPS_P8_GUI_TEST_HOOKS=OFF -DBUILD_TESTING=OFF
  nice -n 19 cmake --build "$B" --parallel "$JOBS" --target thps_p8_gui --target Project8Recomp -- -k 0
fi
if [[ "$step" == identify || "$step" == all ]]; then
  B="$BR/identify"
  nice -n 19 cmake -S "$R/identify" -B "$B" "${tc[@]}" "-DTHP8_WIN_DEPS=$SDK;$DEPS" \
    -DCMAKE_BUILD_TYPE=Release '-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG' '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG' \
    -DTHPS_P8_SDK_ROOT="$SDK" -DCMAKE_PREFIX_PATH="$SDK" -Drexglue_DIR="$SDK/lib/cmake/rexglue" -DSDL3_DIR="$SDK/cmake"
  nice -n 19 cmake --build "$B" --parallel "$JOBS" -- -k 0
fi
if [[ "$step" == translators || "$step" == all ]]; then
  SDK_SRC="${SDK_SRC:-$WIN_ROOT/sdk-wt}"
  for t in thps_p8_translate shader_translator; do
    B="$BR/$t"
    nice -n 19 cmake -S "$R/tools/$t" -B "$B" "${tc[@]}" "-DTHP8_WIN_DEPS=$SDK;$DEPS" \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$SDK" -Drexglue_DIR="$SDK/lib/cmake/rexglue" -DSDL3_DIR="$SDK/cmake" \
      -DTHP8_SDK_SOURCE="$SDK_SRC" -DTHP8_SDK_ARCHIVE_DIR="$SDK_SRC/out/win-amd64" -DTHP8_SDK_IDENTITY=thp8-upstream-2026-11-portable \
      -DVulkan_INCLUDE_DIR="$X/vulkan/include" -DVulkan_LIBRARY="$X/vulkan/lib/vulkan-1.lib"
    nice -n 19 cmake --build "$B" --parallel "$JOBS" -- -k 0
  done
fi
