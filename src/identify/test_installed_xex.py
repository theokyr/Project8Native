#!/usr/bin/env python3
"""Black-box contract tests for thps_p8_identify --identify_xex."""

from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


ALLOWLISTED_XEX_SIZE = 8_237_056


def run(worker: Path, subject: Path, *extra: str) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run(
        [str(worker), f"--identify_xex={subject}", "--json", *extra],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
        timeout=10,
    )


def expect(
    result: subprocess.CompletedProcess[bytes], verdict: str, exit_code: int
) -> None:
    expected = json.dumps({"verdict": verdict}, separators=(",", ":")).encode()
    assert result.returncode == exit_code, result
    assert result.stdout == expected, result.stdout
    assert result.stderr == b"", result.stderr
    assert set(json.loads(result.stdout)) == {"verdict"}
    for forbidden in (b"path", b"sha", b"size", b"bytes", b"stderr"):
        assert forbidden not in result.stdout.lower(), result.stdout


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: test_installed_xex.py <thps_p8_identify>")
    worker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="thps-p8-installed-xex-") as temp:
        root = Path(temp)

        missing = root / "owner-missing-secret.xex"
        result = run(worker, missing)
        expect(result, "missing", 1)
        assert missing.name.encode() not in result.stdout + result.stderr

        directory = root / "owner-directory-secret.xex"
        directory.mkdir()
        result = run(worker, directory)
        expect(result, "unreadable", 1)
        assert directory.name.encode() not in result.stdout + result.stderr

        if hasattr(os, "symlink"):
            target = root / "owner-target-secret.xex"
            target.write_bytes(b"small")
            link = root / "owner-link-secret.xex"
            try:
                link.symlink_to(target)
            except OSError:
                pass
            else:
                result = run(worker, link)
                expect(result, "unreadable", 1)
                assert link.name.encode() not in result.stdout + result.stderr

        unsupported = root / "owner-unknown-secret.xex"
        unsupported.write_bytes(b"not a supported executable")
        result = run(worker, unsupported)
        expect(result, "unknown", 1)
        assert unsupported.name.encode() not in result.stdout + result.stderr

        if hasattr(os, "mkfifo"):
            fifo = root / "owner-fifo-secret.xex"
            os.mkfifo(fifo)
            result = run(worker, fifo)
            expect(result, "unreadable", 1)
            assert fifo.name.encode() not in result.stdout + result.stderr

        wrong_build = root / "owner-wrong-build-secret.xex"
        with wrong_build.open("wb") as output:
            output.truncate(ALLOWLISTED_XEX_SIZE)
        result = run(worker, wrong_build)
        expect(result, "wrong_build", 1)
        assert wrong_build.name.encode() not in result.stdout + result.stderr
        assert str(ALLOWLISTED_XEX_SIZE).encode() not in result.stdout + result.stderr

        if os.name != "nt" and os.geteuid() != 0:
            unreadable = root / "owner-unreadable-secret.xex"
            unreadable.write_bytes(b"small")
            unreadable.chmod(0)
            try:
                result = run(worker, unreadable)
                expect(result, "unreadable", 1)
                assert unreadable.name.encode() not in result.stdout + result.stderr
            finally:
                unreadable.chmod(0o600)

        mixed = subprocess.run(
            [
                str(worker),
                f"--identify_xex={unsupported}",
                "--identify_disc=private.iso",
                "--json",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
            timeout=10,
        )
        assert mixed.returncode == 2
        assert mixed.stdout == b""
        assert b"private.iso" not in mixed.stderr

        for invalid in (
            [f"--identify_xex={unsupported}", f"--identify_xex={wrong_build}", "--json"],
            [f"--identify_xex={unsupported}", "--json", "--json"],
            [f"--identify_xex={unsupported}", "--extract_to=private-output", "--json"],
            [f"--identify_xex={unsupported}", "--unknown=private-value", "--json"],
            ["--identify_xex=", "--json"],
            [f"--identify_xex={unsupported}"],
        ):
            rejected = subprocess.run(
                [str(worker), *invalid],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
                timeout=10,
            )
            assert rejected.returncode == 2
            assert rejected.stdout == b""
            assert b"private" not in rejected.stderr

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
