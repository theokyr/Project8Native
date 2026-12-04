#!/usr/bin/env python3
"""Root-executed launcher tests; the child is authored Python, never the game.

Usage: python3 launcher_shader_selection_supervisor_test.py /absolute/launcher
Fixtures contain opaque synthetic pack bytes. Native SDK ZIP/SPIR-V acceptance,
actual translation, game launches, performance and coverage are not tested.
Each subprocess has a bounded timeout and its own process group; only that
owned group is killed on timeout. No translator or validator is invoked.
"""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import signal
import stat
import subprocess
import sys
import tempfile


TRUST = "owner_keeps_pinned_executable_paths_and_dynamic_dependencies_immutable"
CONTROLLED = ("gpu_shader_pack_strict", "gpu_shader_pack_path",
              "gpu_shader_pack_sha256", "gpu_shader_pack_sdk_identity",
              "async_shader_compilation")
CHILD = r'''#!/usr/bin/env python3
import json, os, pathlib, sys
root = pathlib.Path(os.environ["THPS_SHADER_TEST_ROOT"])
records = root / "records.jsonl"
prior = records.read_text().splitlines() if records.exists() else []
reaped = True
if prior:
    try:
        os.kill(json.loads(prior[0])["pid"], 0)
        reaped = False
    except ProcessLookupError:
        pass
record = dict(argv=sys.argv[1:], pid=os.getpid(), predecessor_reaped=reaped,
              ticket=os.environ.get("THPS_P8_RESTART_TICKET"),
              nonce=os.environ.get("THPS_P8_RESTART_NONCE"))
with records.open("a") as stream:
    stream.write(json.dumps(record) + "\n")
mode = os.environ["THPS_SHADER_TEST_MODE"]
if not prior and mode != "once":
    store = root / "store"
    if mode == "changed_request":
        temporary = store / ".test-next-active.json"
        temporary.write_bytes((root / "next-active.json").read_bytes())
        temporary.chmod(0o600)
        temporary.replace(store / "active.json")
    elif mode == "corrupt_pack":
        active = json.loads((store / "active.json").read_bytes())
        (store / ("pack-" + active["pack_sha256"] + ".zip")).write_bytes(b"corrupted")
    elif mode == "weak_active":
        (store / "active.json").chmod(0o644)
    elif mode != "unchanged":
        raise RuntimeError("unknown authored test mode")
    assert record["ticket"] and record["nonce"]
    payload = "thps-p8-request-v2\n" + record["nonce"] + "\nrestart-game\n"
    ticket = pathlib.Path(record["ticket"])
    temporary = pathlib.Path(str(ticket) + ".test-tmp")
    temporary.write_text(payload)
    temporary.chmod(0o600)
    temporary.replace(ticket)
raise SystemExit(0)
'''


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def canonical(value):
    return (json.dumps(value, sort_keys=True, separators=(",", ":"),
                       ensure_ascii=True) + "\n").encode()


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def private_write(path, raw):
    path.write_bytes(raw)
    path.chmod(0o600)


def fixture(root):
    store = root / "store"
    store.mkdir(mode=0o700)
    # Hash-only catalog and pack validation belong to this launcher reader.
    # These bytes make no native loader acceptance claim.
    catalog = canonical({"schema": "thp8.shader-prelaunch-catalog/v1",
                         "media_sha256": "1" * 64,
                         "variants": [{"sha256": "2" * 64, "stage": "vertex",
                                       "modification": "0000000000000000", "endian": "little"}]})
    pack = b"authored opaque launcher pack fixture\x00not executable\n"
    request = dict(schema="thp8.shader-prelaunch-request/v1", media_sha256="1" * 64,
                   sdk_identity="synthetic-sdk-receipt", profile_sha256="3" * 64,
                   translator_sha256="4" * 64, validator_sha256="5" * 64,
                   catalog_sha256=digest(catalog), variant_count=1)
    active = dict(schema="thp8.shader-prelaunch-activation/v1", request=request,
                  request_sha256=digest(canonical(request)), pack_sha256=digest(pack),
                  pack_bytes=len(pack), toolchain_assumption=TRUST)
    private_write(store / ("catalog-" + digest(catalog) + ".json"), catalog)
    private_write(store / ("pack-" + digest(pack) + ".zip"), pack)
    private_write(store / "active.json", canonical(active))
    child = root / "child.py"
    private_write(child, CHILD.encode())
    child.chmod(0o700)
    (root / "profile").mkdir(mode=0o700)
    return active


@contextmanager
def case():
    with tempfile.TemporaryDirectory(prefix="thp8-shader-launch-test-") as name:
        root = Path(name)
        root.chmod(0o700)
        yield root, fixture(root)


def options(root, active):
    return ["--launcher-shader-store=" + str(root / "store"),
            "--launcher-shader-request=" + active["request_sha256"]]


