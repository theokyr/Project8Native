#!/usr/bin/env python3
"""Fetch the Microsoft Visual C++ runtime DLLs (msvcp140*.dll, vcruntime140*.dll, concrt140.dll) the Windows build links against, for
app-local deployment beside the executables (Microsoft's documented "app-local" option; the DLLs are in the VC++ redistributable).

They come from the same Visual Studio channel manifest xwin used for the sysroot (xwin caches it as <cache>/dl/pkg_manifest_*.vsman):
the package Microsoft.VC.<toolset>.CRT.Redist.X64.base, whose CRT version matches the sysroot's crt/ (14.44 for xwin 0.10.0). The vsix
is a zip; its sha256 is checked against the manifest before anything is extracted.

  fetch_vc_redist.py --cache <xwin cache dir> --out <sysroot>/redist/x64
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import urllib.request
import zipfile
from pathlib import Path

WANT_PREFIXES = ("msvcp140", "vcruntime140", "concrt140")
# The debug runtimes (msvcp140d.dll, vcruntime140_1d.dll, ...) are in the same vsix but are not redistributable: never extracted.
DEBUG = re.compile(r"(140d|_\dd|threadsd)(\.dll|_)", re.IGNORECASE)


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--cache", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--toolset", default="14.44")
    a = p.parse_args()
    manifests = sorted((a.cache / "dl").glob("pkg_manifest_*.vsman"))
    if not manifests:
        print(f"fetch_vc_redist: no pkg_manifest_*.vsman under {a.cache / 'dl'} (run xwin first)", file=sys.stderr)
        return 2
    data = json.loads(manifests[-1].read_text())
    wanted = None
    for package in data["packages"]:
        pid = package["id"]
        if pid.startswith(f"Microsoft.VC.{a.toolset}.") and pid.endswith(".CRT.Redist.X64.base"):
            wanted = package
            break
    if wanted is None:
        print(f"fetch_vc_redist: no Microsoft.VC.{a.toolset}.*.CRT.Redist.X64.base in {manifests[-1].name}", file=sys.stderr)
        return 2
    payload = wanted["payloads"][0]
    vsix = a.cache / "dl" / payload["fileName"]
    if not vsix.exists():
        print(f"==> downloading {payload['fileName']} ({wanted['version']})")
        with urllib.request.urlopen(payload["url"]) as response:
            vsix.write_bytes(response.read())
    digest = hashlib.sha256(vsix.read_bytes()).hexdigest()
    if digest != payload["sha256"].lower():
        print(f"fetch_vc_redist: {vsix} sha256 {digest} != manifest {payload['sha256']}", file=sys.stderr)
        return 1
    a.out.mkdir(parents=True, exist_ok=True)
    got = []
    with zipfile.ZipFile(vsix) as z:
        for name in z.namelist():
            base = name.rsplit("/", 1)[-1]
            if base.lower().endswith(".dll") and base.lower().startswith(WANT_PREFIXES) and not DEBUG.search(base) and "/x64/" in name.replace("%20", " ").lower():
                (a.out / base).write_bytes(z.read(name))
                got.append(base)
    (a.out / "VERSION.txt").write_text(f"{wanted['id']} {wanted['version']} sha256 {digest}\n")
    print(f"==> {a.out}: {' '.join(sorted(got))}")
    return 0 if got else 1


if __name__ == "__main__":
    sys.exit(main())
