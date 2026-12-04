#!/usr/bin/env python3
"""thps_p8_launch with a stage's launch.args: the child sees the stage's flags first, the caller's
after them with one copy of each flag, and none of the emulated build's contract (--gpu_plugin and
Settings::PerformanceFlags). A stage without launch.args gets the caller's arguments untouched, and a
malformed launch.args stops the launch before any child runs."""
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tempfile


def fake_game(directory: pathlib.Path, name: str) -> pathlib.Path:
    game = directory / name
    game.write_text('#!/bin/sh\nfor a in "$@"; do printf "%s\\n" "$a"; done > "$(dirname "$0")/argv.out"\n')
    game.chmod(game.stat().st_mode | stat.S_IXUSR)
    return game


def run(launcher: str, game: pathlib.Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run([launcher, f"--launcher-game={game}", "--no-sweep", "--force", "--", *args],
                          capture_output=True, text=True, timeout=60)


def main() -> int:
    launcher = sys.argv[1]
    assert os.path.isabs(launcher), "supply an absolute launcher path"
    caller = ["--game_data_root=/g", "--gpu_plugin=xenos", "--gpu_cp_fastpath=true",
              "--gpu_native_residency=true", "--native_output_width=1920", "--fullscreen=true"]
    with tempfile.TemporaryDirectory(prefix="thp8-stage-args-") as tmp:
        root = pathlib.Path(tmp)

        plain = root / "plain"
        plain.mkdir()
        game = fake_game(plain, "thp8_stage_args_plain")
        result = run(launcher, game, *caller)
        assert result.returncode == 0, result.stderr
        assert (plain / "argv.out").read_text().splitlines() == caller, "no launch.args: arguments untouched"

        native = root / "native"
        native.mkdir()
        game = fake_game(native, "thp8_stage_args_native")
        (native / "launch.args").write_text("# native\n--guest_native_present=true\n--native_output_width=1280\n"
                                            "--native_title_shader_directory=@STAGE@/native-shaders\n")
        result = run(launcher, game, *caller)
        assert result.returncode == 0, result.stderr
        assert "stage launch.args: 3 arguments" in result.stderr, result.stderr
        assert (native / "argv.out").read_text().splitlines() == [
            "--guest_native_present=true", f"--native_title_shader_directory={native}/native-shaders",
            "--game_data_root=/g", "--native_output_width=1920", "--fullscreen=true"], "merged arguments"

        # Frame pacing: the stage's --native_present_mode=1 reaches the game; the launcher's value replaces it.
        (native / "launch.args").write_text("--guest_native_present=true\n--native_present_mode=1\n")
        result = run(launcher, game, "--game_data_root=/g")
        assert result.returncode == 0, result.stderr
        assert (native / "argv.out").read_text().splitlines() == [
            "--guest_native_present=true", "--native_present_mode=1", "--game_data_root=/g"], "stage MAILBOX passes through"
        assert "dropped caller flag" not in result.stderr
        result = run(launcher, game, "--game_data_root=/g", "--native_present_mode=0")
        assert result.returncode == 0, result.stderr
        assert (native / "argv.out").read_text().splitlines() == [
            "--guest_native_present=true", "--game_data_root=/g", "--native_present_mode=0"], "FIFO override replaces the stage value"
        assert "dropped caller flag" not in result.stderr

        (native / "argv.out").unlink()
        (native / "launch.args").write_text("--a=1\npositional\n")
        result = run(launcher, game, *caller)
        assert result.returncode == 2, (result.returncode, result.stderr)
        assert not (native / "argv.out").exists(), "a malformed launch.args must not start the child"

        # A make_stage.sh stage: the supervisor beside a `thps_p8` wrapper and the real binary. The
        # real binary is the one supervised (so the instance check sees its name) with no core dumps.
        staged = root / "staged"
        staged.mkdir()
        shutil.copy2(launcher, staged / "thps_p8_launch")
        wrapper = fake_game(staged, "thps_p8")
        wrapper.write_text('#!/bin/sh\necho wrapper > "$(dirname "$0")/wrapper.out"\n')
        real = staged / "thps_p8_real"
        real.write_text('#!/bin/sh\nulimit -c > "$(dirname "$0")/core.out"\n'
                        'for a in "$@"; do printf "%s\\n" "$a"; done > "$(dirname "$0")/argv.out"\n')
        real.chmod(real.stat().st_mode | stat.S_IXUSR)
        (staged / "launch.args").write_text("--guest_native_present=true\n")
        result = subprocess.run([str(staged / "thps_p8_launch"), "--no-sweep", "--force", "--", *caller],
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stderr
        assert not (staged / "wrapper.out").exists(), "the wrapper must not be the supervised child"
        assert (staged / "core.out").read_text().strip() == "0", "the real binary runs with no core dumps"
        assert (staged / "argv.out").read_text().splitlines()[0] == "--guest_native_present=true"
    print("launcher stage arguments supervisor: 4 cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
