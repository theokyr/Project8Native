<p align="center">
  <img src="docs/images/project8native-mark.svg" alt="Project8Native mark" width="112">
</p>

<h1 align="center">Project8Native</h1>

<p align="center">
  A native PC, Mac and Steam Deck port of <b>Tony Hawk's Project 8</b> (Xbox 360, 2006), built by static recompilation.<br>
  You need your own copy of the game.
</p>

Not an emulator: the game's PowerPC code is translated to C++ ahead of time and
compiled into a native program, and graphics are drawn by a native Vulkan
renderer.

**No game assets are included.** The launcher reads a disc image made from your
own retail disc, checks it, and copies the game data from it. Requests for game
files are closed without an answer.

## Requirements

- **Tony Hawk's Project 8 for Xbox 360** (World/USA-Europe v1.0) as an `.iso`
  made from your disc. See [docs/SETUP.md](docs/SETUP.md#which-disc).
- One of:
  - **Steam Deck** or **desktop Linux**
  - **Windows 10 or 11**
  - **Mac with Apple Silicon**, macOS 14 or later
- PC: x86-64 CPU with AVX2, GPU with Vulkan 1.3. Mac: Metal via the included
  MoltenVK. The launcher checks the CPU and GPU and names anything missing.
- About **5 GB** free.

## Install on Steam Deck (AppImage)

1. In Desktop Mode, download `Project8Native-<version>-linux-x86_64.AppImage`
   from [Releases](../../releases). Optional: check it against `SHA256SUMS`.
2. Make it executable (Properties > Permissions > Is executable, or
   `chmod +x`). A fixed place and name, for example
   `~/Applications/Project8Native.AppImage`, keeps one Steam shortcut.
3. In Steam, **Games > Add a Non-Steam Game to My Library > Browse**, pick the
   AppImage, then play from Game Mode.
4. Select your disc image (one in the same folder as the AppImage is offered
   directly) and let it copy the game.
5. **Prepare graphics** (first launch only): shaders are translated from your
   disc and pipelines built for your GPU.
6. Press **Play**.

To update, replace the file with the new version under the same name; the
Steam shortcut, saves and settings are kept. Keeping each version as its own
file and shortcut also works: all versions share the disc copy, saves and
settings. There is no install step and no update check.

## Install on Linux

1. Download `Project8Native-<version>-linux-x86_64.tar.zst` and `SHA256SUMS`
   from [Releases](../../releases) and run `sha256sum -c SHA256SUMS`.
2. Unpack and install:
   ```sh
   tar --zstd -xf Project8Native-<version>-linux-x86_64.tar.zst
   cd Project8Native-<version>-linux-x86_64
   ./install.sh
   ```
3. Open **Project 8 Native**, select your disc image, let it copy the game and
   prepare graphics, then press **Play**.

The AppImage above also works on desktop Linux. Both share one disc copy and
one data folder.

<p align="center">
  <img src="docs/images/launcher-play.png" alt="The Project 8 Native launcher's Play screen" width="640">
</p>

To update the installed copy, run the new version's `./install.sh`; saves
and settings are kept. `./install.sh --rollback` returns to the previous
version.

Windows and macOS: [docs/SETUP.md](docs/SETUP.md#install-on-windows),
[docs/SETUP.md](docs/SETUP.md#install-on-macos).

## Performance

| Device | Settings | Result |
| --- | --- | --- |
| Steam Deck LCD | 1280x800, stock power settings | 60 fps rendered, ~58 new frames shown per second, ~8 W chip power |
| Windows PC, Ryzen 7 9800X3D, RTX 4070 | default | locked 60 fps |
| MacBook Pro M1 (2020) | 2560x1600 (default) | 25-30 fps |
| MacBook Pro M1 (2020) | 1280x720 | ~58 fps |

On the Deck it is near 60, not locked: level entries can drop a few frames, and
about 3% of refreshes repeat a frame. Prepare graphics takes under 20 s on a
Deck, about a minute on an M1.

## Known issues

- Steam Deck: not a locked 60; level entries cost a few frames.
- Do not change the Deck's power or clock settings; the port is tuned for
  stock.
- Windows: unsigned, so SmartScreen asks once (**More info > Run anyway**).
- macOS: not notarized; clear the quarantine mark once (see
  [SETUP](docs/SETUP.md#install-on-macos)).

Full list: [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

## Feedback

- Bugs: [open an issue](https://github.com/theokyr/Project8Native/issues/new/choose).
- Feature requests: [Discussions > Ideas](https://github.com/theokyr/Project8Native/discussions/categories/ideas).
- Questions: [Discussions > Q&A](https://github.com/theokyr/Project8Native/discussions/categories/q-a).

## Documentation

| | |
| --- | --- |
| [SETUP](docs/SETUP.md) | Install, update, rollback, file locations |
| [CONTROLS](docs/CONTROLS.md) | Game and launcher controls |
| [KNOWN_ISSUES](docs/KNOWN_ISSUES.md) | Known problems and untested setups |
| [REPORTING](docs/REPORTING.md) | Reporting a bug |
| [CHANGELOG](CHANGELOG.md) | Changes |
| [BUILDING](docs/BUILDING.md) | Building from source |
| [RELINKING](docs/RELINKING.md) | FFmpeg licence and relinking |
| [CONTRIBUTING](CONTRIBUTING.md) | Contributing |

## Legal

**You must own the game.** This repository and its releases contain no game
assets, disc images or game data. Do not request or share game files here.

**What the releases contain.** The game program in each release is the game's
own code, translated from PowerPC to native code. It contains no assets and
does not run without game data copied from your own disc. That code, and the
shaders and pipelines prepared from your disc, are derived from Activision's
and Neversoft's copyrighted work and are not covered by this project's licence.
Do not redistribute your game files or the data prepared from them.

**Licence.** The source in this repository is under the BSD 3-Clause License
([LICENSE](LICENSE)). Third-party components keep their own licences, listed in
[NOTICE](NOTICE).

**Not affiliated.** Tony Hawk's Project 8 is a trademark of Activision
Publishing, Inc. Tony Hawk is a trademark of Tony Hawk. Xbox 360 and Windows
are trademarks of Microsoft Corporation; macOS and Mac are trademarks of
Apple Inc. Project8Native is an independent, non-commercial preservation
project, not affiliated with or endorsed by Activision, Neversoft, Tony Hawk,
Microsoft, Apple or any other rights holder.

## Credits

- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)** by Tom Clay, the static
  recompilation runtime this is built on.
- **[Xenia](https://github.com/xenia-project/xenia)**, which ReXGlue derives
  from.
- **[XenonRecomp](https://github.com/hedge-dev/XenonRecomp)** and
  **[rexdex's recompiler](https://github.com/rexdex/recompiler)**, for
  pioneering this approach.
- **Plume** (MIT), **FFmpeg** (LGPL-2.1), **RmlUi** (MIT), **SDL3** and
  **SDL3_image** (Zlib), **FreeType**, **Kenney Input Prompts** (CC0), and the
  **Inter**, **Space Grotesk** and **Noto Sans** fonts (OFL-1.1).

Portions of this software are copyright © The FreeType Project
(www.freetype.org). All rights reserved.
