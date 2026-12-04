"""Default source-only contracts; root may opt into a pinned native negative matrix.

Native opt-in: THPS_SHADER_PREPARE_LAUNCHER=/absolute/frozen/launcher and
THPS_SHADER_PREPARE_LAUNCHER_SHA256=<exact lowercase SHA256>. No compiler,
translator or game is invoked by this test. A buggy native launcher might try
the authored sentinel player; that changes the snapshot and fails the test.
The positive cook/player fixture belongs to the preparation module's harness.
"""
import hashlib
import os
from pathlib import Path
import signal
import stat
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def body(source, signature):
    start = source.index("{", source.index(signature))
    depth, end = 1, start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class ShaderPrepareWiring(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "src/launcher/main.cpp").read_text()

    def test_only_new_prepare_family_reserved_globally(self):
        family = body(self.source, "bool IsShaderPrepareOptionFamily(")
        self.assertIn('starts_with("--launcher-shader-prepare")', family)
        self.assertIn('starts_with("--no-launcher-shader-prepare")', family)
        self.assertNotIn('starts_with("--launcher-shader")', family)
        parser = body(self.source, "Options ParseArgs(")
        reserved = body(parser, "if (IsShaderPrepareOptionFamily(arg))")
        self.assertIn("if (passthrough) { options.invalid = true; continue; }", reserved)
        self.assertNotIn("child_args", reserved)
        self.assertLess(parser.index(reserved), parser.index("if (passthrough) {\n      options.child_args"))
        self.assertIn("} else {\n        options.invalid = true;", reserved)

    def test_four_exact_unique_flags_no_implicit_trust(self):
        parser = body(self.source, "Options ParseArgs(")
        for suffix, field, seen in (("recipe", "recipe", "recipe"),
                                    ("sha256", "sha256", "hash"),
                                    ("work", "work", "work")):
            self.assertIn(f'TakeUniqueOption(arg, "--launcher-shader-prepare-{suffix}=",', parser)
            self.assertIn(f'&options.shader_prepare_{field}, &saw_prepare_{seen}', parser)
        self.assertIn('arg == "--launcher-shader-prepare-trust" && !options.shader_prepare_trust', parser)
        self.assertIn("bool shader_prepare_trust = false;", self.source)
        self.assertIn("saw_prepare_recipe && saw_prepare_hash && saw_prepare_work && options.shader_prepare_trust &&", parser)
        self.assertIn("saw_shader_store && saw_shader_request", parser)

    def test_malformed_paths_hashes_and_nonlaunch_modes_fail_closed(self):
        parser = body(self.source, "Options ParseArgs(")
        validation = body(parser, "if (options.shader_prepare_seen)")
        for term in ("CanonicalCapturePath(options.shader_prepare_recipe)",
                     "CanonicalCapturePath(options.shader_prepare_work)",
                     "CanonicalCapturePath(options.shader_store)",
                     "CanonicalShaderHash(options.shader_prepare_sha256)",
                     "CanonicalShaderHash(options.shader_request)",
                     "options.help || options.check_only || options.sweep_only || options.json",
                     "options.invalid = true"):
            self.assertIn(term, validation)
        digest = body(self.source, "bool CanonicalShaderHash(")
        self.assertIn("value.size() != 64", digest)
        self.assertIn("c >= 'a' && c <= 'f'", digest)
        path = body(self.source, "bool CanonicalCapturePath(")
        for term in ("path.is_absolute()", "path.lexically_normal()", "path.root_path()",
                     'component == "."', 'component == ".."'):
            self.assertIn(term, path)

    def test_mixed_authority_cannot_hide_in_prepare_player_arguments(self):
        parser = body(self.source, "Options ParseArgs(")
        validation = body(parser, "if (options.shader_prepare_seen)")
        self.assertIn("for (const auto& argument : options.child_args)", validation)
        self.assertIn('argument.starts_with("--launcher-shader")', validation)
        self.assertIn('argument.starts_with("--no-launcher-shader")', validation)
        self.assertIn("options.invalid = true;", validation)
        # Capture parsing is still exclusive over the WHOLE argument vector.
        capture = body(self.source, "ProfileCaptureOptions ParseProfileCaptureArgs(")
        self.assertIn("return result;  // Includes every player option, delimiter and duplicate.", capture)
        self.assertNotIn("PrepareShaderSelection", capture)

    def test_new_prepare_refuses_profile_return_without_changing_legacy_selection(self):
        parser = body(self.source, "Options ParseArgs(")
        validation = body(parser, "if (options.shader_prepare_seen)")
        self.assertIn("options.profile_authority_seen)", validation)
        self.assertIn("options.invalid = true;", validation)
        builder = body(self.source, "std::optional<std::vector<std::string>> BuildProfileReturnArgv(")
        self.assertNotIn("shader_selection_seen", builder)
        self.assertNotIn("shader_prepare_seen", builder)
        self.assertIn('"--show-profiles"', builder)

    def test_invalid_and_conflicting_initial_args_precede_native_operations(self):
        main = body(self.source, "int main(int argc, char** argv)")
        invalid = body(main, "if (options.invalid)")
        conflicts = body(main, "if (options.shader_selection_seen && ConflictsWithShaderSelection(options.child_args))")
        self.assertIn("return 2;", invalid)
        self.assertIn("return 2;", conflicts)
        for operation in ("SelfPath(", "BuildProfileReturnArgv(", "Preflight(", "SweepOrphans(",
                          "PrepareShaderSelection(", "ReadShaderSelection(", "CreateRestartTicket(", "RunChild("):
            self.assertLess(main.index(invalid), main.index(operation))
            self.assertLess(main.index(conflicts), main.index(operation))
        capture = body(main, "if (capture.seen)")
        self.assertIn("if (!capture.valid)", capture)
        self.assertLess(capture.index("return 2;"), capture.index("CaptureShaderProfile("))
        self.assertIn("return result.qualified ? 0 : 1;", capture)

    def test_expected_authority_is_passed_before_worker_or_commit(self):
        main = body(self.source, "int main(int argc, char** argv)")
        prepare = body(main, "if (options.shader_prepare_seen)")
        self.assertIn("options.shader_prepare_recipe, options.shader_prepare_sha256,", prepare)
        self.assertIn("options.shader_prepare_work, options.shader_store, options.shader_request,", prepare)
        self.assertIn("options.shader_prepare_trust", prepare)
        api = (ROOT / "src/launcher/shader_prelaunch_prepare.h").read_text()
        self.assertIn("const std::filesystem::path& expected_store", api)
        self.assertIn("std::string_view expected_request_sha256", api)
        self.assertIn("bool trust_pinned_worker = false", api)

    def test_only_selected_exact_returned_authority_can_reach_player(self):
        main = body(self.source, "int main(int argc, char** argv)")
        prepare = body(main, "if (options.shader_prepare_seen)")
        selected = body(prepare, 'if (prepared.status != "selected")')
        self.assertIn("return 1;", selected)
        self.assertIn("commit_uncertain", selected)
        mismatch = body(prepare, "if (prepared.store !=")
        self.assertIn("return 2;", mismatch)
        self.assertIn("prepared.store != std::filesystem::path(options.shader_store)", prepare)
        self.assertIn("prepared.request_sha256 != options.shader_request", prepare)
        self.assertNotIn("launch_args.insert", prepare)
        self.assertNotIn("RunChild(", prepare)
        self.assertNotIn("ReadShaderSelection(", prepare)
        self.assertIn("status=%.80s error=%.160s", prepare)

    def test_prepare_once_before_playerloop_but_selection_each_restart(self):
        main = body(self.source, "int main(int argc, char** argv)")
        self.assertEqual(main.count("thps::launcher::PrepareShaderSelection("), 1)
        prepare = body(main, "if (options.shader_prepare_seen)")
        self.assertLess(main.index(prepare), main.index("if (!Preflight(game_name, options.force))"))
        self.assertLess(main.index(prepare), main.index("while (true)"))
        self.assertLess(main.index("while (true)"), main.index("ReadShaderSelection("))
        self.assertLess(main.index("ReadShaderSelection("), main.index("CreateRestartTicket("))
        loop = body(main, "while (true)")
        self.assertNotIn("PrepareShaderSelection(", loop)
        self.assertIn("ConflictsWithShaderSelection(child_args)", loop)
        self.assertIn("RefreshManagedSettingsArgs(child_args)", loop)

    def test_ordinary_launch_and_profile_handoff_are_not_implicitly_rewritten(self):
        main = body(self.source, "int main(int argc, char** argv)")
        prepare = body(main, "if (options.shader_prepare_seen)")
        for token in ("options.profile_name =", "options.shader_request =", "options.shader_store =",
                      "CaptureShaderProfile(", "ReplaceWithProfileGui(", "RunChild("):
            self.assertNotIn(token, prepare)
        self.assertIn("if (!profile_return_argv)", main)
        self.assertIn("profile handoff request refused because return authority is unavailable", main)
        self.assertIn("std::vector<std::string> child_args = options.child_args;", main)
        self.assertIn("RunChild(game, launch_args)", main)
        selection = (ROOT / "src/launcher/shader_selection.h").read_text()
        self.assertIn("native SDK", selection)
        self.assertIn("must still validate the pack/profile", selection)


