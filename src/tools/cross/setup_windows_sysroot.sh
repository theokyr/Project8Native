#!/usr/bin/env bash
# Fetch the Microsoft CRT and Windows SDK so Windows binaries can be built on
# Linux, and fix the two things that always bite on a case-sensitive filesystem.
#
# Why this exists: the published rexglue SDK exports MSVC-mangled C++ with MSVC
# STL types in its interface, so mingw-w64 cannot link against it at any
# optimisation level or flag combination. The only route to a Windows build
# without a Windows machine is clang targeting the MSVC ABI, and that needs
# Microsoft's own headers and import libraries.
#
# xwin downloads them from Microsoft's servers under their redistributable
# licence; it accepts that licence on your behalf when you pass --accept-license,
# so read it if that matters to you.
#
#   recomp/tools/cross/setup_windows_sysroot.sh   (SYSROOT=<dir> overrides; default $THP8_PORT_ROOT/win/xwin-sysroot)

set -euo pipefail

SYSROOT="${SYSROOT:-$PORT_ROOT/win/xwin-sysroot}"
# Cache and sysroot must share a filesystem: xwin moves files into place rather
# than copying, and a cross-device move fails partway leaving an empty sysroot
# that looks like a successful run.
CACHE="${CACHE:-$(dirname "$SYSROOT")/xwin-cache}"

if ! command -v xwin >/dev/null 2>&1; then
  if command -v cargo >/dev/null 2>&1; then
    echo "==> installing xwin"
    cargo install xwin --locked
  else
    echo "xwin is not installed and cargo is not available." >&2
    echo "Install Rust, or install xwin by hand, then re-run." >&2
    exit 1
  fi
fi
XWIN="$(command -v xwin || echo "$HOME/.cargo/bin/xwin")"

for tool in clang-cl lld-link llvm-lib llvm-rc; do
  command -v "$tool" >/dev/null || { echo "missing $tool (install LLVM)" >&2; exit 1; }
done

mkdir -p "$(dirname "$SYSROOT")" "$CACHE"

echo "==> fetching the Microsoft CRT and Windows SDK into $SYSROOT"
if [ -e "$SYSROOT/crt" ]; then
  echo "$SYSROOT already holds a sysroot; remove it by hand to refetch" >&2; exit 1
fi
"$XWIN" --accept-license --arch x86_64 --cache-dir "$CACHE" splat --output "$SYSROOT"

# xwin lowercases every header. The SDK's own sources include some of them with
# their Windows casing, which is fine on a case-insensitive filesystem and fatal
# here. Symlink the spellings that are actually used.
echo "==> adding case-variant header symlinks"
for name in ObjBase.h SDKDDKVer.h Windows.h WinSock2.h WS2tcpip.h DXProgrammableCapture.h; do
# shellcheck disable=SC2018,SC2019  # ASCII file names only
  lower="$(printf '%s' "$name" | tr 'A-Z' 'a-z')"
  for dir in "$SYSROOT/sdk/include/um" "$SYSROOT/sdk/include/shared" "$SYSROOT/sdk/include/ucrt"; do
    if [ -f "$dir/$lower" ] && [ ! -e "$dir/$name" ]; then
      ln -s "$lower" "$dir/$name"
      echo "    $(basename "$dir")/$name"
    fi
  done
done

# 128-bit division helpers. clang lowers `unsigned __int128` division to
# compiler-rt calls, and distributions ship compiler-rt for their own platform
# only - so a Linux host has no Windows copy and the SDK fails to link with
# `undefined symbol: __udivti3`, from the single 128-bit divide in the
# runtime's clock code. windows-msvc.cmake links this if it is present.
#
# This step used to be missing while the toolchain file's comment claimed it
# existed, so a clean machine following the documented build got all the way to
# the final link before failing on a symbol with no obvious owner.
echo "==> building the 128-bit division helpers"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=/dev/null
[ -f "$HERE/defaults.private.sh" ] && . "$HERE/defaults.private.sh"   # this workspace's paths (not published)
PORT_ROOT="${THP8_PORT_ROOT:-$PWD/thp8-port}"
mkdir -p "$SYSROOT/lib"
TMPOBJ="$SYSROOT/obj"   # kept, never removed by path
mkdir -p "$TMPOBJ"
clang-cl --target=x86_64-pc-windows-msvc -march=x86-64-v3 /MD /c \
  "$HERE/msvc_compat_builtins.c" "/Fo:$TMPOBJ/msvc_compat_builtins.obj" \
  /imsvc"$SYSROOT/crt/include" /imsvc"$SYSROOT/sdk/include/ucrt" \
  /imsvc"$SYSROOT/sdk/include/um" /imsvc"$SYSROOT/sdk/include/shared" >/dev/null
llvm-lib "/OUT:$SYSROOT/lib/thps_msvc_compat.lib" "$TMPOBJ/msvc_compat_builtins.obj" >/dev/null
echo "    $SYSROOT/lib/thps_msvc_compat.lib"

# Vulkan for the Windows port: the headers of the Vulkan SDK the Linux game is built with (1.4.363.1, from the vulkansdk build image,
# VMA and volk included) and an import library for vulkan-1.dll made from vulkan-1.def. The loader itself comes with the GPU driver.
echo "==> Vulkan headers (vulkansdk image) and vulkan-1.lib"
IMAGE="${UPPORT_IMAGE:-localhost/gp-portable-build:ubuntu24.04-vulkansdk}"
mkdir -p "$SYSROOT/vulkan/include" "$SYSROOT/vulkan/lib"
if [ ! -f "$SYSROOT/vulkan/include/vma/vk_mem_alloc.h" ]; then
  if [ -n "${VULKAN_SDK:-}" ]; then   # an installed LunarG Vulkan SDK (its x86_64 folder)
    cp -a "$VULKAN_SDK/include/." "$SYSROOT/vulkan/include/"
  else
    podman run --rm --userns=keep-id --entrypoint /bin/bash -v "$SYSROOT/vulkan:/out" "$IMAGE" \
      -c 'cp -a /opt/vulkansdk/1.4.363.1/x86_64/include/. /out/include/'
  fi
fi
llvm-dlltool -m i386:x86-64 -d "$HERE/vulkan-1.def" -l "$SYSROOT/vulkan/lib/vulkan-1.lib"

# The VC++ runtime DLLs for app-local deployment (Microsoft's redistributable, same manifest as the CRT above).
echo "==> VC++ runtime DLLs (app-local)"
python3 "$HERE/fetch_vc_redist.py" --cache "$CACHE" --out "$SYSROOT/redist/x64"

cat <<EOF

Sysroot ready: $SYSROOT

Build with:
  cmake -S <dir> -B <build> -G Ninja \\
    -DCMAKE_TOOLCHAIN_FILE=recomp/tools/cross/windows-clang.cmake \\
    -DTHP8_XWIN=$SYSROOT

The cache ($CACHE) is about 1.7 GB; keep it if fetch_vc_redist.py may run again (it reads its manifest).
EOF
