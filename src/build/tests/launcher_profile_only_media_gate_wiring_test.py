#!/usr/bin/env python3
"""Static wiring checks only; root separately compiles each SDK/title pairing."""
import argparse
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[3]
APP = ROOT / "recomp/build/src/thps_p8_app.h"
GUARD = "#if __has_include(<rex/system/shader_profile_exit.h>)"
SDK = OLD_SDK = None


def hook(text, name):
    start = text.index(" " + name + "(")
    return text[start:text.index("\n  }", start) + 4]


def without_new_sdk_blocks(text):
    return re.sub(re.escape(GUARD) + r"\n.*?#endif\n", "", text, flags=re.S)


class Wiring(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = APP.read_text()

    def test_capability_include_and_member_are_guarded(self):
        self.assertIn(GUARD + "\n#include <rex/system/shader_profile_exit.h>\n#endif", self.source)
        self.assertIn(GUARD + "\n  bool profile_only_media_gate_deferred_ = false;\n#endif", self.source)

    def test_only_explicit_typed_strict_probe_defers_early_gate(self):
        early = hook(self.source, "OnConfigurePaths")
        compact = re.sub(r"\s+", " ", early)
        self.assertIn("if (REXCVAR_GET(gpu_shader_profile_only) && REXCVAR_GET(gpu_shader_pack_strict))", compact)
        self.assertIn("profile_only_media_gate_deferred_ = true; return;", compact)
        self.assertEqual(early.count("dump_gate::Enforce(paths.game_data_root);"), 1)
        self.assertLess(early.index("#endif"), early.index("dump_gate::Enforce"))

    def test_final_hook_restores_gate_if_resolved_mode_changes(self):
        final = hook(self.source, "OnFinalizePaths")
        compact = re.sub(r"\s+", " ", final)
        self.assertIn("if (profile_only_media_gate_deferred_ && !(REXCVAR_GET(gpu_shader_profile_only) && REXCVAR_GET(gpu_shader_pack_strict)))", compact)
        self.assertIn("dump_gate::Enforce(defaults.game_data_root);", final)
        self.assertIn("return defaults;", final)
        self.assertNotIn("std::nullopt", final)
        self.assertNotIn("resume(", final)

    def test_old_sdk_path_retains_original_gate_and_no_new_symbols(self):
        old = without_new_sdk_blocks(self.source)
        early = hook(old, "OnConfigurePaths")
        self.assertEqual(re.sub(r"\s+", " ", early).strip(),
                         "OnConfigurePaths(rex::PathConfig& paths) override { dump_gate::Enforce(paths.game_data_root); }")
        self.assertNotIn("OnFinalizePaths(", old)
        self.assertNotIn("gpu_shader_profile_only", old)
        self.assertNotIn("profile_only_media_gate_deferred_", old)

    def test_sdk_latches_and_binds_before_final_hook_then_constructs(self):
        if SDK is None:
            self.skipTest("pass --sdk for source-order integration check")
        source = (SDK / "src/ui/rex_app.cpp").read_text()
        initialize = source[source.index("bool ReXApp::OnInitialize()"):
                            source.index("bool ReXApp::SetupEnvironment()")]
        positions = [initialize.index(token) for token in (
            "SetupEnvironment()", "shader_profile_only_requested_ =",
            "SetupPresentation()", "OnFinalizePaths(", "ConstructRuntime(*paths)", "LaunchModule()")]
        self.assertEqual(positions, sorted(positions))
        presentation = source[source.index("bool ReXApp::SetupPresentation()"):
                              source.index("void ReXApp::LaunchModule()")]
        self.assertIn("StartStrictGpuRelay(config_.graphics.get())", presentation)
        self.assertIn("candidate->profile_only() != shader_profile_only_requested_", source)
        # Title override is synchronous; no callback route may bypass its check.
        self.assertNotIn("resume(", hook(self.source, "OnFinalizePaths"))

    def test_old_sdk_has_no_profile_exit_capability(self):
        if OLD_SDK is None:
            self.skipTest("pass --old-sdk for capability absence check")
        self.assertFalse((OLD_SDK / "include/rex/system/shader_profile_exit.h").exists())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--old-sdk", type=Path)
    args, remaining = parser.parse_known_args()
    SDK, OLD_SDK = args.sdk, args.old_sdk
    unittest.main(argv=[sys.argv[0], *remaining])