def invoke(launcher, root, supervisor_options, *, mode="once", before=(), after=()):
    env = os.environ.copy()
    # Reserved launcher-owned ticket values must never authorize the request.
    env.update(THPS_SHADER_TEST_ROOT=str(root), THPS_SHADER_TEST_MODE=mode,
               THPS_P8_RESTART_TICKET="hostile-inherited-ticket",
               THPS_P8_RESTART_NONCE="hostile-inherited-nonce")
    argv = [str(launcher), "--launcher-game=" + str(root / "child.py"),
            "--launcher-breadcrumb=" + str(root / "breadcrumb.json"),
            *supervisor_options, *before, "--",
            "--user_data_root=" + str(root / "profile"), "--unmanaged=keep", *after]
    process = subprocess.Popen(argv, env=env, cwd=root, text=True, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, start_new_session=True)
    try:
        stdout, stderr = process.communicate(timeout=25)
    except subprocess.TimeoutExpired:
        # The PGID is this exact newly-created launcher session, never a broad
        # name match or a PID loaded from disk. Reap even on assertion failure.
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        process.communicate(timeout=5)
        raise AssertionError("owned launcher/fake-child group exceeded timeout")
    check(len(stdout) + len(stderr) <= 1024 * 1024, "unexpected diagnostic volume")
    records_path = root / "records.jsonl"
    records = [json.loads(line) for line in records_path.read_text().splitlines()] if records_path.exists() else []
    check(len(records) <= 2, "unexpected fake-child generations")
    for row in records:
        try:
            os.kill(row["pid"], 0)
        except ProcessLookupError:
            continue
        # A broken launcher must not leave this test's child behind. Never
        # signal a PID from the record: only our original owned process group.
        try:
            if os.getpgid(row["pid"]) == process.pid:
                os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        raise AssertionError("fake child was not reaped by launcher")
    return process.returncode, records, stderr


def breadcrumb(root, expected):
    path = root / "breadcrumb.json"
    value = json.loads(path.read_bytes())
    check(value == dict(tool="thps_p8_launch", schema_version=2,
                        exit_status=expected, signalled=False), "wrong final launcher breadcrumb")
    check(stat.S_IMODE(path.stat().st_mode) == 0o600, "breadcrumb must remain private")


def verify_argv(root, active, record, diagnostic=False):
    expected = ["--gpu_shader_pack_strict=true", "--async_shader_compilation=false",
                "--gpu_shader_pack_path=" + str(root / "store" / ("pack-" + active["pack_sha256"] + ".zip")),
                "--gpu_shader_pack_sha256=" + active["pack_sha256"],
                "--gpu_shader_pack_sdk_identity=" + active["request"]["sdk_identity"]]
    args = record["argv"]
    for flag in expected:
        check(args.count(flag) == 1, "strict injected flag missing or duplicated: " + flag.split("=")[0])
    controlled = [arg for arg in args if arg.split("=", 1)[0].removeprefix("--") in CONTROLLED]
    check(controlled == expected, "strict bundle order/value changed")
    check("--unmanaged=keep" in args, "unmanaged game argument lost")
    check(not any(arg.startswith("--launcher-") for arg in args), "supervisor option leaked to child")
    check(record["nonce"] != "hostile-inherited-nonce" and record["ticket"] != "hostile-inherited-ticket",
          "inherited ticket authority leaked")
    if diagnostic:
        check("--gpu_shader_pack_missing_capture_dir=" + str(root / "capture") in args,
              "independent missing-shader diagnostic flag lost")


def reject(launcher, root, flags, **kwargs):
    status, records, _ = invoke(launcher, root, flags, **kwargs)
    check(status == 2 and not records, "invalid selection must fail before any child with status 2")


