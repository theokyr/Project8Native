from __future__ import annotations

import importlib.util
import json
import os
import tempfile
import unittest
from pathlib import Path


TOOL_PATH = Path(__file__).resolve().parents[1] / "tools" / "render_settings_evidence_ledger.py"
SPEC = importlib.util.spec_from_file_location("render_settings_evidence_ledger", TOOL_PATH)
assert SPEC and SPEC.loader
TOOL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL)


PROVEN = [
    ("proven.display.window_size", "display.window_size", "display", 10, 1),
    ("proven.display.monitor", "display.monitor", "display", 10, 2),
    ("proven.display.mode", "display.mode", "display", 10, 3),
    ("proven.display.output_fit", "display.output_fit", "display", 10, 4),
    ("proven.internal.compatibility_sync", "internal.compatibility_sync", "display", 10, 5),
    ("proven.graphics.performance_preset", "graphics.performance_preset", "performance", 20, 1),
    ("proven.graphics.frame_pacing", "graphics.frame_pacing", "performance", 20, 2),
    ("proven.display.brightness", "display.brightness", "display", 20, 1),
    ("proven.hud.trick_string", "hud.trick_string", "display", 20, 4),
    ("proven.video.subtitles", "video.subtitles", "display", 20, 7),
    ("proven.controls.rumble", "controls.rumble", "controls", 50, 1),
    ("proven.controls.camera.invert_y", "controls.camera.invert_y", "controls", 50, 3),
    ("proven.controls.gamepad_prompt_labels", "controls.gamepad_prompt_labels", "controls", 50, 4),
    ("proven.launcher.ui_scale", "launcher.ui_scale", "launcher", 55, 1),
    ("proven.launcher.high_contrast", "launcher.high_contrast", "launcher", 55, 2),
    ("proven.launcher.reduce_motion", "launcher.reduce_motion", "launcher", 55, 3),
    ("proven.launcher.quick_start", "launcher.quick_start", "startup", 1, 1),
]
FAMILIES = [
    ("family.gameplay", "gameplay", 10), ("family.display", "display", 20),
    ("family.graphics", "graphics", 30), ("family.audio", "audio", 40),
    ("family.controls", "controls", 50),
    ("family.accessibility", "accessibility", 60),
    ("family.language", "language", 70), ("family.profiles", "profiles", 80),
    ("family.mods", "mods", 90), ("family.achievements", "achievements", 100),
    ("family.about_updates_licenses", "about_updates_licenses", 110),
]
CANDIDATES = [
    ("candidate.gameplay.blood", "gameplay.blood", "gameplay", 10, 1),
    ("candidate.hud.score", "hud.score", "display", 20, 2),
    ("candidate.hud.compass", "hud.compass", "display", 20, 3),
    ("candidate.hud.special_meter", "hud.special_meter", "display", 20, 5),
    ("candidate.hud.balance_meter", "hud.balance_meter", "display", 20, 6),
    ("candidate.network.names_scores", "network.names_scores", "display", 20, 8),
    ("candidate.controls.camera.invert_x", "controls.camera.invert_x", "controls", 50, 2),
]


def payload() -> dict[str, object]:
    records = []
    for record_id, stable_id, page, page_order, row_order in PROVEN:
        records.append({
            "disposition": "Proven", "page": page, "page_order": page_order,
            "row_order": row_order, "record_id": record_id,
            "accepted_stable_id": stable_id, "candidate_stable_id": "", "evidence_id": "EVIDENCE",
            "evidence_summary": "summary", "decision_rule": "rule",
            "required_fixture": "fixture", "invalidation_conditions": "conditions",
        })
    for record_id, candidate_id, page, page_order, row_order in CANDIDATES:
        records.append({
            "disposition": "TraceRequired", "page": page, "page_order": page_order,
            "row_order": row_order, "record_id": record_id, "accepted_stable_id": "",
            "candidate_stable_id": candidate_id, "evidence_id": "TRACE",
            "evidence_summary": "observed candidate", "decision_rule": "trace before admission",
            "required_fixture": "fixture", "invalidation_conditions": "conditions",
        })
    for record_id, page, page_order in FAMILIES:
        records.append({
            "disposition": "TraceRequired", "page": page, "page_order": page_order,
            "row_order": 0, "record_id": record_id, "accepted_stable_id": "", "candidate_stable_id": "",
            "evidence_id": "GATE", "evidence_summary": "unresolved",
            "decision_rule": "trace before admission", "required_fixture": "fixture",
            "invalidation_conditions": "conditions",
        })
    return {"ledger_version": 1, "records": records}


class SettingsEvidenceLedgerToolTest(unittest.TestCase):
    def test_deterministic_and_separate_dispositions(self) -> None:
        first = TOOL.render(payload())
        self.assertEqual(first, TOOL.render(payload()))
        lines = first.splitlines()
        self.assertEqual(len(lines), 36)
        self.assertTrue(lines[1].startswith("Proven\t"))
        self.assertTrue(lines[17].startswith("Proven\t"))
        self.assertTrue(lines[18].startswith("TraceRequired\t"))
        self.assertIn(
            "Proven\tdisplay\t10\t4\tproven.display.output_fit\tdisplay.output_fit\t",
            first,
        )
        self.assertNotIn("TraceRequired\tgameplay\t10\t0\tfamily.gameplay\tgameplay.", first)

    def test_missing_family_cannot_silently_disappear(self) -> None:
        value = payload()
        value["records"].pop()  # type: ignore[union-attr]
        with self.assertRaisesRegex(TOOL.LedgerError, "committed page list"):
            TOOL.render(value)

    def test_trace_family_cannot_claim_schema_id(self) -> None:
        value = payload()
        value["records"][len(PROVEN)]["accepted_stable_id"] = "gameplay.invented"  # type: ignore[index]
        with self.assertRaisesRegex(TOOL.LedgerError, "accepted ID"):
            TOOL.render(value)

    def test_cli_generate_and_check_with_fake_binary(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            dump = root / "dump.json"
            dump.write_text(json.dumps(payload()), encoding="utf-8")
            binary = root / "ledger-dump"
            binary.write_text(
                "#!/bin/sh\n"
                "test \"$1\" = --dump-settings-evidence-ledger || exit 9\n"
                f"exec /usr/bin/cat {dump}\n",
                encoding="utf-8",
            )
            os.chmod(binary, 0o700)
            output = root / "ledger.tsv"
            self.assertEqual(TOOL.main(["--ledger-binary", str(binary), "--output", str(output)]), 0)
            self.assertEqual(TOOL.main(["--ledger-binary", str(binary), "--output", str(output), "--check"]), 0)
            output.write_text(output.read_text(encoding="utf-8") + "stale\n", encoding="utf-8")
            self.assertEqual(TOOL.main(["--ledger-binary", str(binary), "--output", str(output), "--check"]), 1)


if __name__ == "__main__":
    unittest.main()
