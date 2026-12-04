#!/usr/bin/env python3
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile


CHILD = r'''#!/usr/bin/env python3
import json, os, pathlib, sys
root = pathlib.Path(os.environ["THPS_TEST_ROOT"])
records = root / "records.jsonl"
prior = []
if records.exists():
    prior = records.read_text().splitlines()
record = {
    "argv": sys.argv[1:],
    "effective": os.environ.get("THPS_P8_EFFECTIVE_PERFORMANCE_PRESET"),
    "display_window_size": os.environ.get(
        "THPS_P8_CURRENT_RUN_DISPLAY_WINDOW_SIZE"),
    "display_monitor": os.environ.get("THPS_P8_CURRENT_RUN_DISPLAY_MONITOR"),
    "display_mode": os.environ.get("THPS_P8_CURRENT_RUN_DISPLAY_MODE"),
    "ticket": os.environ.get("THPS_P8_RESTART_TICKET"),
    "nonce": os.environ.get("THPS_P8_RESTART_NONCE"),
    "profile_handoff": os.environ.get("THPS_P8_PROFILE_HANDOFF"),
    "predecessor_reaped": True,
}
pid_file = root / "first.pid"
if prior and pid_file.exists():
    try:
        os.kill(int(pid_file.read_text()), 0)
        record["predecessor_reaped"] = False
    except ProcessLookupError:
        pass
with records.open("a") as stream:
    stream.write(json.dumps(record) + "\n")
if len(prior) < int(os.environ.get("THPS_TEST_REQUESTS", "1")):
    settings = os.environ.get("THPS_TEST_SETTINGS_AFTER_REQUEST")
    if settings is not None:
        user_root = next((arg.split("=", 1)[1] for arg in sys.argv[1:]
                          if arg.startswith("--user_data_root=")), None)
        if user_root:
            config = pathlib.Path(user_root) / "config"
            config.mkdir(parents=True, exist_ok=True)
            (config / "settings.toml").write_text(settings)
    pid_file.write_text(str(os.getpid()))
    mode = os.environ.get("THPS_TEST_MODE", "none")
    if mode in ("valid", "legacy", "open-profiles", "malformed", "weak-mode"):
        nonce = record["nonce"] if mode != "malformed" else "wrong"
        if mode == "legacy":
            payload = "thps-p8-restart-v1\n" + nonce + "\n"
        else:
            action = "open-profiles" if mode == "open-profiles" else "restart-game"
            payload = "thps-p8-request-v2\n" + nonce + "\n" + action + "\n"
        temporary = pathlib.Path(record["ticket"] + ".tmp")
        temporary.write_text(payload)
        temporary.chmod(0o600)
        temporary.replace(record["ticket"])
        if mode == "weak-mode":
            pathlib.Path(record["ticket"]).chmod(0o640)
sys.exit(int(os.environ.get("THPS_TEST_EXIT", "23")))
'''


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def run_case(launcher, mode, args, inherited=False, requests=1,
             settings_after_request=None):
    root = Path(tempfile.mkdtemp(prefix="thp8-launcher-test-"))
    child = root / "child.py"
    child.write_text(CHILD)
    child.chmod(child.stat().st_mode | stat.S_IXUSR)
    env = os.environ.copy()
    env.update(THPS_TEST_ROOT=str(root), THPS_TEST_MODE=mode,
               THPS_TEST_REQUESTS=str(requests))
    if settings_after_request is not None:
        env["THPS_TEST_SETTINGS_AFTER_REQUEST"] = settings_after_request
    if inherited:
        env.update(THPS_P8_RESTART_TICKET="hostile-ticket",
                   THPS_P8_RESTART_NONCE="hostile-nonce",
                   THPS_P8_EFFECTIVE_PERFORMANCE_PRESET="hostile-effective",
                   THPS_P8_CURRENT_RUN_DISPLAY_WINDOW_SIZE="hostile-window",
                   THPS_P8_CURRENT_RUN_DISPLAY_MONITOR="hostile-monitor",
                   THPS_P8_CURRENT_RUN_DISPLAY_MODE="hostile-mode")
    result = subprocess.run([launcher, "--launcher-game=" + str(child), *args],
                            env=env, text=True, capture_output=True)
    records = [json.loads(line) for line in
               (root / "records.jsonl").read_text().splitlines()]
    return result, records


def canonical_breadcrumb(exit_status):
    signalled = "true" if exit_status > 128 else "false"
    return ("{\n  \"tool\": \"thps_p8_launch\",\n"
            "  \"schema_version\": 2,\n"
            f"  \"exit_status\": {exit_status},\n"
            f"  \"signalled\": {signalled}\n}}\n")


