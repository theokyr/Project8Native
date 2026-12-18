# Changelog

## 1.0.1

All platforms. **Prepare graphics** runs once after updating.

- Turf War segments are coloured again while the goal runs: black once
  owned, green for the next one, blue for the rest of the line (#26).

## 1.0.0

All platforms. From 1.0.0-beta4, **Prepare graphics** does not run again.

- **QUIT TO DESKTOP** in **OPTIONS** (title menu) and **GAME OPTIONS** (pause
  menu), above **DONE**. It asks first (#23).
- The launcher checks the CPU (AVX2) and the GPU's Vulkan features before
  preparing graphics or starting the game, and names anything missing.
- **Prepare graphics** reports a full disk and names the folder, before it
  starts and if space runs out partway.
- Developer keys (F3, F4, F7, backtick) are off in release builds. Backtick
  could freeze keyboard control of the skater.

## 1.0.0-beta4: fixes

All platforms unless marked. **Prepare graphics** runs once after updating.

- Suburbia's koi pond shows the wake behind the skater and the ripples
  around a skater standing in it again; the backyard pool and fountain ripple
  too (#22).
- The world no longer disappears near the camera in the pause menu, some NPC
  dialogues and the map (#20).
- No black or stale frames between menu screens and videos. New launcher
  setting **Smooth video transitions** (On): Off keeps the original game's
  black frame between two videos.
- **Help > Where are my files?** has **Open folder** buttons, a **Game logs**
  row and **Old graphics files**: after an update, graphics prepared for
  versions you no longer use can be removed (it asks first).
- Several versions can be kept side by side: they share the disc copy, saves
  and settings, and each finds its own prepared graphics.
- Linux / Steam Deck: `Project8Native-<version>-linux-x86_64.AppImage`, one
  file with nothing to install, beside the archive (#21). Recommended on
  SteamOS. A disc image in the same folder as the AppImage is offered on the
  first start. Update by replacing the file, or keep each version as its own
  file.
- Linux / Steam Deck: closing the game window in Desktop Mode no longer
  crashes; the windows show the project's icon.
- Setup offers every supported disc image it finds, not only the first.
- When no system file picker is available, the launcher says so instead of
  doing nothing.

## 1.0.0-beta3: fixes

All platforms. Includes the 1.0.0-beta2 Windows fix.

- No more buzzing or looping at the end of some sounds (tricks, bails,
  stepping off the board) (#7, #16).
- Cutscenes and movies no longer keep a CPU core busy (loud fans on the
  Steam Deck) (#17).
- Goal camera: the main view no longer shows through holes in the
  picture-in-picture.
- Leaving a career for the main menu no longer flashes the old HUD over the
  loading screen.
- **Sign in to Xbox Live** no longer hangs the game: it shows the game's own
  "not allowed" message and returns to the menu.

## 1.0.0-beta2: Windows fix

Windows only. Linux, Steam Deck and macOS stay on 1.0.0-beta.

- Windows: **Check disc** no longer fails on a good disc image with "That file
  is not a game disc", and **Prepare graphics** no longer fails. Both helper
  programs freed memory with the wrong allocator, which real Windows stops
  on (#18, #19).
- A crash of the disc checker is now reported as an error with its code,
  not as "not a game disc".

## 1.0.0-beta: Project8Native

The project is renamed **Project8Native** (app: "Project 8 Native"). Earlier
releases were published as Project8Recomp.

Downloads, for Steam Deck and desktop Linux, Windows 10/11 and macOS 14+ on
Apple Silicon:

- `Project8Native-<version>-linux-x86_64.tar.zst`
- `Project8Native-<version>-windows-x86_64.zip`
- `Project8Native-<version>-macos-arm64.zip`

### Native renderer

- Graphics are drawn by a native Vulkan renderer instead of an emulated
  Xbox 360 GPU. The game's own shader programs are translated for your GPU.
- **Prepare graphics** runs once before the first Play: shaders are translated
  from your disc and pipelines built for your GPU, so play does not stutter.
- 16:10 screens are filled without stretching (**Settings > Display >
  Aspect**).
- Frame pacing: **Smooth (MAILBOX)** by default, **Classic vsync (FIFO)**
  optional.

### Launcher

- New launcher: Play, Settings, Profiles and Help, fully usable with a
  controller, with controller-specific button prompts.
- Settings explain each option, reset individually or all at once, and are
  kept per profile. Text size, high contrast and reduced motion options.
- Optional **Quick start** goes straight into the game.
- A local support report you can review before saving. Nothing is uploaded.
- Saves and settings live outside the program folder, so updates never touch
  them. Saves from v0.x are copied in once; the originals stay in place.

### Platforms

- **Steam Deck / Linux:** `install.sh` installs, updates, rolls back
  (`--rollback`) and uninstalls (`--uninstall`, keeps your data).
- **Windows:** unpack and run `thps_p8_gui.exe`. Data in
  `%LOCALAPPDATA%\project8native`.
- **macOS:** Vulkan through the included MoltenVK; starts fullscreen at native
  resolution. Data in `~/Library/Application Support/project8native`. Fixes
  the v0.x "missing library" startup failure. Dependencies are bundled
  recursively (bundler contributed by @wmichelin, #12).

### Fixes

- Choppy, repeating audio.
- Crash at start on Wayland.
- Skater Selection missing skaters and backdrop; tinted skaters in menus.
- White characters in the Character Editor and tutorial areas (#9); glowing
  models indoors (#6).
- Water and refraction in the Suburbia pond, shops fountain and cartoon pool.
- Skater's shirt flickering dark in sunlight.
- Black or discoloured movies, loading-screen glow and bars.
- In-level cutscenes playing about twice as fast as the voice.
- Black or stale goal-camera and pedestrian-camera insets; missing inset fog.
- HUD staying up during goal videos; flickering loading tips.
- Half a second of black when entering Free Skate or Career.
- A stray "THP8" entry in the game's options menus.

### Performance

Steam Deck LCD at stock power settings: 60 fps rendered, about 58 new frames
on screen per second. Near 60, not locked. See
[README](README.md#performance).

Known issues: [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

## v0.3.0

- Moved to ReXGlue 0.10; the runtime patches are now a short series on the
  upstream tag.
- About 14% faster on the Steam Deck in heavy scenes, with lower CPU use.
- Apple Silicon presentation fixed on the new runtime.
- Refreshed Windows build.

## v0.2.1

- Further Steam Deck performance work (texture descriptor reuse).
- Steam Deck launches use the same settings as the release build.
- Complete Apple Silicon archive restored.

## v0.2.0

- One player entry point, without breaking older installs.
- Resolution changes take effect (#2).
- Lower CPU use and better pacing on Windows (#1).
- Steam Deck performance improvements; reproducible release archives.

## v0.1.0

First public release, as Project8Recomp.

- Launcher: checks your disc image, copies the game and starts it.
- Controller support in the launcher and the game.
- Display settings: resolution, monitor, windowed or fullscreen, frame cap.
- Portable install in one folder.
- Linux x86_64 and macOS arm64; Windows x86_64 experimental.
