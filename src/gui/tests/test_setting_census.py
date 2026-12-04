"""Hermetic tests for the generated setting-census contracts."""

from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "render_setting_census.py"
EXPECTED_HEADER = (
    "page\trow_order\tstable_id\twidget\tvalue_type\towner\tscope\tlifecycle\t"
    "capability_predicate\tdependencies\trequested_effective_presentation\t"
    "help_key\tlocalization_keys\trecovery_behavior\tacceptance_fixture"
)


def _row(stable_id: str, row_order: int, *, page_order: int = 0) -> dict[str, object]:
    return {
        "page": "display" if page_order == 0 else "performance",
        "page_order": page_order,
        "row_order": row_order,
        "stable_id": stable_id,
        "widget": "choice",
        "value_type": "enum",
        "owner": "host",
        "scope": "profile",
        "lifecycle": "HotApply",
        "capability_predicate": "always",
        "dependencies": ["display.fullscreen"] if stable_id == "display.window_size" else [],
        "requested_effective_presentation": "requested_and_effective",
        "help_key": f"settings.{stable_id}.help",
        "localization_keys": [f"settings.{stable_id}.label"],
        "recovery_behavior": "schema_default",
        "acceptance_fixture": f"launcher.{stable_id}",
    }


def _fake_schema_binary(
    tmp_path: Path, payload: object, *, dump_flag: str = "--dump-census"
) -> Path:
    tmp_path.mkdir(parents=True, exist_ok=True)
    payload_file = tmp_path / "schema.json"
    payload_file.write_text(json.dumps(payload), encoding="utf-8")
    binary = tmp_path / "fake-setting-schema"
    binary.write_text(
        "#!/bin/sh\n"
        f"test \"$1\" = \"{dump_flag}\" || exit 2\n"
        f"exec {sys.executable} -c 'import pathlib,sys;sys.stdout.write(pathlib.Path(sys.argv[1]).read_text())' "
        f"'{payload_file}'\n",
        encoding="utf-8",
    )
    binary.chmod(0o755)
    return binary


def _run(binary: Path, output: Path, *extra: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(SCRIPT), "--schema-binary", str(binary), "--output", str(output), *extra],
        capture_output=True,
        text=True,
        timeout=10,
        env=dict(os.environ),
    )


def test_output_is_deterministic_ordered_tsv_without_machine_metadata(tmp_path: Path) -> None:
    payload = {
        "schema_version": 1,
        "rows": [
            _row("performance.preset", 0, page_order=1),
            _row("display.monitor", 1),
            _row("display.window_size", 0),
        ],
    }
    binary = _fake_schema_binary(tmp_path, payload)
    first = tmp_path / "first.tsv"
    second = tmp_path / "second.tsv"

    assert _run(binary, first).returncode == 0
    payload["rows"].reverse()
    binary = _fake_schema_binary(tmp_path / "second-fixture", payload)
    assert _run(binary, second).returncode == 0

    rendered = first.read_text(encoding="utf-8")
    assert rendered == second.read_text(encoding="utf-8")
    lines = rendered.splitlines()
    assert lines[0] == EXPECTED_HEADER
    assert [line.split("\t")[2] for line in lines[1:]] == [
        "display.window_size",
        "display.monitor",
        "performance.preset",
    ]
    assert str(tmp_path) not in rendered
    assert "timestamp" not in rendered.lower()


def test_list_cells_are_reversible_when_metadata_contains_commas(tmp_path: Path) -> None:
    row = _row("display.window_size", 0)
    row["dependencies"] = ["display.mode: when unset, select windowed"]
    binary = _fake_schema_binary(
        tmp_path, {"schema_version": 1, "rows": [row]}
    )
    output = tmp_path / "census.tsv"

    assert _run(binary, output).returncode == 0
    cells = output.read_text(encoding="utf-8").splitlines()[1].split("\t")
    assert json.loads(cells[9]) == row["dependencies"]


def test_product_scope_uses_distinct_dump_contract(tmp_path: Path) -> None:
    binary = _fake_schema_binary(
        tmp_path,
        {"schema_version": 1, "rows": [_row("controls.rumble", 1, page_order=50)]},
        dump_flag="--dump-product-census",
    )
    output = tmp_path / "product-settings.tsv"

    result = _run(binary, output, "--scope", "product")
    assert result.returncode == 0
    assert "controls.rumble" in output.read_text(encoding="utf-8")


def test_check_accepts_current_output_and_rejects_mismatch_without_writing(tmp_path: Path) -> None:
    binary = _fake_schema_binary(
        tmp_path, {"schema_version": 1, "rows": [_row("display.window_size", 0)]}
    )
    output = tmp_path / "census.tsv"
    assert _run(binary, output).returncode == 0
    assert _run(binary, output, "--check").returncode == 0

    output.write_text("stale\n", encoding="utf-8")
    result = _run(binary, output, "--check")
    assert result.returncode == 1
    assert "census is stale" in result.stderr
    assert output.read_text(encoding="utf-8") == "stale\n"


def test_incomplete_schema_dump_is_refused(tmp_path: Path) -> None:
    row = _row("display.window_size", 0)
    del row["acceptance_fixture"]
    binary = _fake_schema_binary(tmp_path, {"schema_version": 1, "rows": [row]})
    output = tmp_path / "census.tsv"

    result = _run(binary, output)
    assert result.returncode == 1
    assert "missing fields: acceptance_fixture" in result.stderr
    assert not output.exists()