def run_breadcrumb_case(launcher, breadcrumb, exit_status):
    root = Path(tempfile.mkdtemp(prefix="thp8-breadcrumb-child-"))
    child = root / "child.py"
    child.write_text(CHILD)
    child.chmod(child.stat().st_mode | stat.S_IXUSR)
    env = os.environ.copy()
    env.update(THPS_TEST_ROOT=str(root), THPS_TEST_MODE="none",
               THPS_TEST_REQUESTS="0", THPS_TEST_EXIT=str(exit_status))
    return subprocess.run(
        [launcher, "--launcher-game=" + str(child),
         "--launcher-breadcrumb=" + str(breadcrumb),
         "--private-child-arg=/home/owner/secret"],
        env=env, text=True, capture_output=True)


def test_private_rotated_breadcrumbs(launcher):
    root = Path(tempfile.mkdtemp(prefix="thp8-breadcrumb-history-"))
    breadcrumb = root / "last_launch.json"
    # Upgrade input deliberately contains private legacy fields. A valid v2
    # record behind a gap should compact; legacy/malformed bytes must not move.
    breadcrumb.write_text(
        '{"tool":"thps_p8_launch","schema_version":1,'
        '"game":"/home/owner/game-secret","exit_status":7,'
        '"signalled":false,"args":["--token=secret"]}\n')
    Path(str(breadcrumb) + ".2").write_text(canonical_breadcrumb(8))
    Path(str(breadcrumb) + ".4").write_text(
        "{malformed /home/owner/history-secret")

    result = run_breadcrumb_case(launcher, breadcrumb, 10)
    check(result.returncode == 10,
          "breadcrumb publication must not alter the child status")
    check(json.loads(breadcrumb.read_text())["exit_status"] == 10 and
          json.loads(Path(str(breadcrumb) + ".1").read_text())["exit_status"] == 8,
          "valid fixed-slot history must compact across gaps")
    initial_bytes = "".join(
        path.read_text() for path in
        [breadcrumb, *[Path(str(breadcrumb) + f".{i}") for i in range(1, 5)]]
        if path.exists())
    check("owner" not in initial_bytes and "secret" not in initial_bytes and
          "game\"" not in initial_bytes and "args" not in initial_bytes,
          "legacy, malformed, path, and argv bytes must be removed at source")

    for exit_status in range(11, 16):
        result = run_breadcrumb_case(launcher, breadcrumb, exit_status)
        check(result.returncode == exit_status,
              "rotated breadcrumb publication must preserve each child status")
        document = json.loads(breadcrumb.read_text())
        check(set(document) == {"tool", "schema_version", "exit_status",
                                "signalled"} and
              document["tool"] == "thps_p8_launch" and
              document["schema_version"] == 2,
              "current breadcrumb must always be complete privacy-safe schema-v2 JSON")

    expected = [15, 14, 13, 12, 11]
    observed = []
    for generation in range(5):
        path = breadcrumb if generation == 0 else Path(
            str(breadcrumb) + f".{generation}")
        document = json.loads(path.read_text())
        check(set(document) == {"tool", "schema_version", "exit_status",
                                "signalled"},
              "every rotated entry must contain only the typed schema-v2 projection")
        if os.name != "nt":
            check(stat.S_IMODE(path.stat().st_mode) == 0o600,
                  "every breadcrumb generation must remain private to its owner")
        observed.append(document["exit_status"])
    check(observed == expected,
          "rotation must retain exactly five outcomes in newest-first order")
    check(not Path(str(breadcrumb) + ".5").exists(),
          "rotation must stay bounded at current plus four fixed siblings")
    check(not any(".tmp." in path.name for path in root.iterdir()),
          "atomic publication must not leave partial temporary files")


