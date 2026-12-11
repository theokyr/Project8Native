# Setup

You supply the game from your own retail disc; the download contains no game
assets.

## Which disc

A disc image (`.iso`) of the 2006 retail release:

| Release | Title ID | Media ID | `default.xex` SHA-256 | Size |
| --- | --- | --- | --- | --- |
| World v1.0 (USA/Europe, region-free) | `415607DD` | `2CB96AE4` | `cfc732340e55defda400e25f03231aa9bb65fd9545b618212f69a4952384a5dd` | 8,237,056 bytes |

Not supported:

| Release | Title ID | Media ID | Notes |
| --- | --- | --- | --- |
| Japan v1.0 | `41560810` | `05728741` | Different executable |
| Korea | unknown | unknown | Disc identity unknown |
| Demo v1.0 | n/a | `2932D558` | Disc label AV202950W0X11 |

If the launcher refuses a disc, it says whether it is not a disc image, a
different game, or another release of this game. To request support for
another release, open an issue with the SHA-256 and size of its `default.xex`.
**Never send the file itself.**

## Requirements

| | Steam Deck and Linux | Windows | macOS |
| --- | --- | --- | --- |
| System | SteamOS or desktop Linux | Windows 10 or 11, 64-bit | macOS 14 or later |
| CPU | x86-64 with AVX2 | x86-64 with AVX2 | Apple Silicon |
| Graphics | Vulkan 1.3 | Vulkan 1.3 | Metal (MoltenVK included) |

About 5 GB free: 4.7 GB of game data plus the program and prepared graphics.

## Install on Steam Deck (AppImage)

The AppImage is recommended on SteamOS. It is the same program as the Linux
archive, in one file, with nothing to install.

1. In Desktop Mode, download `Project8Native-<version>-linux-x86_64.AppImage`
   (optionally `SHA256SUMS`, then `sha256sum -c --ignore-missing SHA256SUMS`).
2. Make it executable. A fixed path and name, for example
   `~/Applications/Project8Native.AppImage`, keeps one Steam shortcut:
   ```sh
   mkdir -p ~/Applications
   mv ~/Downloads/Project8Native-<version>-linux-x86_64.AppImage ~/Applications/Project8Native.AppImage
   chmod +x ~/Applications/Project8Native.AppImage
   ```
3. In Steam, **Games > Add a Non-Steam Game to My Library > Browse**, pick the
   AppImage, then play from Game Mode.

A disc image (`.iso`) in the same folder as the AppImage is offered on the first
start, so setup needs no file browser. The launcher's own list also browses
Downloads, removable drives and your home folder.

To update, replace the file with the new version under the same name. The Steam
shortcut, disc copy, saves and settings are kept. There is no update check.

You can also keep several versions, each its own file with its own Steam
shortcut, and switch between them. They share the disc copy, saves and
settings; a setting an older version does not know is left as it is. A version
with new graphics files prepares its graphics once.

## Install on Linux

1. Download `Project8Native-<version>-linux-x86_64.tar.zst` and `SHA256SUMS`,
   then `sha256sum -c SHA256SUMS`. On a Deck, use Desktop Mode.
2. Unpack and install:
   ```sh
   tar --zstd -xf Project8Native-<version>-linux-x86_64.tar.zst
   cd Project8Native-<version>-linux-x86_64
   ./install.sh
   ```
   The installer verifies every file and the free space before changing
   anything, installs to `~/.local/opt/thps-p8/<version>/`, adds
   **Project 8 Native** to the application menu, and keeps the previous version
   for rollback.
3. **Steam Deck:** in Steam, **Games > Add a Non-Steam Game to My Library**,
   add **Project 8 Native**, then play from Game Mode.

To run without installing, start `./Project8Native` from the unpacked folder, or
use the AppImage. The installed copy and the AppImage share one disc copy and
one data folder.

## Install on Windows

