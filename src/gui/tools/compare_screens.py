#!/usr/bin/env python3
"""Per-pixel screenshot comparison with a tolerance, for the launcher goldens.

  compare_screens.py ACTUAL.png GOLDEN.png [--channel-tolerance N]
                     [--max-diff-fraction F] [--diff-dir DIR]

A pixel differs when any channel differs by more than --channel-tolerance
(default 8 of 255). The comparison fails when the fraction of differing pixels
exceeds --max-diff-fraction (default 0.0005) or the sizes differ. On failure a
diff image (golden | actual | differing pixels in red) is written under
--diff-dir, default ~/.cache/project8-native/tmp/screen-diffs/. Exit 0 =
match, 1 = mismatch, 2 = usage/IO error.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

DEFAULT_DIFF_DIR = Path.home() / '.cache' / 'project8-native' / 'tmp' / 'screen-diffs'


def compare(actual: Path, golden: Path, channel_tolerance: int = 8,
            max_diff_fraction: float = 0.0005, diff_dir: Path | None = None) -> dict:
    import numpy as np
    from PIL import Image

    a = np.asarray(Image.open(actual).convert('RGB'), dtype=np.int16)
    g = np.asarray(Image.open(golden).convert('RGB'), dtype=np.int16)
    if a.shape != g.shape:
        return dict(ok=False, reason=f'size mismatch {a.shape[1]}x{a.shape[0]} vs '
                    f'golden {g.shape[1]}x{g.shape[0]}', fraction=1.0, diff_image=None)
    differs = (np.abs(a - g) > channel_tolerance).any(axis=2)
    fraction = float(differs.mean())
    ok = fraction <= max_diff_fraction
    diff_image = None
    if not ok:
        out_dir = Path(diff_dir or DEFAULT_DIFF_DIR)
        out_dir.mkdir(parents=True, exist_ok=True)
        marked = a.astype(np.uint8).copy()
        marked[differs] = (255, 0, 0)
        panel = np.concatenate([g.astype(np.uint8), a.astype(np.uint8), marked], axis=1)
        diff_image = out_dir / (Path(golden).stem + '.diff.png')
        Image.fromarray(panel).save(diff_image)
    return dict(ok=ok, reason=None if ok else f'{fraction:.4%} of pixels differ',
                fraction=fraction, diff_image=diff_image)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('actual', type=Path)
    parser.add_argument('golden', type=Path)
    parser.add_argument('--channel-tolerance', type=int, default=8)
    parser.add_argument('--max-diff-fraction', type=float, default=0.0005)
    parser.add_argument('--diff-dir', type=Path, default=None)
    args = parser.parse_args(argv)
    try:
        result = compare(args.actual, args.golden, args.channel_tolerance,
                         args.max_diff_fraction, args.diff_dir)
    except Exception as error:  # unreadable or missing image
        print(f'compare_screens: {error}', file=sys.stderr)
        return 2
    if result['ok']:
        print(f"match ({result['fraction']:.4%} differing)")
        return 0
    print(f"MISMATCH: {result['reason']}"
          + (f"; diff: {result['diff_image']}" if result['diff_image'] else ''))
    return 1


if __name__ == '__main__':
    raise SystemExit(main())
