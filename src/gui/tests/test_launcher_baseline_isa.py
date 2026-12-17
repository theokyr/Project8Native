"""The launcher runs on any x86-64: it is where a CPU without AVX2 is told so (cpu_support.h), so it must not
contain an AVX instruction itself. objdump over every built thps_p8_gui (out/ the test build, out-portable/ the
shipped one): no VEX/EVEX mnemonic, no ymm/zmm register."""
from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

import pytest

GUI = Path(__file__).resolve().parents[1]
BINARIES = [GUI / 'out' / 'thps_p8_gui', GUI / 'out-portable' / 'thps_p8_gui']
# objdump -d --no-show-raw-insn: "  addr:\tmnemonic operands". AT&T VEX forms all start with v (vmovdqu, vpxor,
# vzeroupper, vfmadd...); a baseline mnemonic starting with v does not exist except verr/verw.
AVX = re.compile(r'^\s*[0-9a-f]+:\s+(v(?!err|erw)[a-z0-9]+)\b|%[yz]mm\d', re.M)


@pytest.mark.parametrize('binary', BINARIES, ids=lambda p: p.parent.name)
def test_the_launcher_has_no_avx_instruction(binary: Path):
    if not binary.exists():
        pytest.skip(f'not built: {binary}')
    if not shutil.which('objdump'):
        pytest.skip('no objdump')
    listing = subprocess.run(['objdump', '-d', '--no-show-raw-insn', str(binary)], capture_output=True, text=True,
                             check=True).stdout
    hits = [m.group(0).strip() for m in AVX.finditer(listing)][:10]
    assert not hits, f'{binary} uses AVX: {hits}'