def main():
    launcher = sys.argv[1]
    profile = str(Path(tempfile.mkdtemp(prefix="thp8-profile-")))
    base = ["--user_data_root=" + profile, "--resolution=720p",
            "--unmanaged=keep"]

    result, records = run_case(launcher, "valid", base, inherited=True,
                               requests=2)
    check(result.returncode == 23, "successor status must be propagated")
    check(len(records) == 3 and all(r["predecessor_reaped"] for r in records[1:]),
          "two valid requests must produce three reaped generations")
    check(records[0]["effective"] == "false" and
          records[1]["effective"] == "true" and
          records[2]["effective"] == "true", "effective witness must refresh")
    check((records[0]["display_window_size"],
           records[0]["display_monitor"], records[0]["display_mode"]) ==
          ("720p", "default", "default"),
          "initial generation must publish its canonical Display request")
    check(all((r["display_window_size"], r["display_monitor"],
               r["display_mode"]) == ("default", "default", "default")
              for r in records[1:]),
          "successor generations must refresh to known sparse Display defaults")
    check("--unmanaged=keep" in records[1]["argv"], "unmanaged argv lost")
    check("--resolution=720p" not in records[1]["argv"],
          "missing sparse settings must remove the prior managed display value")
    check(records[1]["argv"] == records[2]["argv"],
          "second refresh must keep the canonical managed bundle stable")
    check(records[0]["ticket"] != "hostile-ticket" and
          records[0]["nonce"] != "hostile-nonce",
          "inherited reserved restart environment leaked")

    result, records = run_case(launcher, "legacy", base)
    check(result.returncode == 23 and len(records) == 2,
          "legacy v1 ticket must remain a restart-game request")

    display_profile = str(Path(tempfile.mkdtemp(prefix="thp8-display-profile-")))
    configured = ("schema_version = 2\n[requested]\n"
                  '"display.window_size" = "1280x800"\n'
                  '"display.monitor" = "2"\n'
                  '"display.mode" = "true"\n'
                  '"internal.compatibility_sync" = "false"\n'
                  '"graphics.performance_preset" = "false"\n')
    stale = ["--unmanaged=before", "--window_width=640", "--vsync=true",
             "--monitor=9", "--present_letterbox=false",
             "--gpu_cp_fastpath=custom", "--unmanaged=after",
             "--user_data_root=" + display_profile]
    result, records = run_case(launcher, "valid", stale,
                               settings_after_request=configured)
    check(result.returncode == 23 and len(records) == 2,
          "valid display settings must produce one successor")
    check(records[1]["argv"] == [
              "--unmanaged=before", "--vsync=true", "--unmanaged=after",
              "--user_data_root=" + display_profile,
              "--window_width=1280", "--window_height=800",
              "--video_mode_width=1280", "--video_mode_height=800",
              "--monitor=3", "--fullscreen=true",
              "--present_letterbox=true"],
          "restart must replace stale output fit while preserving unrelated/vsync order")
    check(records[1]["effective"] == "false",
          "disabled performance preset must publish the refreshed Off witness")
    check((records[1]["display_window_size"],
           records[1]["display_monitor"], records[1]["display_mode"]) ==
          ("1280x800", "2", "true"),
          "successor must publish stable Display scalars including zero-based monitor")

    matching_profile = str(Path(tempfile.mkdtemp(prefix="thp8-matching-profile-")))
    matching_args = ["--user_data_root=" + matching_profile,
                     "--window_width=1280", "--window_height=800",
                     "--video_mode_width=1280", "--video_mode_height=800",
                     "--monitor=3", "--fullscreen=true"]
    result, records = run_case(launcher, "valid", matching_args,
                               settings_after_request=configured)
    check(result.returncode == 23 and len(records) == 2 and
          all((r["display_window_size"], r["display_monitor"],
               r["display_mode"]) == ("1280x800", "2", "true")
              for r in records),
          "matching initial and successor argv must publish identical Display witnesses")

    canonical = ["--window_width=1280", "--window_height=800",
                 "--video_mode_width=1280", "--video_mode_height=800",
                 "--monitor=1", "--fullscreen=false"]
    result, records = run_case(launcher, "none", canonical)
    check(result.returncode == 23 and len(records) == 1 and
          (records[0]["display_window_size"],
           records[0]["display_monitor"], records[0]["display_mode"]) ==
          ("1280x800", "0", "false"),
          "initial generation must parse canonical explicit Display argv")

    malformed_display_cases = [
        ["--resolution=720p", "--resolution=1080p"],
        ["--resolution=1280x800"],
        ["--resolution=720p", "--window_width=1280"],
        ["--window_width=1280", "--window_height=800"],
        ["--monitor=0"], ["--monitor=01"],
        ["--fullscreen=windowed"],
    ]
    for malformed_display in malformed_display_cases:
        result, records = run_case(launcher, "none", malformed_display,
                                   inherited=True)
        check(result.returncode == 23 and len(records) == 1 and
              records[0]["display_window_size"] is None and
              records[0]["display_monitor"] is None and
              records[0]["display_mode"] is None,
              "malformed/ambiguous Display argv must withdraw all witnesses")

    invalid_profile = str(Path(tempfile.mkdtemp(prefix="thp8-invalid-profile-")))
    result, records = run_case(
        launcher, "valid", ["--user_data_root=" + invalid_profile],
        settings_after_request=("schema_version = 2\n[requested]\n"
                                '"display.monitor" = "-1"\n'))
    check(result.returncode == 23 and len(records) == 1 and
          "failed closed" in result.stderr,
          "invalid persisted display state must refuse the restart")

    result, records = run_case(launcher, "malformed", base)
    check(result.returncode == 23 and len(records) == 1,
          "malformed nonce must not restart")

    result, records = run_case(launcher, "weak-mode", base)
    check(result.returncode == 23 and len(records) == 1,
          "request ticket with weakened mode must not restart")

    result, records = run_case(launcher, "valid", ["--no-sweep", *base])
    check(result.returncode == 23 and len(records) == 1 and
          "refused" in result.stderr, "--no-sweep restart must be refused")

    launcher_path = Path(launcher).resolve()
    gui_record = Path(tempfile.mktemp(prefix="thp8-profile-handoff-record-"))
    with tempfile.NamedTemporaryFile(
            mode="w", dir=launcher_path.parent,
            prefix="thp8-profile-handoff-", delete=False) as stream:
        gui = Path(stream.name)
        stream.write("#!/usr/bin/env python3\n"
                     "import json, pathlib, sys\n"
                     f"pathlib.Path({str(gui_record)!r}).write_text(json.dumps(sys.argv[1:]))\n"
                     "raise SystemExit(41)\n")
    gui.chmod(0o700)
    profile_authority = [
        "--launcher-profile-gui=" + str(gui),
        "--launcher-profile-game-root=/game/root",
        "--launcher-profiles-root=/profiles/root",
        "--launcher-profile=Deck",
        "--launcher-ui-locale=qps-ploc",
        "--launcher-profile-child-arg=--developer-child",
        "--launcher-profile-child-arg=two words",
    ]
    try:
        result, records = run_case(
            launcher, "open-profiles", [*profile_authority, *base])
        gui_argv = json.loads(gui_record.read_text())
        check(result.returncode == 41 and len(records) == 1,
              "open-profiles must replace the supervisor after one child")
        check(records[0]["profile_handoff"] == "1",
              "complete safe authority must be advertised to the child")
        check("opening launcher profiles" in result.stderr,
              "successful handoff must be explicit")
        check(gui_argv == ["--gui", "--game-root=/game/root",
                           "--profiles-root=/profiles/root", "--profile=Deck",
                           "--ui-locale=qps-ploc", "--show-profiles", "--",
                           "--developer-child", "two words"],
              "handoff must preserve exact roots, profile, locale, and child argv")
    finally:
        gui.unlink(missing_ok=True)
        gui_record.unlink(missing_ok=True)

    result, records = run_case(launcher, "open-profiles", base)
    check(result.returncode == 23 and len(records) == 1 and
          records[0]["profile_handoff"] is None and "refused" in result.stderr,
          "typed handoff without return authority must fail closed")

    result, records = run_case(
        launcher, "open-profiles", ["--no-sweep", *profile_authority, *base])
    check(result.returncode == 23 and len(records) == 1 and
          records[0]["profile_handoff"] is None and "refused" in result.stderr,
          "--no-sweep must suppress and refuse profile handoff")

    incomplete = profile_authority[:-1]
    # Removing only optional child passthrough remains complete; remove locale.
    incomplete = [arg for arg in incomplete
                  if not arg.startswith("--launcher-ui-locale=")]
    result = subprocess.run([launcher, "--launcher-game=/missing", *incomplete],
                            text=True, capture_output=True)
    check(result.returncode == 2 and "incomplete" in result.stderr,
          "partial profile return authority must be rejected before launch")

    duplicate = [*profile_authority,
                 "--launcher-profile-gui=/another/gui"]
    result = subprocess.run([launcher, "--launcher-game=/missing", *duplicate],
                            text=True, capture_output=True)
    check(result.returncode == 2 and "duplicate" in result.stderr,
          "duplicate profile return authority must be rejected before launch")

    for bad in (["--user_data_root=", "--unmanaged=keep"],
                ["--user_data_root=" + profile, "--user_data_root", profile],
                ["--user_data_root", "--unmanaged=keep"]):
        result, records = run_case(launcher, "valid", list(bad))
        check(result.returncode == 23 and len(records) == 1,
              "ambiguous/empty user root must fail refresh closed")

    result, records = run_case(
        launcher, "none",
        ["--user_data_root", profile, "--gpu_cp_fastpath=custom"])
    check(result.returncode == 23 and len(records) == 1 and
          records[0]["effective"] is None,
          "partial/custom managed bundle must publish Unknown")

    test_private_rotated_breadcrumbs(launcher)

    print("launcher restart supervisor tests passed")


if __name__ == "__main__":
    main()
