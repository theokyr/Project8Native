#!/usr/bin/env python3
"""Make Project8Native-<VERSION>-linux-x86_64.AppImage from the Linux release archive (+ SHA256SUMS).

The AppImage carries exactly the archive's program files (checked against its FILES.sha256), plus the AppImage entry files from
src/dist/appimage: AppRun (runs install/thps-p8-run against the read-only mount), project8native.desktop, the icon (a copy of
install/icon.png), .DirIcon (a link to it) and the same icon at usr/share/icons/hicolor/256x256/apps/project8native.png, where the
AppImage desktop-integration spec (and tools that follow it) look. Identical files: the squashfs stores the bytes once. It is a type 2 AppImage: the pinned static runtime (no libfuse2 needed) followed by a zstd squashfs.
No update information is embedded: the launcher makes no network requests, and updating is replacing the file.

Reproducible: the squashfs is made by the pinned squashfs-tools (tools/ci/squashfs_tools.sh) with every inode owned by
root, every time stamp and the filesystem time set to SOURCE_DATE_EPOCH (default: the archive's own entry time, which the packager set
to the commit time), no xattrs, sorted directories (mksquashfs sorts), and the reproducible block order (-reproducible). The same archive
gives the same AppImage bytes.

    make_appimage.py --archive Project8Native-<v>-linux-x86_64.tar.zst [--out DIR]

Release packaging runs this after it writes the Linux archive.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
# AppRun, the desktop file and pins.json: src/dist/appimage.
DIST = next((d for d in (HERE.parent / "dist" / "appimage", HERE.parent / "src" / "dist" / "appimage") if d.is_dir()),
            HERE.parent / "dist" / "appimage")
TOOLS = Path(os.environ.get("APPIMAGE_TOOLS") or Path.home() / ".cache" / "project8native-appimage-tools")
HICOLOR_ICON = "usr/share/icons/hicolor/256x256/apps/project8native.png"
ENTRY_FILES = ("AppRun", "project8native.desktop", "project8native.png", ".DirIcon", "usr")
SQUASHFS_OPTIONS = ["-noappend", "-comp", "zstd", "-Xcompression-level", "19", "-b", "1M", "-all-root", "-no-xattrs",
                    "-reproducible", "-no-progress", "-quiet"]


class AppImageError(Exception):
    pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def load_pins(path: Path) -> dict:
    return json.loads(path.read_text())


def ensure_runtime(pins: dict, explicit: str | None) -> Path:
    """The pinned type 2 runtime, downloaded once to the tools cache; its sha256 is checked on every use."""
    pin = pins["runtime"]
    path = Path(explicit) if explicit else TOOLS / "downloads" / f"runtime-x86_64-{pin['release']}"
    if not path.is_file():
        if explicit:
            raise AppImageError(f"no runtime at {path}")
        path.parent.mkdir(parents=True, exist_ok=True)
        part = path.with_name(path.name + ".part")
        with urllib.request.urlopen(pin["url"], timeout=60) as r, open(part, "wb") as f:
            shutil.copyfileobj(r, f)
        os.replace(part, path)
    got = sha256_file(path)
    if got != pin["sha256"]:
        raise AppImageError(f"runtime {path} is {got}, the pin is {pin['sha256']} ({pin['project']} {pin['release']})")
    return path


def ensure_mksquashfs(pins: dict, explicit: str | None) -> Path:
    version = pins["squashfs_tools"]["version"]
    path = Path(explicit or os.environ.get("MKSQUASHFS") or TOOLS / f"squashfs-tools-{version}" / "bin" / "mksquashfs")
    if not path.is_file():
        raise AppImageError(f"no mksquashfs at {path}: build the pinned one with squashfs_tools.sh (--container on a non-Ubuntu host)")
    out = subprocess.run([str(path), "-version"], capture_output=True, text=True).stdout
    if f"mksquashfs version {version} " not in out:
        raise AppImageError(f"{path} is not squashfs-tools {version}: {out.splitlines()[:1]}")
    return path


def read_archive(archive: Path):
    """(top directory name, entry time) of a release archive, and a streaming tarfile over its members."""
    zstd = shutil.which("zstd")
    if not zstd:
        raise AppImageError("zstd not found")
    return subprocess.Popen([zstd, "-dc", "-q", str(archive)], stdout=subprocess.PIPE)


def extract(archive: Path, dest: Path) -> tuple[str, int]:
    """Unpack the archive's single top directory into `dest` (files, directories and in-tree relative symlinks only)."""
    proc = read_archive(archive)
    top = None
    epoch = None
    try:
        with tarfile.open(fileobj=proc.stdout, mode="r|") as tf:
            for m in tf:
                name = m.name.rstrip("/")
                first, _, rest = name.partition("/")
                if top is None:
                    top, epoch = first, int(m.mtime)
                if first != top or ".." in Path(name).parts or name.startswith("/"):
                    raise AppImageError(f"unexpected archive entry {m.name!r}")
                target = dest / rest if rest else dest
                if m.isdir():
                    target.mkdir(parents=True, exist_ok=True)
                elif m.issym():
                    link = Path(m.linkname)
                    if link.is_absolute() or ".." in link.parts:
                        raise AppImageError(f"symlink {m.name} -> {m.linkname} leaves the tree")
                    target.parent.mkdir(parents=True, exist_ok=True)
                    os.symlink(m.linkname, target)
                elif m.isreg():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    src = tf.extractfile(m)
                    assert src is not None
                    with open(target, "wb") as f:
                        shutil.copyfileobj(src, f)
                    os.chmod(target, 0o755 if m.mode & 0o111 else 0o644)
                else:
                    raise AppImageError(f"unexpected archive entry type for {m.name}")
    finally:
        proc.stdout.close()
        if proc.wait() != 0:
            raise AppImageError("zstd failed")
    if top is None:
        raise AppImageError("empty archive")
    return top, epoch


