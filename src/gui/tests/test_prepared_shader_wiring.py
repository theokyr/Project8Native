"""Read-only source wiring checks; no GUI, native child, compiler or game run."""
from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[1] / "src"


def body(source, signature):
    start = source.index("{", source.index(signature))
    depth = 1
    end = start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class PreparedShaderWiring(unittest.TestCase):
    def test_parse_failure_precedes_gui_and_profile_migration(self):
        main = (SOURCE / "main.cpp").read_text()
        parsed = main.index("thps::ParseProfileCli(")
        self.assertLess(parsed, main.index("if (!profile_cli.ok)"))
        self.assertLess(main.index("if (!profile_cli.ok)"), main.index("thps::AdoptPortableDefaultProfile("))
        self.assertLess(main.index("if (!profile_cli.ok)"), main.index("SDL_Init("))

    def test_full_authority_copied_before_child_arguments_move(self):
        main = (SOURCE / "main.cpp").read_text()
        self.assertIn('"thps_p8_gui"), profile_cli,', main)
        self.assertLess(main.index("thps::ProfileSwitchAuthority profile_switch_authority"),
                        main.index("std::move(profile_cli.child_arguments)"))
        self.assertIn("std::move(profile_switch_authority)", main)

    def test_direct_play_uses_same_action_and_final_launch_argv(self):
        main = (SOURCE / "main.cpp").read_text()
        direct = body(main, "if (direct_play && app.IsInstalled())")
        self.assertIn('app.OnAction("play")', direct)
        self.assertEqual(main.count("app.LaunchArgv()"), 1)
        self.assertLess(main.index("app.LaunchArgv()"), main.index("thps::platform::ExecReplace(launch)"))

    def test_selection_composes_after_settings_without_changing_them(self):
        app = (SOURCE / "launcher_app.cpp").read_text()
        launch = body(app, "LauncherApp::BuildLaunchArgv() const")
        self.assertIn("settings_authority_.snapshot().requested", launch)
        self.assertIn("settings_recovery_gate_.GuardLaunchArgv(", launch)
        self.assertIn("ApplyPreparedShaderSelection(\n          AppendChildArguments(", launch)
        self.assertIn("profile_switch_authority_.original.prepared_shaders", launch)
        self.assertLess(launch.index("settings_authority_.RenderArgv("),
                        launch.index("ApplyPreparedShaderSelection("))
        self.assertNotIn("PersistSettings", launch)
        final = body(app, "LauncherApp::LaunchArgv()")
        self.assertIn("BuildLaunchArgv()", final)
        self.assertIn("shader_preparation_session_.TakeLaunchArgv(argv)", final)

    def test_switch_and_return_cannot_silently_reuse_approval(self):
        switch = body((SOURCE / "profile_switch.cpp").read_text(), "bool CanSwitchProfiles(")
        self.assertIn("!authority.original.prepared_shaders.configured()", switch)
        cli = (SOURCE / "profile_cli.cpp").read_text()
        returned = body(cli, "ProfileReturnArgumentsResult BuildProfileReturnArguments(")
        self.assertIn("original.prepared_shaders.configured()", returned)
        self.assertLess(returned.index("original.prepared_shaders.configured()"),
                        returned.index("result.arguments ="))

    def test_composer_is_lexical_only_and_inserts_before_separator(self):
        cli = (SOURCE / "profile_cli.cpp").read_text()
        composed = body(cli, "std::vector<std::string> ApplyPreparedShaderSelection(")
        self.assertIn("launcher_argv.insert(launcher_argv.begin() + 1", composed)
        self.assertIn('"--launcher-shader-store="', composed)
        self.assertIn('"--launcher-shader-request="', composed)
        for forbidden in ("ifstream", "ReadShaderSelection", "ExecReplace", "platform::Run", "system("):
            self.assertNotIn(forbidden, composed)

    def test_new_preparation_family_is_closed_before_passthrough(self):
        source = (SOURCE / "profile_cli.cpp").read_text()
        raw = body(source, "bool IsRawShaderAuthority(")
        self.assertIn('name.starts_with("launcher-shader-prepare")', raw)
        name = body(source, "std::string_view OptionName(")
        self.assertIn('argument.starts_with("no-")', name)
        family = body(source, "bool IsShaderPreparationOption(")
        self.assertIn('starts_with("prepare-shader")', family)
        parsed = body(source, "ProfileCliResult ParseProfileCli(")
        raw_guard = body(parsed, "if (IsRawShaderAuthority(argument))")
        prepare_guard = body(parsed, "if (IsShaderPreparationOption(argument))")
        self.assertLess(parsed.index(raw_guard), parsed.index("if (passthrough) {\n      result.child_arguments"))
        self.assertLess(parsed.index(prepare_guard), parsed.index("if (passthrough) {\n      result.child_arguments"))
        self.assertIn("if (passthrough)", prepare_guard)
        self.assertIn("interactive approval, not a trust flag", prepare_guard)
        self.assertNotIn("child_arguments", prepare_guard)

    def test_three_fields_and_pair_required_without_implicit_approval(self):
        source = (SOURCE / "profile_cli.cpp").read_text()
        parsed = body(source, "ProfileCliResult ParseProfileCli(")
        self.assertIn("saw_prepare_recipe && saw_prepare_hash && saw_prepare_work && saw_shader_store && saw_shader_request", parsed)
        for term in ("ValidShaderAuthorityPath(result.shader_preparation.recipe)",
                     "ValidShaderAuthorityHash(result.shader_preparation.recipe_sha256)",
                     "ValidShaderAuthorityPath(result.shader_preparation.work)"):
            self.assertIn(term, parsed)
        for forbidden in (".Confirm(", ".BeginReview(", ".TakeLaunchArgv(", "PrepareShaderSelection(",
                          "ifstream", "REXLOG", "ExecReplace", "system("):
            self.assertNotIn(forbidden, source)
        self.assertNotIn('"--launcher-shader-prepare-trust"', source)
        header = (SOURCE / "profile_cli.h").read_text()
        self.assertIn("ShaderPreparationAuthority shader_preparation;", header)

    def test_new_preparation_profile_guards_are_explicit_even_without_pair(self):
        source = (SOURCE / "profile_cli.cpp").read_text()
        returned = body(source, "ProfileReturnArgumentsResult BuildProfileReturnArguments(")
        self.assertIn("original.shader_preparation.configured()", returned)
        switch = body((SOURCE / "profile_switch.cpp").read_text(), "bool CanSwitchProfiles(")
        self.assertIn("!authority.original.shader_preparation.configured()", switch)
        composer = body(source, "std::vector<std::string> ApplyPreparedShaderSelection(")
        self.assertIn("IsShaderPreparationOption(argument)", composer)
        self.assertIn("IsRawShaderAuthority(argument)", composer)


if __name__ == "__main__":
    unittest.main()
