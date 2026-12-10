# Building from source

The releases carry prebuilt binaries. Build from source only to change
something.

| Part | Source | Needs |
| --- | --- | --- |
| Launcher | `src/gui` | SDL3, SDL3_image, FreeType |
| SDK | [rexglue-thp8](https://github.com/theokyr/rexglue-thp8) | clang |
| Disc worker | `src/identify` | the SDK |
| Game | `src/build` | the SDK, [plume-thp8](https://github.com/theokyr/plume-thp8), **your own `default.xex`** |
| Shader translators | `src/tools/thps_p8_translate`, `src/tools/shader_translator` | the SDK source and build |
| Steam Deck installer | `src/dist/steamdeck` | nothing (shell scripts) |

rexglue-thp8 is used at tag `thp8-native-v1.0.0-beta3`, plume-thp8 at
`thp8-native-v1.0.0-beta`. Clone them with `--recursive`.

Release builds use clang 20 on Ubuntu 24.04 with `-march=x86-64-v3`. The
Windows and macOS releases are cross-built from Linux; see the last two
sections.

## Launcher

```sh
cmake -S src/gui -B out/gui -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTHPS_P8_GUI_EMBED_SOURCE_ASSET_PATH=OFF -DTHPS_P8_GUI_TEST_HOOKS=OFF
cmake --build out/gui
```

`ctest --test-dir out/gui` runs its tests (configure without
`-DTHPS_P8_GUI_TEST_HOOKS=OFF` for those).

## SDK

```sh
git clone --recursive --branch thp8-native-v1.0.0-beta3 https://github.com/theokyr/rexglue-thp8
cmake -S rexglue-thp8 -B out/sdk -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 \
  -DCMAKE_CXX_STANDARD=23 -DREXGLUE_BUILD_TESTS=OFF \
  -DCMAKE_INSTALL_PREFIX=$PWD/sdk-prefix
cmake --build out/sdk
cmake --install out/sdk
```

## Game

The game's C++ is generated from `default.xex` on your machine; it is never
published.

1. Extract your disc with the launcher, or with
   `thps_p8_identify --identify_disc=<image> --extract_to=<dir>`.
2. Copy `src/config/thps_p8_manifest.toml` to
   `src/config/thps_p8_manifest.local.toml` and set `game_root` and
   `file_path` to your extracted disc folder and its `default.xex`.
3. Build. The first build runs codegen and reconfigures:

```sh
git clone --recursive --branch thp8-native-v1.0.0-beta https://github.com/theokyr/plume-thp8
cmake -S src/build -B out/game -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_PREFIX_PATH=$PWD/sdk-prefix \
  -DTHPS_NATIVE_PRESENTER=ON -DTHPS_PLUME_SOURCE_DIR=$PWD/plume-thp8
cmake --build out/game
```

Release builds also use a profile-guided optimisation profile, which is not
published; without it the build is somewhat slower.

## Disc worker

```sh
cmake -S src/identify -B out/identify -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTHPS_P8_SDK_ROOT=$PWD/sdk-prefix
cmake --build out/identify
```

## Shader translators

```sh
for t in thps_p8_translate shader_translator; do
  cmake -S src/tools/$t -B out/$t -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_PREFIX_PATH=$PWD/sdk-prefix \
    -DTHP8_SDK_SOURCE=$PWD/rexglue-thp8 \
    -DTHP8_SDK_ARCHIVE_DIR=$PWD/rexglue-thp8/out/linux-amd64 \
    -DTHP8_SDK_IDENTITY=local-build
  cmake --build out/$t
done
```

A different `THP8_SDK_IDENTITY` gives a different translated set, so Prepare
graphics runs again.

## Windows (cross-built on Linux)

Needs clang, lld and the LLVM tools, Ninja, CMake, and
[xwin](https://github.com/Jake-Shadle/xwin), which downloads Microsoft's CRT
and Windows SDK under Microsoft's licence. Build the Linux SDK and run the
Linux game build once first: Windows codegen runs the Linux `rexglue`.
Everything goes under `$THP8_PORT_ROOT/win` (default `./thp8-port/win`).

```sh
export SDK_SRC=$PWD/rexglue-thp8 VULKAN_SDK=/path/to/vulkansdk/x86_64
src/tools/cross/setup_windows_sysroot.sh
src/tools/cross/build_windows_sdk.sh
src/tools/cross/build_windows_deps.sh
src/tools/cross/build_windows_gui.sh all
LINUX_SDK_PREFIX=$PWD/sdk-prefix THPS_PLUME_SOURCE_DIR=$PWD/plume-thp8 \
  src/tools/cross/build_windows_game.sh
```

## macOS (cross-built on Linux)

Needs clang 20+, `ld64.lld` and the LLVM tools, and ssh access to a Mac with
the Command Line Tools and Homebrew's `llvm`, `molten-vk` and
`vulkan-headers`, from which the `sysroot` step copies the macOS SDK and
MoltenVK. Output goes under `$THP8_PORT_ROOT/mac`.

```sh
export SDK_SRC=$PWD/rexglue-thp8 PLUME=$PWD/plume-thp8 LINUX_SDK=$PWD/sdk-prefix
MAC_HOST=my-mac src/tools/cross/macos_build.sh sysroot
src/tools/cross/macos_build.sh all
```

The result must be signed on a Mac (`codesign --force --sign -`) before it
runs.

## Before publishing a build

```sh
tools/check_no_game_content.sh
tools/check_gpl_boundary.sh <every binary you ship>
```