def verify_manifest(root: Path) -> int:
    """Every file FILES.sha256 names matches, and every regular file is named (the AppImage's program files are the archive's)."""
    listed = {}
    for line in (root / "FILES.sha256").read_text().splitlines():
        digest, rel = line.split("  ", 1)
        listed[rel] = digest
    present = set()
    for dirpath, _, filenames in os.walk(root):
        for n in filenames:
            p = Path(dirpath) / n
            rel = p.relative_to(root).as_posix()
            if p.is_symlink() or rel == "FILES.sha256":
                continue
            present.add(rel)
    if present != set(listed):
        raise AppImageError(f"FILES.sha256 and the tree differ: {sorted(present ^ set(listed))[:5]}")
    for rel, digest in listed.items():
        if sha256_file(root / rel) != digest:
            raise AppImageError(f"{rel} does not match FILES.sha256")
    return len(listed)


def add_entry_files(root: Path, dist: Path) -> None:
    for name in ENTRY_FILES:
        if os.path.lexists(root / name):
            raise AppImageError(f"the program files already hold {name}")
    shutil.copyfile(dist / "AppRun", root / "AppRun")
    os.chmod(root / "AppRun", 0o755)
    shutil.copyfile(dist / "project8native.desktop", root / "project8native.desktop")
    os.chmod(root / "project8native.desktop", 0o644)
    shutil.copyfile(root / "install" / "icon.png", root / "project8native.png")
    os.chmod(root / "project8native.png", 0o644)
    os.symlink("project8native.png", root / ".DirIcon")
    (root / HICOLOR_ICON).parent.mkdir(parents=True)
    shutil.copyfile(root / "install" / "icon.png", root / HICOLOR_ICON)
    os.chmod(root / HICOLOR_ICON, 0o644)
    for dirpath, dirnames, _ in os.walk(root):
        for d in dirnames:
            os.chmod(Path(dirpath) / d, 0o755)
    os.chmod(root, 0o755)


def update_sums(sums: Path, artefact: Path, digest: str) -> None:
    lines = [l for l in (sums.read_text().splitlines() if sums.exists() else []) if not l.endswith(f"  {artefact.name}")]
    lines.append(f"{digest}  {artefact.name}")
    sums.write_text("\n".join(sorted(lines, key=lambda l: l.split("  ", 1)[1])) + "\n")


