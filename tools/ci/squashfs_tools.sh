#!/usr/bin/env bash
# Build the pinned squashfs-tools (src/dist/appimage/pins.json) that make_appimage.py uses, user-local.
#
#   squashfs_tools.sh [--container] [PREFIX]
#
# PREFIX (default ~/.cache/project8native-appimage-tools/squashfs-tools-<version>) gets bin/mksquashfs and bin/unsquashfs.
# The tarball is downloaded once to <PREFIX>/../downloads and verified against the pin before every build.
# libzstd and zlib are linked statically, so the compressor that makes the image is the build host's Ubuntu 24.04 libzstd
# (1.5.5), not whatever the machine running mksquashfs has: the same pinned image builds the same bytes anywhere.
#
#   --container   build inside an Ubuntu 24.04 container image (PORTABLE_BUILD_IMAGE). Without it the build runs on this
#                 machine, which must be Ubuntu 24.04 with libzstd-dev and zlib1g-dev (the CI runner).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# pins.json: src/dist/appimage.
PINS="${APPIMAGE_PINS:-}"
if [[ -z "$PINS" ]]; then
  for c in "$HERE/../../dist/appimage/pins.json" "$HERE/../../src/dist/appimage/pins.json"; do
    [[ -f "$c" ]] && { PINS="$c"; break; }
  done
fi
[[ -f "$PINS" ]] || { echo "squashfs_tools: no pins.json (set APPIMAGE_PINS)" >&2; exit 2; }
pin() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["squashfs_tools"][sys.argv[2]])' "$PINS" "$1"; }
VER=$(pin version); URL=$(pin url); SHA=$(pin sha256)

CONTAINER=0
[[ "${1:-}" == --container ]] && { CONTAINER=1; shift; }
PREFIX="${1:-${APPIMAGE_TOOLS:-$HOME/.cache/project8native-appimage-tools}/squashfs-tools-$VER}"
mkdir -p "$PREFIX"
PREFIX="$(cd "$PREFIX" && pwd)"
DL="$(dirname "$PREFIX")/downloads"
TARBALL="$DL/squashfs-tools-$VER.tar.gz"

mkdir -p "$DL"
if [[ ! -f "$TARBALL" ]]; then
  curl -fsSL -o "$TARBALL.part" "$URL"
  mv "$TARBALL.part" "$TARBALL"
fi
echo "$SHA  $TARBALL" | sha256sum -c --quiet - || { echo "squashfs_tools: $TARBALL does not match the pin" >&2; exit 1; }

if [[ "$CONTAINER" == 1 ]]; then
  IMAGE="${PORTABLE_BUILD_IMAGE:-localhost/gp-portable-build:ubuntu24.04-vulkansdk}"
  ENGINE="$(command -v podman || command -v docker)"
  USERNS=(); [[ "$(basename "$ENGINE")" == podman ]] && USERNS=(--userns=keep-id)
  exec "$ENGINE" run --rm "${USERNS[@]}" --network=none --entrypoint /bin/bash \
    -v "$HERE/squashfs_tools.sh:/work/squashfs_tools.sh:ro" -v "$PINS:/work/pins.json:ro" \
    -v "$DL:/work/downloads:ro" -v "$PREFIX:/work/prefix" -e APPIMAGE_PINS=/work/pins.json \
    "$IMAGE" -c 'mkdir -p /tmp/p/downloads && cp /work/downloads/squashfs-tools-* /tmp/p/downloads/ && bash /work/squashfs_tools.sh /tmp/p/squashfs && cp -a /tmp/p/squashfs/. /work/prefix/'
fi

# shellcheck source=/dev/null
. /etc/os-release
[[ "${ID:-}" == ubuntu && "${VERSION_ID:-}" == 24.04 ]] || echo "squashfs_tools: warning: not Ubuntu 24.04 (${PRETTY_NAME:-unknown}); the image bytes may differ from the release" >&2
for a in /usr/lib/x86_64-linux-gnu/libzstd.a /usr/lib/x86_64-linux-gnu/libz.a; do
  [[ -f "$a" ]] || { echo "squashfs_tools: $a missing (install libzstd-dev zlib1g-dev)" >&2; exit 1; }
done
WORK="$(mktemp -d)"
trap 'rm -rf -- "$WORK"' EXIT
tar -xzf "$TARBALL" -C "$WORK"
make -C "$WORK/squashfs-tools-$VER/squashfs-tools" -j"$(nproc)" \
  GZIP_SUPPORT=1 ZSTD_SUPPORT=1 XZ_SUPPORT=0 LZMA_XZ_SUPPORT=0 LZO_SUPPORT=0 LZ4_SUPPORT=0 \
  LIBS="-lpthread -lm -Wl,-Bstatic -lzstd -lz -Wl,-Bdynamic" mksquashfs unsquashfs >/dev/null
mkdir -p "$PREFIX/bin"
install -m 0755 "$WORK/squashfs-tools-$VER/squashfs-tools/mksquashfs" "$WORK/squashfs-tools-$VER/squashfs-tools/unsquashfs" "$PREFIX/bin/"
if grep -q 'libzstd\|libz\.so' <<<"$(ldd "$PREFIX/bin/mksquashfs")"; then
  echo "squashfs_tools: mksquashfs links libzstd/libz dynamically" >&2; exit 1
fi
"$PREFIX/bin/mksquashfs" -version | head -1
echo "squashfs_tools: $PREFIX/bin/mksquashfs"
