#!/usr/bin/env python3
"""Parity of thps_p8_translate against the Python tools (dev-time test; the product never runs Python).

1. Program generator: bound_vertex_programs.py writes the 6,062 bound vertex programs, the 12,959 partial-declaration bindings and
   673 pixel programs as dump files and a bound-index.json / partial-index.json; `thps_p8_translate --emit-corpus` must write every one of them byte-for-byte under the same name (the name is the
   XXH3-64 of the big-endian words, so this is hash-equality) and no bound hash may be missing from the index or extra.
2. Full run: translate the recipe at 1, 3 and 4 workers into empty directories; the sha256 manifests must be equal to each other and,
   with --oracle-manifest (native_pair_oracle.py --manifest), to the oracle's.

    test_parity.py --game-data DATA_DIR --tmp DIR [--oracle-manifest M.tsv] [--binary PATH]
"""
import argparse
import filecmp
import json
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
RECOMP = HERE.parents[2]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-data", type=pathlib.Path, required=True)
    ap.add_argument("--tmp", type=pathlib.Path, required=True, help="scratch directory (created; must not exist)")
    ap.add_argument("--oracle-manifest", type=pathlib.Path)
    ap.add_argument("--binary", type=pathlib.Path, default=RECOMP / "tmp/thps-p8-translate/thps_p8_translate")
    ap.add_argument("--recipe", type=pathlib.Path, default=RECOMP / "config/native-pair-recipe-v1.tsv")
    args = ap.parse_args()
    args.tmp.mkdir(parents=True)
    lib = args.game_data / "FXFILES/MaterialLibrary.bin.xen"
    py, cpp = args.tmp / "py", args.tmp / "cpp"
    subprocess.run([sys.executable, str(RECOMP / "tools/bound_vertex_programs.py"), "--library", str(lib), "--output", str(py)],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run([str(args.binary), "--game-data", str(args.game_data), "--emit-corpus", str(cpp)], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    index = json.loads((py / "bound-index.json").read_text())
    expected = sorted(p.name for p in py.glob("shader_*"))
    bad = [n for n in expected if not (cpp / n).exists() or not filecmp.cmp(py / n, cpp / n, shallow=False)]
    bound_cpp = {p.name[7:23] for p in cpp.glob("shader_*.vert")}
    print(f"generator: {len(index)} bound programs in the Python index, {len(expected)} files compared, {len(bad)} differ; "
          f"bound hashes missing from C++ output: {len(set(index) - bound_cpp)}")
    ok = not bad and not (set(index) - bound_cpp)
    manifests = []
    for workers in (1, 3, 4):
        out = args.tmp / f"run-w{workers}"
        manifest = args.tmp / f"m-w{workers}.tsv"
        r = subprocess.run([str(args.binary), "--game-data", str(args.game_data), "--recipe", str(args.recipe), "--output", str(out),
                            "--manifest", str(manifest), "--workers", str(workers)], capture_output=True, text=True)
        print(f"run --workers {workers}: exit {r.returncode}; {[l for l in r.stdout.splitlines() if l.startswith('result')]}")
        ok &= r.returncode == 0
        manifests.append(manifest.read_bytes())
        shutil.rmtree(out)
    print("manifests equal across worker counts:", len(set(manifests)) == 1)
    ok &= len(set(manifests)) == 1
    if args.oracle_manifest:
        same = manifests[0] == args.oracle_manifest.read_bytes()
        print("manifest equals the Python oracle's:", same)
        ok &= same
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
