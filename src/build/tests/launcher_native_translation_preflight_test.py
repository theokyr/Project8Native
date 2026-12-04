#!/usr/bin/env python3
"""thps_p8_launch preflight for the native translated shader set (first-launch translation plan, M5).

Update-path gap U1: besides being self-consistent the active set must belong to THIS install. The
supervisor compares the receipt's recorded recipe, translator, game-data and SDK identities with the
stage beside it (a stale one is refused with status 78 so the Game Mode shortcut opens the launcher
to prepare again); case 8 below pins that with matching and stale installs.

A native stage whose launch.args names --native_translation_dir must find a valid per-user set
(receipt present and self-consistent, its key the directory's name, file count right) or the
supervisor refuses with exit status 78 and one sentence on stderr, before any child starts. The
packaged placeholder @TRANSLATIONS@ resolves through active.json. A stage that does not name the flag
is untouched. The set key and receipt are built here by an independent Python implementation, so the
test also pins the C++ key function against a second one."""
import hashlib
import json
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tempfile

REFUSED = 78


def sha(data) -> str:
    return hashlib.sha256(data if isinstance(data, bytes) else data.encode()).hexdigest()


def set_key(recipe, translator, material, sdk=""):
    text = ("thp8-native-translation-set\n"
            f"recipe_sha256={sha(recipe)}\ntranslator_sha256={sha(translator)}\n"
            f"game_data_sha256={sha(material)}\nsdk_identity={sdk}\nstep_version=1\n")
    return sha(text)[:32]


def make_set(store: pathlib.Path, pairs=3, select=True, sdk="") -> str:
    recipe, translator, material = "recipe-bytes", b"translator-bytes", "material-bytes"
    key = set_key(recipe, translator, material, sdk)
    directory = store / key
    directory.mkdir(parents=True)
    manifest = []
    for i in range(pairs):
        for ext in ("vert.spv", "frag.spv", "json", "abi"):
            name = f"translated_{i:016x}_0000000000000000.{ext}"
            (directory / name).write_text(f"x{i}{ext}")
            manifest.append((name, sha(f"x{i}{ext}")))
    manifest_text = "".join(f"{n}\t{h}\n" for n, h in sorted(manifest))
    (directory / "manifest.tsv").write_text(manifest_text)
    receipt = {"schema": "thp8.native-translation-receipt/v1", "set_key": key,
               "recipe_sha256": sha(recipe), "translator_sha256": sha(translator),
               "game_data_sha256": sha(material), "sdk_identity": sdk, "step_version": "1",
               "manifest_sha256": sha(manifest_text), "pairs": pairs, "unavailable": 0,
               "bytes": pairs * 4, "files": pairs * 4}
    (directory / "receipt.json").write_text(
        "{\n" + ",\n".join(f" {json.dumps(k)}: {json.dumps(v)}" for k, v in receipt.items()) + "\n}\n")
    if select:
        (store / "active.json").write_text(
            '{\n "schema": "thp8.native-translation-active/v1",\n "set_key": "%s"\n}\n' % key)
    return key


def stage(root: pathlib.Path, name: str, launch_args: str) -> pathlib.Path:
    directory = root / name
    directory.mkdir()
    game = directory / "thp8_preflight_game"
    game.write_text('#!/bin/sh\nfor a in "$@"; do printf "%s\\n" "$a"; done > "$(dirname "$0")/argv.out"\n')
    game.chmod(game.stat().st_mode | stat.S_IXUSR)
    (directory / "launch.args").write_text(launch_args)
    return game


def install_files(game: pathlib.Path, recipe="recipe-bytes", translator=b"translator-bytes",
                  material="material-bytes", sdk=None):
    """Make the stage look like an install the set can be compared with: the shipped recipe and
    translator beside the game, build-id.json, and a game data root holding MaterialLibrary."""
    stage_dir = game.parent
    (stage_dir / "recipe").mkdir(exist_ok=True)
    (stage_dir / "recipe" / "native-pair-recipe-v1.tsv").write_text(recipe)
    (stage_dir / "translator").mkdir(exist_ok=True)
    (stage_dir / "translator" / "thps_p8_translate").write_bytes(translator)
    data = stage_dir / "gamedata" / "DATA" / "FXFILES"
    data.mkdir(parents=True, exist_ok=True)
    (data / "MaterialLibrary.bin.xen").write_text(material)
    if sdk is not None:
        (stage_dir / "build-id.json").write_text(json.dumps({"build_id": "test", "sdk_rev": sdk}))
    return f"--game_data_root={stage_dir / 'gamedata'}"


def run(launcher, game, *args, env=None):
    environment = dict(os.environ)
    environment.pop("THPS_P8_ALLOW_UNPREPARED_TRANSLATIONS", None)
    environment.update(env or {})
    return subprocess.run([launcher, f"--launcher-game={game}", "--no-sweep", "--force", "--", *args],
                          capture_output=True, text=True, timeout=60, env=environment)


