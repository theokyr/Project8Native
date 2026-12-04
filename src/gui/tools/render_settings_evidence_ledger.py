#!/usr/bin/env python3
"""Render/check the product-settings evidence ledger exported by its C++ test.

This artifact is intentionally separate from current-launcher-rows.tsv. A
TraceRequired family is a committed evidence gap, never an accepted setting.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path


DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "settings" / "product-settings-evidence.tsv"
VERSION = 1
COLUMNS = (
    "disposition", "page", "page_order", "row_order", "record_id",
    "accepted_stable_id", "candidate_stable_id", "evidence_id", "evidence_summary", "decision_rule",
    "required_fixture", "invalidation_conditions",
)


class LedgerError(Exception):
    pass


def _scalar(value: object, field: str, index: int, *, empty_ok: bool = False) -> str:
    if not isinstance(value, str) or (not value and not empty_ok):
        raise LedgerError(f"record {index}: {field} must be a string" + ("" if empty_ok else " and non-empty"))
    if any(char in value for char in "\t\r\n"):
        raise LedgerError(f"record {index}: {field} contains a TSV control character")
    return value


def render(payload: object) -> str:
    if not isinstance(payload, dict) or payload.get("ledger_version") != VERSION:
        raise LedgerError(f"unsupported settings evidence ledger version; expected {VERSION}")
    records = payload.get("records")
    if not isinstance(records, list) or not records:
        raise LedgerError("ledger records must be a non-empty array")

    normalized: list[tuple[int, int, int, str, list[str]]] = []
    seen: set[str] = set()
    proven_ids: list[str] = []
    candidate_ids: list[str] = []
    family_ids: list[str] = []
    for index, record in enumerate(records):
        if not isinstance(record, dict):
            raise LedgerError(f"record {index}: expected an object")
        missing = set(COLUMNS) - record.keys()
        if missing:
            raise LedgerError(f"record {index}: missing fields: {', '.join(sorted(missing))}")
        disposition = _scalar(record["disposition"], "disposition", index)
        if disposition not in {"Proven", "TraceRequired"}:
            raise LedgerError(f"record {index}: invalid disposition {disposition!r}")
        page_order, row_order = record["page_order"], record["row_order"]
        if any(not isinstance(value, int) or isinstance(value, bool) or value < 0
               for value in (page_order, row_order)):
            raise LedgerError(f"record {index}: orders must be non-negative integers")
        record_id = _scalar(record["record_id"], "record_id", index)
        if record_id in seen:
            raise LedgerError(f"record {index}: duplicate record_id {record_id!r}")
        seen.add(record_id)
        accepted = _scalar(record["accepted_stable_id"], "accepted_stable_id", index, empty_ok=True)
        candidate = _scalar(record["candidate_stable_id"], "candidate_stable_id", index, empty_ok=True)
        if disposition == "Proven":
            if not accepted or candidate or row_order == 0:
                raise LedgerError(f"record {index}: Proven requires an accepted concrete row")
            proven_ids.append(accepted)
        else:
            if accepted:
                raise LedgerError(f"record {index}: TraceRequired cannot claim an accepted ID")
            if candidate:
                if row_order == 0:
                    raise LedgerError(f"record {index}: stock candidate requires an observed row order")
                candidate_ids.append(candidate)
            else:
                if row_order != 0:
                    raise LedgerError(f"record {index}: product family must remain a family marker")
                family_ids.append(record_id)
        values: list[str] = []
        for column in COLUMNS:
            if column == "page_order": values.append(str(page_order))
            elif column == "row_order": values.append(str(row_order))
            elif column == "accepted_stable_id": values.append(accepted)
            elif column == "candidate_stable_id": values.append(candidate)
            else: values.append(_scalar(record[column], column, index))
        normalized.append((0 if disposition == "Proven" else 1, page_order, row_order, record_id, values))

    expected_proven = ["display.window_size", "display.monitor", "display.mode",
                       "display.output_fit", "internal.compatibility_sync",
                       "graphics.performance_preset", "graphics.frame_pacing",
                       "display.brightness", "hud.trick_string", "video.subtitles",
                       "controls.rumble", "controls.camera.invert_y",
                       "controls.gamepad_prompt_labels",
                       "launcher.ui_scale", "launcher.high_contrast", "launcher.reduce_motion",
                       "launcher.quick_start"]
    expected_families = ["family.gameplay", "family.display", "family.graphics",
                         "family.audio", "family.controls", "family.accessibility",
                         "family.language", "family.profiles", "family.mods",
                         "family.achievements", "family.about_updates_licenses"]
    expected_candidates = ["gameplay.blood", "hud.score",
                           "hud.compass", "hud.special_meter",
                           "hud.balance_meter", "network.names_scores",
                           "controls.camera.invert_x"]
    if proven_ids != expected_proven:
        raise LedgerError("Proven rows differ from the seventeen-row product schema")
    if family_ids != expected_families:
        raise LedgerError("TraceRequired product families differ from the committed page list")
    if candidate_ids != expected_candidates:
        raise LedgerError("TraceRequired stock candidates differ from the observed Xenon list")

    normalized.sort(key=lambda item: item[:4])
    return "\t".join(COLUMNS) + "\n" + "".join("\t".join(item[4]) + "\n" for item in normalized)


def load(binary: Path) -> object:
    try:
        result = subprocess.run([str(binary), "--dump-settings-evidence-ledger"],
                                capture_output=True, text=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise LedgerError(f"could not run ledger binary: {error}") from error
    if result.returncode:
        raise LedgerError(f"ledger binary exited {result.returncode}: {result.stderr.strip() or 'no stderr'}")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise LedgerError(f"ledger binary stdout is not one JSON document: {error}") from error


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ledger-binary", required=True, type=Path)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        rendered = render(load(args.ledger_binary))
        if args.check:
            if args.output.read_text(encoding="utf-8") != rendered:
                raise LedgerError(f"ledger is stale: regenerate {args.output}")
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(rendered, encoding="utf-8", newline="")
        return 0
    except (LedgerError, OSError) as error:
        print(f"settings evidence ledger: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
