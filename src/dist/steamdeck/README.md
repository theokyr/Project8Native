# Steam Deck shortcut

One desktop entry, **Project 8 Native**, so the port can be added to Steam as a non-Steam
game and played in Game Mode. It opens the launcher (disc setup on first run, then Play).

Run **`install.sh`**, which ships at the root of the release archive
(`Project8Native-<version>-linux-x86_64.tar.zst`), from wherever you unpacked it, in Desktop Mode:

```sh
cd ~/Downloads/Project8Native-1.0.0-linux-x86_64
./install.sh               # install, or update to this version
./install.sh --rollback    # back to the previous version (again: forward)
./install.sh --uninstall   # remove the program; data is kept
```

It installs to `~/.local/opt/thps-p8/<version>/`, points `current` at it, keeps the
previous version, removes older versions it installed itself (a folder named as a release version
whose `.p8n-installed` marker names that version; never `current`, the rollback target, `bin/`,
`game/`, or a copy under another name such as a bench stage), and writes the entry below (an older
"(Launcher)" entry is removed). Then in
Steam: **Games > Add a Non-Steam Game to My Library**. Updates are Desktop Mode only.

| entry | runs |
|---|---|
| Project 8 Native | the launcher: disc setup, settings, Play |

`thps-p8-run game` (straight into the game, no launcher window) still works for scripts but is not
advertised. It does not carry its own flags: it asks the launcher binary for the argv
(`thps_p8_gui --print-launch-argv`), so it starts the game exactly as the launcher's Play button
would from the same saved settings. If that cannot be built, or the graphics are not prepared (or are
stale after an update, supervisor exit 78), it opens the launcher instead.

`install-deck.sh` is the **developer** path: it installs only the wrapper and entries over a
program tree already in the install root (`install.sh` never touches such trees).

## AppImage

`Project8Native-<version>-linux-x86_64.AppImage` (recommended on SteamOS) holds the archive's program
files in one file (`tools/make_appimage.py`, `../appimage/`). Its `AppRun` runs this wrapper against the
read-only mount (`THPS_P8_PROGRAM_DIR`): no `config/`, `logs/` or `game` links are made there; the
launcher gets `--install-metadata-root=<user data>` and `--disc-search-dir=<folder holding the
.AppImage>`, whose disc images the first run offers. The game logs to the user-data `logs/` folder
(`THPS_P8_LOG_DIR`). Disc copy and data are shared with an installed copy. Nothing is installed and there is no update check: replace the file at the same path to update,
or keep each version as its own file; nothing assumes one path.
`Project8Native.AppImage game` is `thps-p8-run game`.

## What the wrapper is for

A `.desktop` `Exec` line does no shell expansion - no `$HOME`, no environment
assignments, no `cd` - and this launch needs all three:

- `LD_LIBRARY_PATH` must include the install directory; `librexruntime` is not
  on the loader path.
- The working directory must be the install directory, because the Xenos GPU
  plugin is `dlopen`'d from the executable's own directory and nowhere else.
  Without it the game boots, opens a window, runs, and draws nothing.
- It starts **gamescope only when not already inside one**. Game Mode provides
  one; Desktop Mode does not, and the bundled SDL3 is built without an X11
  backend, so on KWin it otherwise exits with `x11 not available`. It is also
  the configuration the Deck measurements were taken under, so what you play
  is what was benchmarked.

## Where your data lives

| what | where |
|---|---|
| programs | `~/.local/opt/thps-p8/<version>/` (replaced by every update) |
| disc copy | `~/.local/opt/thps-p8/game/` (shared by all versions) |
| settings, profiles, saves, logs, caches | `${XDG_DATA_HOME:-~/.local/share}/project8native/` |

`config/` and `logs/` inside the install are re-linked to the user-data folder on **every**
launch. On the first launch the wrapper copies an old `~/.local/opt/thps-p8/userdata/` into the
new folder (copy-only, guarded by `.adopted-install-userdata-v1`, existing files win, the original is
never modified); the launcher adopts the legacy `~/.local/share/thps_p8` itself. A directory with
content in it is never moved or deleted. A dev install that already has `~/.local/opt/thps-p8/cache`
keeps using it. Uninstall leaves all of this.

## Environment overrides

| variable | effect |
|---|---|
| `THPS_P8_GAMESCOPE=0` / `=1` | force direct launch / force the wrapper |
| `THPS_P8_ROOT` | install root (default `~/.local/opt/thps-p8`) |
| `THPS_P8_USER_DATA` | user-data root (default `~/.local/share/project8native`); also disables the one-time adoption |
| `THPS_P8_PROGRAM_DIR` | a read-only program folder to run instead of `current` (set by the AppImage's `AppRun`) |
| `THPS_P8_DISC_SEARCH_DIR` | one more folder the launcher's first run looks in for a disc image (`AppRun`: the AppImage's folder) |

Display and performance options are launcher settings now (Settings > Display, Graphics); the
wrapper no longer carries its own copy of them.

A brief stale image when entering an area is a **known** issue: a frame whose draw touches a
not-yet-compiled shader is dropped whole rather than presented, and the log says so - `Skipped N
Vulkan frame presentations ... the display is showing a stale image`.
