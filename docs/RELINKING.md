# FFmpeg and libmspack: licence and relinking

The releases include FFmpeg and libmspack, both under the GNU Lesser General
Public License version 2.1 or later. This page covers section 6 of that
licence.

## Where they are

Both are linked statically into ReXGlue SDK libraries that ship as separate
shared libraries beside the game:

| Component | In (Linux name; `.dll` on Windows, `.dylib` on macOS) |
| --- | --- |
| FFmpeg (`libavcodec`, `libavutil`) | `librexkernel.so`, `librexruntime.so` |
| libmspack | `librexfilesystem.so`, `librexruntime.so` |

## Which FFmpeg

| | |
| --- | --- |
| Fork | https://github.com/wmarti/FFmpeg |
| Commit | `0604b464c7cb4ebc94940cf1f324a3b26b87717c` |
| Changes | none |

It is configured LGPL-only (`CONFIG_GPL 0`, `CONFIG_NONFREE 0`,
`CONFIG_VERSION3 0`). Check it in the SDK tree:

```sh
for c in thirdparty/FFmpeg/config_*.h; do grep -m1 '^#define CONFIG_GPL ' "$c"; done
```

libmspack is the SDK's `thirdparty/libmspack` submodule.

## Relinking

1. Clone [rexglue-thp8](https://github.com/theokyr/rexglue-thp8) at the tag
   the release names (`thp8-native-v1.0.0-beta3` for this release).
2. Replace `thirdparty/FFmpeg` or `thirdparty/libmspack` with your version.
   Keep FFmpeg LGPL-configured.
3. Build the SDK as in [BUILDING.md](BUILDING.md#sdk).
4. Copy the rebuilt libraries from the table over the ones in your install.

If this is not enough to exercise your rights under the licence, open an
issue.
