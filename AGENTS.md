# Instructions for AI coding agents

This file is for AI coding agents (and the people driving them) who want to
contribute to Project8Native. Read all of it before changing anything. Human
contributors: the same rules apply; [CONTRIBUTING.md](CONTRIBUTING.md) is the
shorter version.

## What this repository is

Project8Native is a native port of Tony Hawk's Project 8 (Xbox 360, 2006) for
the Steam Deck, Linux, Windows and macOS, built by static recompilation: the
game's PowerPC code is translated to C++ ahead of time and compiled into a
native program. The release candidates so far are Linux builds; Windows and
macOS builds come with the beta. Players
supply the game from their own retail disc; this repository and its releases
contain none of it.

The repository has one goal: make it easy for someone who owns the game to end
up with a ready-to-play build. It is not a research dump.

## Layout

```
src/gui/         the launcher. Links no part of the SDK; builds anywhere, needs no game.
src/identify/    disc identity and extraction. Links the SDK; does what the launcher must not.
src/build/       the game's host code. Needs the SDK and sources generated from the player's own default.xex.
src/common/      shared by the identity worker and the game's startup gate (supported_dumps.h).
src/config/      recompiler configuration: addresses, sizes, names. Facts about a binary, not the binary.
src/tools/       the shader translators behind Prepare graphics.
src/dist/        the Steam Deck / Linux installer.
tools/           release checks, NOTICE generation, CI helpers.
tools/           release gates, NOTICE generation, packaging, CI helpers.
docs/            player and contributor documentation.
.github/         CI and issue/PR templates.
```

`src/` is synchronised from the project's
development tree. A pull request against them may be applied as a patch and
arrive in the next release rather than merged as your commit; it is credited
either way. Everything else (README, `docs/`, `tools/`, `.github/`, licence
files) is edited here and merged normally.

## Build and test from this tree

The launcher is the part you can build and test without the game:

```sh
cmake -S src/gui -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/launcher
ctest --test-dir build/launcher --output-on-failure
```

Dependencies: CMake 3.24+, Ninja, a C++20 compiler, SDL3, SDL3_image,
FreeType (RmlUi is fetched by CMake). CI also loads every launcher UI document
headless and fails on any parse diagnostic:

```sh
THPS_P8_GUI_STRICT=1 THPS_P8_GUI_EXIT_AFTER_LOAD=1 xvfb-run -a ./build/launcher/thps_p8_gui
```

The disc worker and the game need the patched ReXGlue SDK, and the game needs
sources generated from a `default.xex` you own. You will normally not have
those; say so instead of claiming a game build passed. Details:
[docs/BUILDING.md](docs/BUILDING.md).

## The rule that overrides everything: no game content

Never add, generate into the tree, paste into an issue, or propose:

- game assets of any kind: textures, models, audio, video, fonts or text from the game;
- disc images, `default.xex`, or any file extracted from a disc;
- decrypted intermediates, platform keys, or anything that unlocks retail content;
- sources the recompiler generates from `default.xex` (`src/generated/`, `src/config/generated/`, `*.local.toml`);
- shaders translated from the game, cooked pipeline caches, or any other file
  derived from the player's disc;
- in-game screenshots, unless the repository already ships that exact image.

Before proposing any change that adds or renames files, run:

```sh
tools/check_no_game_content.sh
```

It checks the actual file listing, not the ignore rules, and there is no
allowlist. Do not add one. If you are unsure whether something counts: it
counts.

Do not answer, or help anyone with, where to obtain the game.

## Licensing

- Source here is BSD 3-Clause ([LICENSE](LICENSE)). Third-party licences are in
  [NOTICE](NOTICE).
- **Adding, removing or upgrading a third-party dependency** means regenerating
  the base NOTICE (`tools/make_notice.py --sdk /path/to/rexglue-sdk > NOTICE`)
  and checking the result. Never drop a licence text from NOTICE.