class NativePrepareNegativeMatrix(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        path = os.environ.get("THPS_SHADER_PREPARE_LAUNCHER")
        digest = os.environ.get("THPS_SHADER_PREPARE_LAUNCHER_SHA256")
        if path is None and digest is None:
            raise unittest.SkipTest("Native launcher matrix not opted in; source checks are not native validation")
        if not path or not digest:
            raise AssertionError("Native matrix requires BOTH launcher path and exact SHA256")
        cls.launcher = Path(path)
        cls.digest = digest
        if os.name != "posix":
            raise AssertionError("Native matrix's owned process-group cleanup requires POSIX")
        if not cls.launcher.is_absolute() or cls.launcher.is_symlink() or not cls.launcher.is_file():
            raise AssertionError("Native launcher must be an absolute regular non-symlink file")
        if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
            raise AssertionError("Invalid native launcher SHA256 pin")
        cls.check_pin()

    @classmethod
    def check_pin(cls):
        if hashlib.sha256(cls.launcher.read_bytes()).hexdigest() != cls.digest:
            raise AssertionError("Native launcher changed or does not match the explicit pin")

    @staticmethod
    def snapshot(root):
        result = {}
        for path in sorted(root.rglob("*")):
            mode = path.lstat().st_mode
            if stat.S_ISREG(mode):
                value = hashlib.sha256(path.read_bytes()).hexdigest()
            elif stat.S_ISLNK(mode):
                value = os.readlink(path)
            elif stat.S_ISDIR(mode):
                value = "directory"
            else:
                value = "unexpected-special-file"
            result[str(path.relative_to(root))] = (mode, value)
        return result

    def run_case(self, mutation, expected):
        self.check_pin()
        with tempfile.TemporaryDirectory(prefix="thp8-prepare-negative-") as temporary:
            root = Path(temporary)
            root.chmod(0o700)
            store = root / "store"
            store.mkdir(mode=0o700)
            recipe = root / "recipe.json"
            recipe.write_bytes(b"{}\n")  # Not a cookable recipe; never a native worker fixture.
            recipe.chmod(0o600)
            for path in (root / "worker.log", root / "output.log", store / "sentinel"):
                path.write_text("must remain unchanged\n")
                path.chmod(0o600)
            player = root / "sentinel-player.py"
            player.write_text("#!/usr/bin/env python3\nfrom pathlib import Path\n"
                              "Path(__file__).with_name('PLAYER_WAS_RUN').write_text('unexpected')\n")
            player.chmod(0o700)
            flags = ["--launcher-shader-prepare-recipe=" + str(recipe),
                     "--launcher-shader-prepare-sha256=" + hashlib.sha256(recipe.read_bytes()).hexdigest(),
                     "--launcher-shader-prepare-work=" + str(root / "new-work"),
                     "--launcher-shader-prepare-trust",
                     "--launcher-shader-store=" + str(store),
                     "--launcher-shader-request=" + "a" * 64]
            arguments = mutation(list(flags), root)
            before = self.snapshot(root)
            env = os.environ.copy()
            env.pop("THPS_P8_RESTART_TICKET", None)
            env.pop("THPS_P8_RESTART_NONCE", None)
            process = subprocess.Popen(
                [str(self.launcher), "--launcher-game=" + str(player), *arguments],
                cwd=root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                start_new_session=True)
            try:
                stdout, stderr = process.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                # Only this test-created process group, never a name/global scan.
                os.killpg(process.pid, signal.SIGKILL)
                process.communicate(timeout=5)
                self.fail("Pinned launcher negative case exceeded its owned 10-second timeout")
            self.assertEqual(process.returncode, expected, (stdout[:1024], stderr[:2048]))
            self.assertEqual(self.snapshot(root), before,
                             "Rejected request changed worker/work/output/store/player/log sentinels")
            self.assertFalse((root / "new-work").exists())
            self.assertFalse((root / "PLAYER_WAS_RUN").exists())
        self.check_pin()

    def test_parse_failures_do_not_start_worker_or_player(self):
        cases = []
        for index in range(6):
            cases.append((f"missing-field-{index}", lambda flags, root, i=index: flags[:i] + flags[i + 1:]))
            cases.append((f"duplicate-field-{index}", lambda flags, root, i=index: flags + [flags[i]]))
        for argument in ("--launcher-shader-prepare", "--launcher-shader-prepare-unknown=1",
                         "--no-launcher-shader-prepare-trust", "--launcher-shader-prepare-trust=false",
                         "--launcher-shader-prepare-recipe", "--launcher-help", "--check", "--sweep-only", "--json",
                         "--launcher-capture-shader-profile", "--no-launcher-capture-unknown",
                         "--launcher-shader-store", "--no-launcher-shader-request=bad",
                         "--gpu_shader_pack_path=/not-authorized", "--no-gpu_shader_pack_strict",
                         "--async_shader_compilation=false"):
            cases.append((argument, lambda flags, root, a=argument: flags + [a]))
        cases.extend([
            ("all-authority-behind-delimiter", lambda flags, root: ["--", *flags]),
            ("duplicate-prepare-behind-delimiter", lambda flags, root: [*flags, "--", flags[0]]),
            ("negated-prepare-behind-delimiter", lambda flags, root: [*flags, "--", "--no-launcher-shader-prepare"]),
            ("mixed-store-behind-delimiter", lambda flags, root: [*flags, "--", flags[4]]),
            ("conflict-behind-delimiter", lambda flags, root: [*flags, "--", "--gpu_shader_pack_sha256=" + "b" * 64]),
            ("second-delimiter", lambda flags, root: [*flags, "--", "--"]),
            ("complete-profile-return-authority", lambda flags, root: [*flags,
                "--launcher-profile-gui=" + str(self.launcher.parent / "profile-gui-stub"),
                "--launcher-profile-game-root=" + str(root),
                "--launcher-profiles-root=" + str(root),
                "--launcher-profile=test", "--launcher-ui-locale=en"]),
        ])
        for index in (0, 2, 4):
            for value in ("", "relative", "/", "/tmp/../escape", "/tmp/trailing/"):
                def invalid_path(flags, root, i=index, v=value):
                    flags[i] = flags[i].split("=", 1)[0] + "=" + v
                    return flags
                cases.append((f"bad-path-{index}-{value}", invalid_path))
        for index in (1, 5):
            for value in ("", "a" * 63, "a" * 65, "A" * 64, "g" * 64):
                def invalid_hash(flags, root, i=index, v=value):
                    flags[i] = flags[i].split("=", 1)[0] + "=" + v
                    return flags
                cases.append((f"bad-hash-{index}-{value[:3]}", invalid_hash))
        for name, mutation in cases:
            with self.subTest(case=name):
                self.run_case(mutation, 2)

    def test_valid_parse_missing_recipe_or_wrong_pin_stops_before_work_or_player(self):
        def missing(flags, root):
            flags[0] = "--launcher-shader-prepare-recipe=" + str(root / "missing-recipe.json")
            return flags

        def wrong_hash(flags, root):
            flags[1] = "--launcher-shader-prepare-sha256=" + "0" * 64
            return flags

        for name, mutation in (("missing-recipe", missing), ("recipe-pin-mismatch", wrong_hash)):
            with self.subTest(case=name):
                self.run_case(mutation, 1)


if __name__ == "__main__":
    unittest.main()
