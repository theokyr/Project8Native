# Contributing to Project8Native

## The one rule

**No game content, ever.** Not assets, not audio, not video, not textures, not
`default.xex`, not a disc image, not decrypted intermediates, not platform keys,
and not the translation units the recompiler generates from a dump.

`tools/check_no_game_content.sh` checks this, and a pull request that trips it
will not be merged. If you are unsure whether a file counts, it counts.

Do not open issues or discussions asking where to obtain the game. They will be
closed without an answer.

## What is useful

**Bug reports from the beta.** Steam Deck or desktop Linux, with the launcher's
support report attached. [docs/REPORTING.md](docs/REPORTING.md) says how to
make one and what else to include.

**Hardware we have not tested.** AMD and Intel desktop GPUs, other
distributions, and the Steam Deck OLED. "It worked" is as useful as a crash.

**A hash from another release.** Only the 2006 World v1.0 disc is accepted
today. If you own the Japanese, Korean or demo disc, the SHA-256 and size of
its `default.xex` are enough for us to look at adding it. Do not send the file.

**Windows and macOS reports.** Reports from other PCs and Macs are welcome,
working or not. Use the Windows or bug report template.

**Fixes.** See the open issues.

**Feature requests and questions.** These go in
[Discussions](https://github.com/theokyr/Project8Native/discussions), under
Ideas and Q&A. Issues are for bugs and accepted work.

## Where your change lands

`src/` is synchronised from the project's development
tree. Pull requests against them are welcome and get read the same way as any
other — but they may be applied as a patch and arrive in the next release,
rather than appearing as your commit in this history. You will be credited in
the change that carries them.

Everything else is edited here directly: the README, `docs/`, `tools/`,
`.github/` and the licence files. A pull request against those is merged
normally.

If you are fixing something and are not sure which half it is in: send it
anyway. Sorting that out is not your job.

## Before you send a pull request

```sh
cmake -S src/gui -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/launcher
ctest --test-dir build/launcher --output-on-failure
tools/check_no_game_content.sh
```

If your change adds, upgrades or removes a third-party dependency, regenerate
`NOTICE`:

```sh
tools/make_notice.py --sdk /path/to/rexglue-sdk > NOTICE
```

## Things worth knowing about this codebase

**Headless testing cannot verify the launcher's UI.** There is no window manager
in CI, so nothing delivers focus and synthetic input never reaches a control. CI
proves the documents parse and the code paths run. Anything input-driven needs a
human with a controller before it is called done — this has caught real defects
that a full headless pass reported as green.

**Settings render to argv by omission, not by empty values.** An unset setting
emits no flag at all, never `--flag=`, because an empty value is consumed as the
next argument and silently shifts the whole command line. `src/gui/tests/`
holds that rule; do not route around it.

**The dump table is shared.** `src/common/supported_dumps.h` is used by both the
launcher's identity check and the game's own gate. Do not copy it — two copies
means one of them is untested.

**The game's host code and the launcher are separate builds on purpose.** The
launcher links no part of the SDK, so it still builds when the game does not.
Keep it that way.

## Style

Match the file you are editing. Comments explain why something is the way it is,
particularly when the obvious approach was tried and failed; they do not narrate
what the code does.
