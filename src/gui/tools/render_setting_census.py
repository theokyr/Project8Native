#!/usr/bin/env python3
"""Render a checked-in census exported by the typed setting schema.

The schema test binary is the authority. This tool keeps the exhaustive product
census distinct from its strict launcher-owned subset; it does not scrape RML
or maintain a second, hand-written list of settings.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path
from typing import NoReturn


SETTINGS_DIR = Path(__file__).resolve().parents[1] / "settings"
DEFAULT_OUTPUTS = {
    "launcher": SETTINGS_DIR / "current-launcher-rows.tsv",
    "product": SETTINGS_DIR / "product-settings.tsv",
}
DUMP_FLAGS = {
    "launcher": "--dump-census",
    "product": "--dump-product-census",
}
SCHEMA_DUMP_VERSION = 1
OUTPUT_COLUMNS = (
    "page",
    "row_order",
    "stable_id",
    "widget",
    "value_type",
    "owner",
    "scope",
    "lifecycle",
    "capability_predicate",
    "dependencies",
    "requested_effective_presentation",
    "help_key",
    "localization_keys",
    "recovery_behavior",
    "acceptance_fixture",
)
REQUIRED_DUMP_FIELDS = frozenset(OUTPUT_COLUMNS) | {"page_order"}


class CensusError(Exception):
    """A schema dump cannot safely be represented as the checked-in census."""


def _fail(message: str) -> NoReturn:
    raise CensusError(message)


def _clean_scalar(value: object, field: str, row_index: int) -> str:
    if not isinstance(value, str):
        _fail(f"row {row_index}: {field} must be a string")
    if not value:
        _fail(f"row {row_index}: {field} must not be empty")
    if any(character in value for character in "\t\r\n"):
        _fail(f"row {row_index}: {field} contains a TSV control character")
    return value


def _clean_list(value: object, field: str, row_index: int) -> str:
    if not isinstance(value, list):
        _fail(f"row {row_index}: {field} must be an array of strings")
    items = [_clean_scalar(item, field, row_index) for item in value]
    if len(items) != len(set(items)):
        _fail(f"row {row_index}: {field} contains duplicates")
    # List order is semantic schema order. Keep the cell mechanically
    # reversible as compact JSON; prose dependencies legitimately contain
    # commas, so a comma-joined mini-format would reject valid metadata.
    return json.dumps(items, ensure_ascii=False, separators=(",", ":"))


def render_census(payload: object) -> str:
    if not isinstance(payload, dict):
        _fail("schema dump root must be an object")
    if payload.get("schema_version") != SCHEMA_DUMP_VERSION:
        _fail(
            f"unsupported schema dump version {payload.get('schema_version')!r}; "
            f"expected {SCHEMA_DUMP_VERSION}"
        )
    rows = payload.get("rows")
    if not isinstance(rows, list):
        _fail("schema dump rows must be an array")
    if not rows:
        _fail("schema dump contains no launcher rows")

    normalized: list[tuple[int, int, str, list[str]]] = []
    stable_ids: set[str] = set()
    positions: set[tuple[int, int]] = set()
    page_names: dict[int, str] = {}
    for index, row in enumerate(rows):
        if not isinstance(row, dict):
            _fail(f"row {index}: expected an object")
        missing = REQUIRED_DUMP_FIELDS - row.keys()
        if missing:
            _fail(f"row {index}: missing fields: {', '.join(sorted(missing))}")

        page_order = row["page_order"]
        row_order = row["row_order"]
        if not isinstance(page_order, int) or isinstance(page_order, bool) or page_order < 0:
            _fail(f"row {index}: page_order must be a non-negative integer")
        if not isinstance(row_order, int) or isinstance(row_order, bool) or row_order < 0:
            _fail(f"row {index}: row_order must be a non-negative integer")

        page = _clean_scalar(row["page"], "page", index)
        prior_page = page_names.setdefault(page_order, page)
        if prior_page != page:
            _fail(f"row {index}: page_order {page_order} names both {prior_page!r} and {page!r}")
        position = (page_order, row_order)
        if position in positions:
            _fail(f"row {index}: duplicate page/row order {position}")
        positions.add(position)

        stable_id = _clean_scalar(row["stable_id"], "stable_id", index)
        if stable_id in stable_ids:
            _fail(f"row {index}: duplicate stable_id {stable_id!r}")
        stable_ids.add(stable_id)

        values: list[str] = []
        for column in OUTPUT_COLUMNS:
            if column == "row_order":
                values.append(str(row_order))
            elif column in {"dependencies", "localization_keys"}:
                values.append(_clean_list(row[column], column, index))
            else:
                values.append(_clean_scalar(row[column], column, index))
        normalized.append((page_order, row_order, stable_id, values))

    normalized.sort(key=lambda item: item[:3])
    lines = ["\t".join(OUTPUT_COLUMNS)]
    lines.extend("\t".join(item[3]) for item in normalized)
    return "\n".join(lines) + "\n"


def load_schema_dump(binary: Path, dump_flag: str) -> object:
    try:
        result = subprocess.run(
            [str(binary), dump_flag],
            check=False,
            capture_output=True,
            text=True,
            timeout=30,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        _fail(f"could not run schema binary: {error}")
    if result.returncode != 0:
        detail = result.stderr.strip() or "no stderr"
        _fail(f"schema binary exited {result.returncode}: {detail}")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        _fail(f"schema binary stdout is not one JSON document: {error}")


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--schema-binary",
        required=True,
        type=Path,
        help="path to thps_p8_gui_setting_schema_test",
    )
    parser.add_argument(
        "--scope", choices=tuple(DEFAULT_OUTPUTS), default="launcher",
        help="render the strict launcher subset or exhaustive admitted product schema",
    )
    parser.add_argument("--output", type=Path)
    parser.add_argument(
        "--check",
        action="store_true",
        help="fail if the output is absent or differs; do not write it",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    output = args.output or DEFAULT_OUTPUTS[args.scope]
    try:
        rendered = render_census(
            load_schema_dump(args.schema_binary, DUMP_FLAGS[args.scope])
        )
        if args.check:
            try:
                current = output.read_text(encoding="utf-8")
            except OSError as error:
                _fail(f"cannot read census {output}: {error}")
            if current != rendered:
                _fail(f"census is stale: regenerate {output}")
            return 0

        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(rendered, encoding="utf-8", newline="")
        return 0
    except CensusError as error:
        print(f"setting census: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
