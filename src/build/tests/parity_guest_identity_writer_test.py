"""Verify the real CPU writer using independent PNG, JSON and SHA readers."""

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def check(value, message):
    if not value:
        raise AssertionError(message)


def verify_png(path):
    data = path.read_bytes()
    check(data[:8] == b"\x89PNG\r\n\x1a\n", "PNG signature")
    offset = 8
    chunks = []
    compressed = bytearray()
    while offset < len(data):
        check(offset + 12 <= len(data), "complete PNG chunk header")
        size, kind = struct.unpack_from(">I4s", data, offset)
        check(offset + size + 12 <= len(data), "complete PNG chunk body")
        body = data[offset + 8 : offset + 8 + size]
        crc = struct.unpack_from(">I", data, offset + 8 + size)[0]
        check(zlib.crc32(kind + body) == crc, "PNG chunk CRC")
        chunks.append(kind)
        if kind == b"IHDR":
            check(struct.unpack(">IIBBBBB", body) == (2, 2, 8, 2, 0, 0, 0),
                  "dimensions and RGB8 encoding")
        elif kind == b"IDAT":
            compressed.extend(body)
        elif kind == b"IEND":
            check(size == 0, "empty PNG end chunk")
        offset += size + 12
    check(chunks == [b"IHDR", b"IDAT", b"IEND"], "PNG chunks and no trailing bytes")
    check(zlib.decompress(compressed) == bytes([
        0, 10, 20, 30, 40, 50, 60,
        0, 70, 80, 90, 100, 110, 120,
    ]), "actual RGB readback excludes X bytes and row padding")
    return data


def main():
    check(len(sys.argv) == 2, "writer executable required")
    with tempfile.TemporaryDirectory(prefix="thp8-guest-identity-writer-") as temporary:
        result = subprocess.run([sys.argv[1], temporary], timeout=30, check=False)
        if result.returncode == 77:
            return 77
        check(result.returncode == 0, "real writer contract tests")
        root = Path(temporary) / "success"
        raw = verify_png(root / "capture.png")
        sidecar = json.loads((root / "capture.identity.json").read_text())
        check(sidecar == {
            "schema": 1, "tap": "guest_output", "encoding": "rgb8_png",
            "run_id": "0123456789abcdef0123456789abcdef",
            "output_swap_serial": 9007199254740993, "refresh_generation": 53,
            "width": 2, "height": 2, "png": "capture.png",
            "bytes": len(raw), "sha256": hashlib.sha256(raw).hexdigest(),
        }, "sidecar exact identity and independent on-disk PNG hash")
        print("parity guest identity independent PNG/hash/sidecar checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
