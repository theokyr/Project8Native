# Known issues

Applies to all platforms unless a section says otherwise.

## Performance

- **Steam Deck: near 60, not locked.** About 3% of refreshes repeat a frame,
  and level entries can drop a few frames. Do not change the Deck's power, TDP
  or clock settings; the port is tuned for stock.
- **First visit to an area** can lose a frame or two while textures load. A
  material missing from the prepared set is translated once during play (one
  short hitch).
- **Prepare graphics reruns** after an update that changes graphics files, and
  its pipeline half after a GPU or driver change (including SteamOS updates).

## Xbox Live

There are no online services. Choosing **Sign in to Xbox Live** in the game's
menus leaves it waiting; quit and restart the game.

## Audio

- Occasional buzzing on some tricks or when walking off the board.
- A PipeWire setup with a large forced buffer can bring back crackle.

## Visuals

- Possible z-fighting on windowsills.
- Rarely, one pink or green frame when skipping the first intro movie on first
  boot.

## Saves from v0.x

On Steam Deck and Linux, v0.x saves are copied (never moved) into the new data
folder on first start. On Windows and macOS they must be copied by hand; see
[SETUP](SETUP.md#where-your-files-live).

## Untested

- Steam Deck OLED; sleep and resume on the Deck.
- Controller hot-plug during play; two controllers.
- AMD and Intel desktop GPUs on Linux; distributions other than Arch and
  SteamOS.
- CPUs without AVX2: unsupported, and the error shown is unverified.

## Windows

- Unsigned: SmartScreen asks once (**More info > Run anyway**).
- On a Steam Deck, use the Linux build; under Proton it repeats more frames and
  uses 3-4 W more.
- Under Wine 11 on desktop Linux the frame rate is lower (40-48 fps). Proton
  and Windows are not affected.

## macOS

- **About 25-30 fps at native resolution on an M1** (GPU-bound). Use a
  1280x720 render resolution in **Settings > Display** for about 58 fps.
- **Smooth (MAILBOX)** pacing is unavailable under MoltenVK; vsync (FIFO) is
  used.
- Not notarized: clear the quarantine mark once (see
  [SETUP](SETUP.md#install-on-macos)).
- In windowed mode, resizing scales the picture instead of re-rendering.
- Intel Macs are not supported.

## Other

- Some launcher layouts at unusual window sizes or mixed display scaling.
- Developer overlay keys (F3, F4, F7, backtick console) may still respond.
- The disc check distinguishes "this game, another release" from "another
  game" by the size of `default.xex` alone.
