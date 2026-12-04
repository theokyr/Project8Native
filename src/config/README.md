# Recompiler configuration

This directory contains the committed, reviewable input to ReXGlue codegen.
It records guest addresses, sizes, names, and register-localisation choices;
it contains no executable or generated game code.

## Files

- `thps_p8_manifest.toml` is the distributable template for the supported 2006
  retail disc build. It includes the code spans and forced function starts the
  recompiler needs.
- `*.local.toml` files are local renders with absolute paths. They are ignored
  and must never be published.
- `generated/` is codegen output. It is a mechanical translation of the game
  executable and is ignored under the same rule as extracted disc content.

The manifest deliberately contains `REPLACE_ME` path values. Copy or render it
to a `.local.toml` file, replace those values with paths to your own extracted
`default.xex` and output directory, then run ReXGlue codegen against the local
copy. Do not put personal paths into the committed template.

## Known image values

| Property | Value |
| --- | --- |
| Image base | `0x82000000` |
| Image size | `0x00A80000` |
| Code base | `0x82090000` |
| Code size | `0x0063D284` |
| Entry point | `0x823AC158` |

The forced entries carry their discovery method in the manifest. Do not add an
address copied from another project without re-deriving it against the
supported executable. A wrong forced start can compile cleanly and fail much
later at runtime.

## Rules

- Keep absolute paths and source material out of committed files.
- Keep generated translation units out of git and release source archives.
- Preserve the manifest schema and `[entrypoint.functions]` nesting used by the
  pinned SDK; older flat configuration examples are incompatible.
- Treat register-localisation flags as correctness-sensitive. Leave a group
  off unless it has passed boot, gameplay, and save/load checks.

## native-pair-recipe-v1.tsv / .json

The first-launch translation recipe (plan `docs/plans/2026-11-16-first-launch-translation.md`; owner decision P1: hash-only facts).
Tab-separated, one header line `vertex_hash<TAB>pixel_hash<TAB>param_gen`, then one row per (vertex, pixel) pair, sorted:
`vertex_hash` and `pixel_hash` are lowercase 16-hex XXH3-64 program names (the runtime's `GuestHash` of the big-endian words; pixel
`0000000000000000` = depth-only draw, no pixel program); `param_gen` is the pixel stage's ps_param_gen register as an int, `-1` = none
(only pixel `871053c761f556b8`, the fog, uses it: register 2, 27 rows). No microcode, SPIR-V or disc bytes. `recipe.json`
(`native-pair-recipe-v1.json`) carries schema, row count, sha256 of the TSV, distinct counts and the source set. Regenerate/verify with
`recomp/tools/export_pair_recipe.py --source <translations dir> [--source <stage dir>] --write ... --meta ...`; consume with
`recomp/tools/native_pair_oracle.py`.
