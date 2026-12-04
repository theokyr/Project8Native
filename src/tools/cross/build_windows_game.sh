#!/usr/bin/env bash
# Cross-build the Windows x86-64 player (thps_p8.exe + thps_p8_launch.exe + thps_p8_pipeline_cook.exe + the bring-up shaders) from this
# checkout against the Windows SDK prefix (build_windows_sdk.sh) and third-party prefix (build_windows_deps.sh).
#
# The flags are the Linux release's: Release, the native presenter with the pinned Plume, THPS_P8_SDK_GENERATION=upstream,
# THPS_P8_ISA=x86-64-v3, THPS_P8_LTO=thin-all, and THPS_P8_PGO=use when PGO_PROFILE names the Linux build's profile (functions whose IR
# matches take it, the rest build unprofiled). Differences, all forced
# by the target: no -mcmodel (COFF x86-64 has one model), no -g (no PDB is shipped; the codegen is the same), the codegen tool is the
# Linux SDK prefix's native rexglue (cross-compile-needs-host-native-codegen), and the shader tools run on the host.
#
# Usage: build_windows_game.sh [targets...]   (env: WIN_ROOT, JOBS <= 6, WIN_GAME_BUILD = build dir, PGO_PROFILE, LINUX_SDK_PREFIX)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
R="$(cd "$HERE/../.." && pwd)"   # the source root: recomp/ here, src/ in the public tree
WIN_ROOT="${WIN_ROOT:-$PORT_ROOT/win}"
X="${THP8_XWIN:-$WIN_ROOT/xwin-sysroot}"; export THP8_XWIN="$X"   # the compiler wrappers in bin/ read it
SDK="${WIN_SDK_PREFIX:-$WIN_ROOT/sdk-prefix}" DEPS="$WIN_ROOT/deps"
B="${WIN_GAME_BUILD:-${WIN_BUILD:-$WIN_ROOT/build}/game}"
JOBS="${JOBS:-6}"; (( JOBS <= 6 )) || JOBS=6
LINUX_SDK_PREFIX="${LINUX_SDK_PREFIX:?set LINUX_SDK_PREFIX to a Linux SDK prefix (its bin/rexglue runs codegen)}"
PGO_PROFILE="${PGO_PROFILE:-}"
PLUME="${THPS_PLUME_SOURCE_DIR:?set THPS_PLUME_SOURCE_DIR to the plume-thp8 checkout}"
# The pinned shader tools (glslangValidator / spirv-val, hash-checked by native_renderer.cmake); host binaries, read only.
TOOLS="${THPS_SHADER_TOOLS:-}"   # optional
[[ -x "$LINUX_SDK_PREFIX/bin/rexglue" ]] || { echo "build_windows_game: no native rexglue at $LINUX_SDK_PREFIX/bin" >&2; exit 2; }
[[ -f "$SDK/lib/cmake/rexglue/rexglueConfig.cmake" ]] || { echo "build_windows_game: no Windows SDK prefix at $SDK" >&2; exit 2; }
pgo=(-DTHPS_P8_PGO=)
[[ -f "$PGO_PROFILE" ]] && pgo=(-DTHPS_P8_PGO=use "-DTHPS_P8_PGO_PROFILE=$PGO_PROFILE")
targets=("$@"); (( ${#targets[@]} )) || targets=(thps_p8 thps_p8_launch thps_p8_native_bringup_shaders thps_p8_pipeline_cook)
# Codegen's function-to-file partition is sticky (generated/upstream/codegen.partition.json, kept from the previous run): a fresh run
# partitions differently and the generated files differ from the release's. PARTITION_FROM seeds it from the Linux release build's tree
# so the generated sources match that build's byte for byte.
GEN="$R/generated/upstream"
PARTITION_FROM="${PARTITION_FROM:-}"
if [[ ! -f "$GEN/codegen.partition.json" && -f "$PARTITION_FROM" ]]; then mkdir -p "$GEN" && cp "$PARTITION_FROM" "$GEN/codegen.partition.json"; fi
nice -n 19 cmake -S "$R/build" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/windows-clang.cmake" -DTHP8_XWIN="$X" \
  "-DTHP8_WIN_DEPS=$DEPS;$SDK" "-DCMAKE_PREFIX_PATH=$SDK;$DEPS" -Drexglue_DIR="$SDK/lib/cmake/rexglue" -DSDL3_DIR="$SDK/cmake" \
  -DCMAKE_BUILD_TYPE=Release '-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG' '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG' \
  -DTHPS_NATIVE_PRESENTER=ON -DTHPS_PLUME_SOURCE_DIR="$PLUME" ${TOOLS:+-DTHPS_GLSLANG="$TOOLS/glslangValidator" -DTHPS_SPIRV_VAL="$TOOLS/spirv-val"} \
  -DTHPS_P8_SDK_GENERATION=upstream -DTHPS_P8_REXGLUE_HOST_EXECUTABLE="$LINUX_SDK_PREFIX/bin/rexglue" \
  -DTHPS_P8_ISA=x86-64-v3 -DTHPS_P8_LTO=thin-all "${pgo[@]}" -DTHPS_P8_UPSTREAM_PLAIN_HOST_ALLOC=OFF \
  -DVulkan_INCLUDE_DIR="$X/vulkan/include" -DVulkan_LIBRARY="$X/vulkan/lib/vulkan-1.lib"
t=(); for x in "${targets[@]}"; do t+=(--target "$x"); done
nice -n 19 cmake --build "$B" --parallel "$JOBS" "${t[@]}" -- -k 0