def main():
    check(os.name == "posix", "native selection supervisor test requires POSIX")
    check(len(sys.argv) == 2 and Path(sys.argv[1]).is_absolute(), "supply an absolute standalone launcher")
    launcher = Path(sys.argv[1])
    checks = 0
    for mode in ("once", "unchanged"):
        with case() as (root, active):
            status, records, _ = invoke(launcher, root, options(root, active), mode=mode,
                after=("--gpu_shader_pack_missing_capture_dir=" + str(root / "capture"),))
            check(status == 0 and len(records) == (1 if mode == "once" else 2), "valid child/restart failed")
            for record in records:
                verify_argv(root, active, record, diagnostic=True)
            check(all(r["predecessor_reaped"] for r in records), "restart raced predecessor")
            if len(records) == 2:
                # Managed display/performance defaults may legitimately refresh;
                # verify_argv checks the exact single strict bundle each time.
                check(records[0]["nonce"] != records[1]["nonce"], "restart nonce was reused")
            breadcrumb(root, 0)
            checks += 1
    for mode in ("changed_request", "corrupt_pack", "weak_active"):
        with case() as (root, active):
            replacement = active | {"request": active["request"] | {"sdk_identity": "different-sdk"}}
            replacement["request_sha256"] = digest(canonical(replacement["request"]))
            private_write(root / "next-active.json", canonical(replacement))
            status, records, _ = invoke(launcher, root, options(root, active), mode=mode)
            check(status == 2 and len(records) == 1, "changed selection must refuse successor with status 2")
            verify_argv(root, active, records[0])
            breadcrumb(root, 2)
            checks += 1
    for problem in ("missing_store", "missing_request", "duplicate_store", "duplicate_request",
                    "empty_store", "relative_store", "parent_traversal", "empty_request",
                    "short_request", "nonhex_request", "uppercase_request", "request_skew", "symlink_parent"):
        with case() as (root, active):
            flags = options(root, active)
            if problem == "missing_store": flags = flags[1:]
            elif problem == "missing_request": flags = flags[:1]
            elif problem == "duplicate_store": flags += flags[:1]
            elif problem == "duplicate_request": flags += flags[1:2]
            elif problem == "empty_store": flags[0] = "--launcher-shader-store="
            elif problem == "relative_store": flags[0] = "--launcher-shader-store=store"
            elif problem == "parent_traversal": flags[0] = "--launcher-shader-store=" + str(root / "store/../store")
            elif problem == "empty_request": flags[1] = "--launcher-shader-request="
            elif problem == "short_request": flags[1] = "--launcher-shader-request=" + "a" * 63
            elif problem == "nonhex_request": flags[1] = "--launcher-shader-request=" + "g" * 64
            elif problem == "uppercase_request": flags[1] = "--launcher-shader-request=" + active["request_sha256"].upper()
            elif problem == "request_skew": flags[1] = "--launcher-shader-request=" + "0" * 64
            else:
                (root / "alias").symlink_to(root, target_is_directory=True)
                flags[0] = "--launcher-shader-store=" + str(root / "alias/store")
            reject(launcher, root, flags)
            checks += 1
    for problem in ("missing_active", "missing_catalog", "missing_pack", "weak_store", "weak_parent",
                    "weak_active", "weak_pack", "weak_catalog", "symlink_store", "symlink_active",
                    "symlink_pack", "symlink_catalog", "hardlink_pack", "corrupt_pack", "corrupt_catalog", "oversized_active",
                    "noncanonical_active", "duplicate_active_field", "wrong_request_hash", "wrong_request",
                    "wrong_pack_size", "wrong_schema"):
        with case() as (root, active):
            store = root / "store"
            paths = {"active": store / "active.json", "pack": store / ("pack-" + active["pack_sha256"] + ".zip"),
                     "catalog": store / ("catalog-" + active["request"]["catalog_sha256"] + ".json")}
            if problem.startswith("missing_"): paths[problem[8:]].unlink()
            elif problem.startswith("weak_"):
                target = root if problem == "weak_parent" else store if problem == "weak_store" else paths[problem[5:]]
                target.chmod(0o777 if problem == "weak_parent" else 0o755 if problem == "weak_store" else 0o644)
            elif problem.startswith("symlink_"):
                target = store if problem == "symlink_store" else paths[problem[8:]]
                renamed = target.with_name(target.name + ".real")
                target.rename(renamed)
                target.symlink_to(renamed, target_is_directory=problem == "symlink_store")
            elif problem == "hardlink_pack": os.link(paths["pack"], root / "extra-pack-link")
            elif problem.startswith("corrupt_"): paths[problem[8:]].write_bytes(b"wrong bytes")
            elif problem == "oversized_active": paths["active"].write_bytes(b"x" * 16385)
            elif problem == "noncanonical_active": paths["active"].write_text(json.dumps(active, indent=2))
            elif problem == "duplicate_active_field":
                raw = canonical(active)
                paths["active"].write_bytes(b'{"pack_bytes":1,' + raw[1:])
            else:
                if problem == "wrong_request_hash": active["request_sha256"] = "0" * 64
                elif problem == "wrong_request": active["request"]["sdk_identity"] = "skewed-sdk"
                elif problem == "wrong_pack_size": active["pack_bytes"] += 1
                else: active["schema"] = "unknown-schema"
                private_write(paths["active"], canonical(active))
            reject(launcher, root, options(root, active))
            checks += 1
    for name in CONTROLLED:
        for argument in ("--" + name, "--" + name + "=false",
                         "--no-" + name, "--no-" + name + "=false"):
            for location in ("before", "after"):
                with case() as (root, active):
                    reject(launcher, root, options(root, active), **{location: (argument,)})
                    checks += 1
    with case() as (root, active):
        reject(launcher, root, options(root, active), after=("--", "ignored"))
        checks += 1
    print(f"launcher shader selection supervisor: {checks} authored-child cases passed")


if __name__ == "__main__":
    main()
