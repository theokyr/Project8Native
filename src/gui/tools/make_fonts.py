#!/usr/bin/env python3
"""Instance the launcher's static fonts (direction A "Crimson Night") from the
OFL variable masters.

RmlUi's font engine wants one static TTF per weight (no woff2, and the variable
path would register a single default instance), so the shipped faces are pinned
instances cut by fontTools:

  Inter-Regular.ttf          Inter          wght 400, opsz 14  (body, caption)
  Inter-SemiBold.ttf         Inter          wght 600, opsz 14  (label, button)
  SpaceGrotesk-SemiBold.ttf  Space Grotesk  wght 600            (heading)
  SpaceGrotesk-Bold.ttf      Space Grotesk  wght 700            (display, title)

opsz 14 is Inter's text cut: the launcher's text sizes are 18-22 dp, where the
wider spacing of the text cut reads best on a 7-inch panel.

  make_fonts.py [--source DIR] [--out DIR]   (default source: the system's
  ttf-google-fonts-typewolf package; default out: assets/ui/fonts)

Prints the sha256 of each master and output so the provenance in
assets/ui/fonts/OFL-NOTICE.txt can be checked. Needs fontTools.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

HERE = Path(__file__).resolve().parent
DEFAULT_SOURCE = Path('/usr/share/fonts/TTF/ttf-google-fonts-typewolf')
DEFAULT_OUT = HERE.parent / 'assets' / 'ui' / 'fonts'

# (output file, master, axis location, family, subfamily, weight class)
FACES = (
    ('Inter-Regular.ttf', 'Inter[opsz,wght].ttf', {'wght': 400, 'opsz': 14}, 'Inter', 'Regular', 400),
    ('Inter-SemiBold.ttf', 'Inter[opsz,wght].ttf', {'wght': 600, 'opsz': 14}, 'Inter', 'SemiBold', 600),
    ('SpaceGrotesk-SemiBold.ttf', 'SpaceGrotesk[wght].ttf', {'wght': 600}, 'Space Grotesk', 'SemiBold', 600),
    ('SpaceGrotesk-Bold.ttf', 'SpaceGrotesk[wght].ttf', {'wght': 700}, 'Space Grotesk', 'Bold', 700),
)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def set_names(font: TTFont, family: str, sub: str) -> None:
    """Plain RIBBI-style naming: FreeType (and so RmlUi) reads the family from
    name ID 16 when present, else ID 1; both must say the bare family."""
    name = font['name']
    ps = f"{family.replace(' ', '')}-{sub}"
    for rec in list(name.names):
        if rec.nameID in (1, 2, 3, 4, 6, 16, 17, 21, 22, 25) or rec.nameID >= 256:
            name.removeNames(nameID=rec.nameID)
    legacy_sub = 'Bold' if sub == 'Bold' else 'Regular'
    legacy_family = family if sub in ('Regular', 'Bold') else f'{family} {sub}'
    for nid, value in ((1, legacy_family), (2, legacy_sub), (3, f'{ps};instanced'),
                       (4, f'{family} {sub}'), (6, ps), (16, family), (17, sub)):
        name.setName(value, nid, 3, 1, 0x409)
    if 'fvar' in font or 'STAT' in font:
        for tag in ('STAT',):
            if tag in font:
                del font[tag]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--source', type=Path, default=DEFAULT_SOURCE)
    ap.add_argument('--out', type=Path, default=DEFAULT_OUT)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    for out_name, master_name, loc, family, sub, weight in FACES:
        master = args.source / master_name
        font = TTFont(master)
        stamp = font['head'].modified
        inst = instancer.instantiateVariableFont(font, loc)
        set_names(inst, family, sub)
        inst['OS/2'].usWeightClass = weight
        # fsSelection: bit 0 italic, bit 5 bold, bit 6 regular.
        sel = inst['OS/2'].fsSelection & ~0b1100001
        inst['OS/2'].fsSelection = sel | (1 << 5 if sub == 'Bold' else (1 << 6 if sub == 'Regular' else 0))
        inst['head'].macStyle = 1 if sub == 'Bold' else 0
        # Reproducible bytes: keep the master's timestamp instead of 'now'.
        inst['head'].modified = stamp
        inst.recalcTimestamp = False
        out = args.out / out_name
        inst.save(out)
        print(f'{out_name}: {out.stat().st_size} bytes sha256 {sha256(out)}'
              f'  <- {master_name} {loc} (master sha256 {sha256(master)})')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
