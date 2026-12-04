#!/usr/bin/env python3
"""Render a few launcher screens offscreen (the layout gate's driver) and copy
the PNGs to one folder for a look, without touching the goldens.

  preview_screens.py OUT_DIR screen[@size[@presentation]] ...
  e.g. preview_screens.py ~/.cache/x play_ready settings_native@1280x720 shell@1280x800@s130hc

Needs a GUI built with THPS_P8_GUI_TEST_HOOKS (`make gui`). Prints each
case's layout-rule violations (min_text / min_target / contrast) if any.
"""
from __future__ import annotations

import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
import layout_gate_driver as driver  # noqa: E402


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    out = Path(argv[0]).expanduser()
    out.mkdir(parents=True, exist_ok=True)
    rc = 0
    for item in argv[1:]:
        parts = item.split('@')
        screen = parts[0]
        size = parts[1] if len(parts) > 1 else '1280x800'
        pres = parts[2] if len(parts) > 2 else None
        result = driver.run_screen(screen, size, None, None, pres)
        if not result['shot'].exists():
            print(f'{item}: no screenshot (rc={result["returncode"]})\n{result["stderr"][-600:]}')
            rc = 1
            continue
        dest = out / f'{result["tag"]}.png'
        shutil.copy2(result['shot'], dest)
        print(f'{item}: {dest}')
        if result['stderr'].strip():
            print('  stderr: ' + result['stderr'].strip()[-400:])
    return rc


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