1. Download `Project8Native-<version>-windows-x86_64.zip` and `SHA256SUMS`.
   Check it in PowerShell with `Get-FileHash` against `SHA256SUMS`.
2. Unpack it anywhere writable, **not** under `Program Files`.
3. Run `thps_p8_gui.exe`. If SmartScreen appears, choose **More info >
   Run anyway**.

To update, unpack the new version and run it; your data is kept. To uninstall,
delete the folder.

## Install on macOS

1. Download `Project8Native-<version>-macos-arm64.zip` and `SHA256SUMS`, then
   `shasum -a 256 -c SHA256SUMS`.
2. Unpack it and clear the quarantine mark once (the build is not notarized):
   ```sh
   xattr -dr com.apple.quarantine Project8Native-<version>-macos-arm64
   ```
3. Start it:
   ```sh
   cd Project8Native-<version>-macos-arm64
   ./Project8Native
   ```

The game starts fullscreen at native resolution. On an M1, choose a 1280x720
render resolution in **Settings > Display** for close to 60 fps. To update,
unpack the new version; your data is kept. To uninstall, delete the folder.

## First launch

1. **Set up your disc.** Choose your disc image. It is identified before
   anything is copied, and free space is checked. Stopping the copy removes
   what was copied.
2. **Prepare graphics.** Shaders are translated from your disc and pipelines
   built for your GPU. Play is enabled when this finishes (under 20 s on a
   Steam Deck). It reruns after an update that changes graphics files, and in
   part after a GPU or driver change.

<p align="center">
  <img src="images/launcher-prepare.png" alt="The launcher preparing graphics" width="640">
</p>

3. Press **Play**.

**Settings > Startup > Quick start** skips the Play screen on later starts;
press B during the splash to open the launcher instead.

## Update, roll back, uninstall (Linux)

From the unpacked folder of a version:

```sh
./install.sh              # install, or update to this version
./install.sh --rollback   # switch to the previous version (again to switch back)
./install.sh --uninstall  # remove the program; saves, settings and game data stay
```

## Where your files live

| Platform | Program | Data (settings, profiles, saves, logs, prepared graphics) |
| --- | --- | --- |
| Linux | `~/.local/opt/thps-p8/<version>/`, or the AppImage file | `~/.local/share/project8native/` (or `$XDG_DATA_HOME/project8native`) |
| Windows | the unpacked folder | `%LOCALAPPDATA%\project8native` |
| macOS | the unpacked folder | `~/Library/Application Support/project8native` |

On Linux the game data copied from your disc is in `~/.local/opt/thps-p8/game/`;
on Windows and macOS it is in the data folder. Updates, rollback and uninstall
never delete your data. **Help > Where are my files?** shows the folders in use.

**Saves from v0.x.** v0.x saves are **copied** into the new data folder on
first start, unless it already holds a profile with data. They are read from
`~/.local/share/thps_p8` on Steam Deck, Linux and macOS, and from
`Documents\thps_p8` on Windows. The originals are left in place.

## Settings

<p align="center">
  <img src="images/launcher-settings.png" alt="The launcher's Settings screen" width="640">
</p>

Settings are per profile; press Y on a row for what it does.

- **Display:** render resolution, monitor, display mode, and **Aspect**:
  *Fill screen* (default), *Original 16:9*, or *Stretch*. Menus and HUD stay
  16:9.
- **Graphics:** **Frame pacing**: *Smooth (MAILBOX)* (default) or *Classic
  vsync (FIFO)* if you see tearing. **Performance boost** (on): turn off only
  if you see graphics glitches.
- **Launcher:** text size, high contrast, reduce motion.

"Game default" leaves a setting to the game.

## Troubleshooting

- **Disc refused:** see [Which disc](#which-disc).
- **Play is greyed out:** run **Prepare graphics**.
- **The game does not start:** the launcher shows why. Make a support report
  and file a bug: [REPORTING](REPORTING.md).
- **Installer says the archive is damaged:** download again and check
  `sha256sum -c SHA256SUMS`.
