#!/usr/bin/env bash
# Cross-build the rexglue-thp8 SDK for Windows x86-64 and install it as the prefix the Windows game links. Same flags as the Linux
# SDK (Release -O3, -march=x86-64-v3, C++23), plus the Windows toolchain.
#
# Usage: build_windows_sdk.sh [--fresh]   (env: WIN_ROOT, SDK_SRC = the SDK worktree, JOBS <= 6)
# Output: $WIN_ROOT/sdk-prefix (cmake --install). Ninja keeps going after errors (-k 0) so one pass lists every failure.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
WIN_ROOT="${WIN_ROOT:-$PORT_ROOT/win}"
SDK_SRC="${SDK_SRC:-$WIN_ROOT/sdk-wt}"
X="${THP8_XWIN:-$WIN_ROOT/xwin-sysroot}"; export THP8_XWIN="$X"   # the compiler wrappers in bin/ read it
B="${WIN_BUILD:-$WIN_ROOT/build}/sdk" P="${WIN_SDK_PREFIX:-$WIN_ROOT/sdk-prefix}"
JOBS="${JOBS:-6}"; (( JOBS <= 6 )) || JOBS=6
fresh=(); [[ "${1:-}" == --fresh ]] && fresh=(--fresh)
nice -n 19 cmake "${fresh[@]}" -S "$SDK_SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/windows-clang.cmake" -DTHP8_XWIN="$X" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_STANDARD=23 \
  -DREXGLUE_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX="$P" \
  -DVulkan_INCLUDE_DIR="$X/vulkan/include" -DVulkan_LIBRARY="$X/vulkan/lib/vulkan-1.lib"
nice -n 19 ninja -C "$B" -j "$JOBS" -k 0
cmake --install "$B"