def build(archive: Path, out_dir: Path, *, epoch: int | None = None, workdir: Path | None = None, runtime: str | None = None,
          mksquashfs: str | None = None, pins_file: Path | None = None, dist: Path | None = None, sums: bool = True) -> Path:
    archive = archive.resolve()
    suffix = "-linux-x86_64.tar.zst"
    if not archive.name.startswith("Project8Native-") or not archive.name.endswith(suffix):
        raise AppImageError(f"{archive.name} is not a Project8Native Linux release archive")
    name = archive.name[: -len(suffix)] + "-linux-x86_64.AppImage"
    pins = load_pins(pins_file or DIST / "pins.json")
    runtime_path = ensure_runtime(pins, runtime)
    mksquashfs_path = ensure_mksquashfs(pins, mksquashfs)
    work = (workdir or Path.home() / ".cache" / "project8native-appimage-tools" / "work").resolve()
    work.mkdir(parents=True, exist_ok=True)
    root = work / "AppDir"
    squashfs = work / "image.squashfs"
    if root.exists():
        shutil.rmtree(root)
    root.mkdir()
    top, archive_epoch = extract(archive, root)
    if top != archive.name[: -len(".tar.zst")]:
        raise AppImageError(f"archive top directory {top} does not match its name")
    files = verify_manifest(root)
    add_entry_files(root, dist or DIST)
    epoch = archive_epoch if epoch is None else epoch
    if squashfs.exists():
        squashfs.unlink()
    r = subprocess.run([str(mksquashfs_path), str(root), str(squashfs), *SQUASHFS_OPTIONS,
                        "-mkfs-time", str(epoch), "-all-time", str(epoch)], capture_output=True, text=True)
    if r.returncode != 0:
        raise AppImageError(f"mksquashfs failed:\n{r.stdout}{r.stderr}")
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / name
    part = out.with_name(out.name + ".part")
    with open(part, "wb") as f:
        for src in (runtime_path, squashfs):
            with open(src, "rb") as s:
                shutil.copyfileobj(s, f)
    os.chmod(part, 0o755)
    os.replace(part, out)
    digest = sha256_file(out)
    if sums:
        update_sums(out_dir / "SHA256SUMS", out, digest)
    print(f"{out}\n{digest}  ({out.stat().st_size} bytes; {files} program files from {archive.name}; epoch {epoch}; "
          f"runtime {pins['runtime']['release']}, squashfs-tools {pins['squashfs_tools']['version']})")
    shutil.rmtree(root)
    squashfs.unlink()
    return out


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--archive", required=True, help="Project8Native-<v>-linux-x86_64.tar.zst (read only)")
    p.add_argument("--out", default=None, help="output folder (default: the archive's folder); SHA256SUMS there gains the AppImage")
    p.add_argument("--source-date-epoch", type=int, default=None, help="default: the archive's entry time")
    p.add_argument("--workdir", default=None)
    p.add_argument("--runtime", default=None, help="the pinned runtime file (default: downloaded once to the tools cache)")
    p.add_argument("--mksquashfs", default=None, help="default: $MKSQUASHFS, else the tools cache's pinned build")
    p.add_argument("--pins", default=None, help="default: src/dist/appimage/pins.json")
    p.add_argument("--dist", default=None, help="folder holding AppRun and project8native.desktop (default: src/dist/appimage)")
    p.add_argument("--no-sums", action="store_true", help="do not touch SHA256SUMS")
    a = p.parse_args(argv)
    archive = Path(a.archive)
    try:
        build(archive, Path(a.out) if a.out else archive.resolve().parent, epoch=a.source_date_epoch,
              workdir=Path(a.workdir) if a.workdir else None, runtime=a.runtime, mksquashfs=a.mksquashfs,
              pins_file=Path(a.pins) if a.pins else None, dist=Path(a.dist) if a.dist else None, sums=not a.no_sums)
    except AppImageError as e:
        print(f"make_appimage: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