def argv_out(game):
    return (game.parent / "argv.out").read_text().splitlines()


def main() -> int:
    launcher = sys.argv[1]
    assert os.path.isabs(launcher), "supply an absolute launcher path"
    placeholder = "--guest_native_present=true\n--native_translation_dir=@TRANSLATIONS@\n"
    with tempfile.TemporaryDirectory(prefix="thp8-preflight-") as tmp:
        root = pathlib.Path(tmp)
        user = root / "user"
        store = user / "native-translations"
        user_arg = f"--user_data_root={user}"

        # 1. no set at all: refused with the distinct status and a sentence, no child.
        game = stage(root, "none", placeholder)
        result = run(launcher, game, user_arg)
        assert result.returncode == REFUSED, (result.returncode, result.stderr)
        assert "has not been prepared" in result.stderr, result.stderr
        assert not (game.parent / "argv.out").exists(), "a refused launch must not start the child"

        # 2. a valid, selected set: the placeholder becomes the set's absolute directory.
        key = make_set(store)
        game = stage(root, "placeholder", placeholder)
        result = run(launcher, game, user_arg)
        assert result.returncode == 0, result.stderr
        assert f"--native_translation_dir={store}/{key}" in argv_out(game), argv_out(game)
        assert "--guest_native_present=true" in argv_out(game)

        # 3. the GUI's own spelling, a relative dir under the user data root, passes as given.
        game = stage(root, "relative", placeholder)
        result = run(launcher, game, user_arg, f"--native_translation_dir=native-translations/{key}")
        assert result.returncode == 0, result.stderr
        assert f"--native_translation_dir=native-translations/{key}" in argv_out(game)
        assert not any("@TRANSLATIONS@" in a for a in argv_out(game))

        # 4. no user data root: the placeholder and a relative dir both cannot resolve.
        game = stage(root, "noroot", placeholder)
        assert run(launcher, game).returncode == REFUSED
        game = stage(root, "noroot2", placeholder)
        assert run(launcher, game, f"--native_translation_dir=native-translations/{key}").returncode == REFUSED
        # ...but an absolute dir needs none.
        game = stage(root, "absolute", placeholder)
        result = run(launcher, game, f"--native_translation_dir={store}/{key}")
        assert result.returncode == 0, result.stderr

        # 5. damaged sets are refused with the "incomplete" sentence.
        victim = store / key / "translated_0000000000000000_0000000000000000.abi"
        victim.unlink()
        game = stage(root, "missingfile", placeholder)
        result = run(launcher, game, user_arg)
        assert result.returncode == REFUSED and "incomplete" in result.stderr, result.stderr
        victim.write_text("x0abi")
        receipt = store / key / "receipt.json"
        original = receipt.read_text()
        receipt.write_text(original.replace('"pairs": 3', '"pairs": 4'))
        game = stage(root, "badreceipt", placeholder)
        assert run(launcher, game, user_arg).returncode == REFUSED
        receipt.write_text("not json")
        assert run(launcher, game, user_arg).returncode == REFUSED
        receipt.unlink()
        assert run(launcher, game, user_arg).returncode == REFUSED
        receipt.write_text(original)
        assert run(launcher, game, user_arg).returncode == 0, "restored receipt passes"

        # 6. a selector naming a key with no directory, or garbage, selects nothing.
        (store / "active.json").write_text('{\n "schema": "thp8.native-translation-active/v1",\n "set_key": "%s"\n}\n' % ("0" * 32))
        assert run(launcher, game, user_arg).returncode == REFUSED
        (store / "active.json").write_text("garbage")
        assert run(launcher, game, user_arg).returncode == REFUSED

        # 7. the developer escape hatch, and stages that do not name the flag at all.
        result = run(launcher, game, user_arg, env={"THPS_P8_ALLOW_UNPREPARED_TRANSLATIONS": "1"})
        assert result.returncode == 0, result.stderr
        plain = stage(root, "plain", "--guest_native_present=true\n")
        result = run(launcher, plain, user_arg, "--native_translation_dir=native-translations/" + "0" * 32)
        assert result.returncode == 0, "a stage that does not name the flag is outside the step"

        # 8. U1: the set must belong to this install (recipe, translator, game data, SDK).
        shutil.rmtree(store)
        key = make_set(store)
        game = stage(root, "install-match", placeholder)
        data_arg = install_files(game)
        result = run(launcher, game, user_arg, data_arg)
        assert result.returncode == 0, ("a set matching the install is accepted", result.stderr)
        assert f"--native_translation_dir={store}/{key}" in argv_out(game), argv_out(game)

        def refused(name, **changes):
            g = stage(root, name, placeholder)
            arg = install_files(g, **changes)
            r = run(launcher, g, user_arg, arg)
            assert r.returncode == REFUSED, (name, r.returncode, r.stderr)
            assert "no longer matches this install" in r.stderr, (name, r.stderr)
            assert not (g.parent / "argv.out").exists(), "a stale set must not start the child"

        refused("stale-recipe", recipe="recipe-bytes-v2")
        refused("stale-translator", translator=b"translator-bytes-v2")
        refused("stale-game-data", material="other-disc")
        refused("stale-sdk", sdk="abc1234")
        # the developer escape still wins, and an install without the shipped files is not compared
        g = stage(root, "stale-escape", placeholder)
        arg = install_files(g, recipe="changed")
        assert run(launcher, g, user_arg, arg,
                   env={"THPS_P8_ALLOW_UNPREPARED_TRANSLATIONS": "1"}).returncode == 0
        # a set prepared for an SDK build is accepted by the install of that build
        shutil.rmtree(store)
        key = make_set(store, sdk="abc1234")
        g = stage(root, "sdk-match", placeholder)
        assert run(launcher, g, user_arg, install_files(g, sdk="abc1234")).returncode == 0

        # 9. shader cooking (2026-11-20): a stage shipping the pipeline recipe and the cook tool needs this device's pipelines
        # cooked for the set (<user>/native-pipelines/<cook key>), or 78; the cook key is pinned against a Python implementation.
        shutil.rmtree(store)
        key = make_set(store)
        g = stage(root, "cook", placeholder)
        arg = install_files(g)
        (g.parent / "recipe" / "native-pipeline-recipe-v1.tsv").write_text("# recipe\n")
        (g.parent / "translator" / "thps_p8_pipeline_cook").write_bytes(b"cook-tool")
        r = run(launcher, g, user_arg, arg)
        if "pipeline cook not checked" in r.stderr:
            print("case 9 skipped: no Vulkan device here (" + r.stderr.strip().splitlines()[-1] + ")")
            print("launcher native translation preflight: 8 cases passed")
            return 0
        assert r.returncode == REFUSED and "graphics pipelines refused" in r.stderr, (r.returncode, r.stderr)
        assert not (g.parent / "argv.out").exists(), "an uncooked launch must not start the child"
        line = next(l for l in r.stderr.splitlines() if "graphics pipelines refused" in l)
        ident = dict(w.split("=", 1) for w in line.split() if "=" in w and w.split("=", 1)[0] in ("vendor", "device", "driver", "uuid"))
        cook_key = sha("thp8-native-pipeline-cook\n" f"set_key={key}\nrecipe_sha256={sha('# recipe' + chr(10))}\n"
                       f"tool_sha256={sha(b'cook-tool')}\nvendor={ident['vendor']}\ndevice={ident['device']}\n"
                       f"driver={ident['driver'].rstrip(',')}\nuuid={ident['uuid']}\nstep_version=1\n")[:32]
        assert f"key {cook_key}" in line, ("the C++ cook key differs from the Python one", line, cook_key)
        # the bench escape skips only the cook
        r = run(launcher, g, user_arg, arg, env={"THPS_P8_ALLOW_UNCOOKED_PIPELINES": "1"})
        assert r.returncode == 0, r.stderr
        assert not any(a.startswith("--native_pipeline_prewarm_file=") for a in argv_out(g))
        (g.parent / "argv.out").unlink()
        # a cook with its receipt: accepted, and the game is pointed at its two files
        cook = user / "native-pipelines" / cook_key
        cook.mkdir(parents=True)
        (cook / "native-pipelines-v1.bin").write_bytes(b"p")
        (cook / "native-vk-pipeline-cache-v1.bin").write_bytes(b"c")
        receipt = {"schema": "thp8.native-pipeline-cook-receipt/v1", "cook_key": cook_key, "set_key": key,
                   "recipe_sha256": sha("# recipe\n"), "tool_sha256": sha(b"cook-tool"), "device_uuid": ident["uuid"],
                   "device_name": "test", "step_version": "1", "vendor_id": int(ident["vendor"], 16),
                   "device_id": int(ident["device"], 16), "driver_version": int(ident["driver"].rstrip(",")), "pipelines": 2,
                   "created": 2, "failed": 0, "unresolved": 0, "cache_bytes": 1, "cook_ms": 1}
        (cook / "receipt.json").write_text(
            "{\n" + ",\n".join(f" {json.dumps(k)}: {json.dumps(v)}" for k, v in receipt.items()) + "\n}\n")
        r = run(launcher, g, user_arg, arg)
        assert r.returncode == 0, r.stderr
        assert f"--native_pipeline_prewarm_file={cook}/native-pipelines-v1.bin" in argv_out(g), argv_out(g)
        assert f"--native_vk_pipeline_cache_file={cook}/native-vk-pipeline-cache-v1.bin" in argv_out(g)
        # a driver update (another key): refused again
        (g.parent / "argv.out").unlink()
        (g.parent / "translator" / "thps_p8_pipeline_cook").write_bytes(b"cook-tool-v2")
        r = run(launcher, g, user_arg, arg)
        assert r.returncode == REFUSED and "different graphics driver" in r.stderr, r.stderr
    print("launcher native translation preflight: 9 cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
