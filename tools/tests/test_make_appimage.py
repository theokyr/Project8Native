"""make_appimage.py on a synthetic release archive: byte-reproducible, the archive's program files plus the entry files, pins enforced."""

from __future__ import annotations

import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import make_appimage  # noqa: E402

PINS = json.loads((make_appimage.DIST / "pins.json").read_text())
MKSQUASHFS = Path(os.environ.get("MKSQUASHFS") or make_appimage.TOOLS / f"squashfs-tools-{PINS['squashfs_tools']['version']}" / "bin" / "mksquashfs")
pytestmark = pytest.mark.skipif(not MKSQUASHFS.is_file() or not shutil.which("zstd"),
                                reason="pinned mksquashfs not built (squashfs_tools.sh) or no zstd")
EPOCH = 1_796_940_446


def make_archive(tmp: Path, version: str = "9.9.9-test", tamper: bool = False) -> Path:
    top = f"Project8Native-{version}-linux-x86_64"
    files = {"thps_p8_gui": (b"\x7fELF gui", 0o755), "README.txt": (b"read me\n", 0o644),
             "install/thps-p8-run": (b"#!/bin/sh\n", 0o755), "install/icon.png": (b"\x89PNG icon", 0o644),
             "assets/ui/shell.rml": (b"<rml/>", 0o644)}
    manifest = "".join(f"{hashlib.sha256(d).hexdigest()}  {rel}\n" for rel, (d, _) in sorted(files.items()))
    files["FILES.sha256"] = (manifest.encode(), 0o644)
    if tamper:
        files["README.txt"] = (b"changed\n", 0o644)
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tf:
        def add(name, data=None, mode=0o755, kind=tarfile.DIRTYPE, link=""):
            ti = tarfile.TarInfo(name)
            ti.mtime, ti.type, ti.mode, ti.linkname = EPOCH, kind, mode, link
            if data is not None:
                ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data) if data is not None else None)
        add(top)
        for d in ("assets", "assets/ui", "install"):
            add(f"{top}/{d}")
        for rel, (data, mode) in sorted(files.items()):
            add(f"{top}/{rel}", data, mode, tarfile.REGTYPE)
        add(f"{top}/libx.so", None, 0o777, tarfile.SYMTYPE, "thps_p8_gui")
    out = tmp / f"{top}.tar.zst"
    out.write_bytes(subprocess.run(["zstd", "-q", "-c"], input=raw.getvalue(), capture_output=True, check=True).stdout)
    return out


def fake_runtime(tmp: Path) -> tuple[Path, Path]:
    runtime = tmp / "runtime"
    runtime.write_bytes(b"\x7fELF fake runtime\n")
    pins = json.loads(json.dumps(PINS))
    pins["runtime"]["sha256"] = hashlib.sha256(runtime.read_bytes()).hexdigest()
    pins_file = tmp / "pins.json"
    pins_file.write_text(json.dumps(pins))
    return runtime, pins_file


def build(tmp: Path, archive: Path, name: str, **kw) -> Path:
    runtime, pins_file = fake_runtime(tmp)
    return make_appimage.build(archive, tmp / name, workdir=tmp / f"work-{name}", runtime=str(runtime), mksquashfs=str(MKSQUASHFS),
                               pins_file=pins_file, **kw)


def test_two_builds_are_identical_and_hold_the_program_files(tmp_path: Path):
    archive = make_archive(tmp_path)
    a = build(tmp_path, archive, "a")
    b = build(tmp_path, archive, "b")
    assert a.name == "Project8Native-9.9.9-test-linux-x86_64.AppImage"
    assert a.read_bytes() == b.read_bytes()
    assert os.access(a, os.X_OK)
    assert a.read_bytes().startswith(b"\x7fELF fake runtime\n")
    sums = (tmp_path / "a" / "SHA256SUMS").read_text()
    assert sums == f"{hashlib.sha256(a.read_bytes()).hexdigest()}  {a.name}\n"
    offset = len(b"\x7fELF fake runtime\n")
    listing = subprocess.run([str(MKSQUASHFS.with_name("unsquashfs")), "-o", str(offset), "-lln", str(a)],
                             capture_output=True, text=True, check=True, env={**os.environ, "TZ": "UTC"}).stdout
    names = {line.split()[-1] if "->" not in line else line.split()[-3] for line in listing.splitlines() if "squashfs-root" in line}
    for rel in ("AppRun", "project8native.desktop", "project8native.png", ".DirIcon", "thps_p8_gui", "install/thps-p8-run",
                "FILES.sha256", "libx.so", "usr/share/icons/hicolor/256x256/apps/project8native.png"):
        assert f"squashfs-root/{rel}" in names, rel
    assert " 0/0 " in listing and "2026-12-10 22:07" in listing  # root-owned, time stamps = the archive's


def test_epoch_changes_the_bytes(tmp_path: Path):
    archive = make_archive(tmp_path)
    a = build(tmp_path, archive, "a")
    b = build(tmp_path, archive, "b", epoch=EPOCH + 1)
    assert a.read_bytes() != b.read_bytes()


def test_refuses_a_tree_that_does_not_match_its_manifest(tmp_path: Path):
    with pytest.raises(make_appimage.AppImageError, match="FILES.sha256"):
        build(tmp_path, make_archive(tmp_path, tamper=True), "a")


def test_refuses_a_runtime_that_is_not_the_pin(tmp_path: Path):
    runtime = tmp_path / "other-runtime"
    runtime.write_bytes(b"not the pinned runtime")
    with pytest.raises(make_appimage.AppImageError, match="pin"):
        make_appimage.build(make_archive(tmp_path), tmp_path / "a", workdir=tmp_path / "w", runtime=str(runtime),
                            mksquashfs=str(MKSQUASHFS))