- **FFmpeg and libmspack are LGPL-2.1 and statically linked.** Keep FFmpeg's
  LGPL configuration (`CONFIG_GPL 0`, `CONFIG_NONFREE 0`); a GPL build would
  relicense the whole binary. Keep [docs/RELINKING.md](docs/RELINKING.md) true:
  if you change how FFmpeg is pinned, built or linked, update it in the same
  change.
- **No shipped binary may link GPL code.** The SDK tree contains GNU binutils
  for the recompiler. Before a release, `tools/check_gpl_boundary.sh` runs on
  every shipped binary.
- **D3D12 stays off.** It compiles in an AMD-copyrighted file whose
  redistribution terms are unresolved. Vulkan is the only backend.
- Code generated from a player's `default.xex` is derived from Activision's and
  Neversoft's copyrighted work. The BSD licence does not cover it; it is never
  committed or distributed.

## Things that are the way they are on purpose

- **The launcher links no part of the SDK.** That keeps it buildable in CI and
  when the game does not build. Disc identity is answered by a separate binary.
  Do not merge them.
- **One dump table, two gates.** `src/common/supported_dumps.h` is used by the
  launcher's identity check and by the game's own startup gate. Never copy it.
- **Settings render to argv by omission.** An unset setting emits no flag at
  all, never `--flag=`; an empty value is consumed as the next argument and
  shifts the whole command line. `src/gui/tests/test_settings.cpp` holds
  this.
- **The dump gate has no override flag**, and must not get one.

## Verification, and its limit

Headless testing cannot verify the launcher's UI: with no window manager,
nothing delivers focus and synthetic input never reaches a control. CI proves
documents parse and code paths run, not that a player can reach a control. A
fully green headless pass once shipped three defects a person with a controller
found in minutes.

So:

- Anything input-driven is "implemented, unverified" until a human has driven
  it with a controller or a mouse. Say so in the PR, and add it to
  [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) if it ships that way.
- Never fake or edit a screenshot, and never present a headless run as
  evidence that a control works.
- Never treat a Wine or Proton result as evidence about Windows. Verify
  Windows and macOS changes on a real Windows PC or Mac.

## Performance numbers

Any frame rate, lost-frame, latency, memory or timing figure in code comments,
docs or a PR must state:

- the **version** it was measured on,
- the **device and conditions** (for example Steam Deck LCD, SteamOS Game
  Mode, 1280x800, stock power settings, Smooth (MAILBOX) pacing),
- what was measured (route or scene, run length, number of runs).

Quote measured values as measured. Do not round up, do not extrapolate from
another device, and do not quote a number nobody measured. "Near 60" is not
"60". Never suggest changing the Steam Deck's TDP, governor or clocks as a
performance fix; the port targets stock settings.

## Commits and pull requests

- Conventional prefixes: `feat:`, `fix:`, `docs:`, `refactor:`, `test:`,
  `build:`, `chore:`. One logical change per commit.
- Fill in the pull request template's checklist honestly. Leave a box
  unticked and explain rather than ticking something you did not do.
- Before proposing a change, run:
  ```sh
  tools/check_no_game_content.sh
  cmake --build build/launcher && ctest --test-dir build/launcher --output-on-failure
  ```
- Say plainly what you could not build or test (for example: "game not built,
  no `default.xex` available").
- Comments explain why, not what, especially when the obvious approach was
  tried and failed.
- Do not cite documents, plans, tickets or runs that are not in this
  repository. State the reasoning instead.

## Tone in player-facing text

No developer vocabulary reaches a player: no "sha256", no "XEX", no "shared
memory segment", no exit codes. Say what is wrong in terms of the disc and the
game, then what to do about it.

## Do not

- add game content of any kind (see above);
- commit generated sources, local manifests with absolute paths, or personal
  paths;
- weaken or bypass `tools/check_no_game_content.sh`, the dump gate, or the GPL
  boundary check;
- turn on D3D12 or a GPL FFmpeg configuration;
- claim a test, platform or performance result you did not observe;
- open issues or PRs asking for, or pointing to, game files.
