<img src="assets/logo.svg" alt="" width="88" height="88">

# obs-ssp-suite

OBS Studio plugins for the [Z CAM Simple Stream Protocol](docs/ssp-wire-protocol.md):

- **`obs-ssp`** — source plugin. Receives SSP video/audio from a Z CAM camera
  and surfaces it as an OBS source. Supports H.264, H.265, and Apple ProRes
  when the camera is configured to emit them.
- **`obs-ssp-output`** — output plugin. Re-publishes an OBS program out as an
  SSP stream that Z CAM-compatible tools can consume.
- **`lib/ssp`** — standalone C library implementing the SSP wire format.
  Usable outside OBS if you want to embed SSP in another project.
- **`lib/ssp-server`** — server-side counterpart for the output plugin.

All three plugins are packaged as a single CMake super-project so one
invocation builds the full suite.

## Status

- Plugin source tree: **v2.0.0**
- OBS Studio target: **32.x** (libobs 32.0.0)
- Qt target: **6.8.3** (ships with OBS 32 bundles; do not link against system Qt)
- FFmpeg: **6 or 7** (`avcodec`/`avutil`); accepted runtime range matches OBS
- Platforms: macOS (arm64 + x86_64), Windows (x64), Linux (x64 + arm64)

## Quick start

### Prebuilt binaries (release)

Grab the latest archive for your OS from the [Releases](../../releases) page
and drop it into the OBS Studio plugin directory:

| OS      | Path                                                         |
|---------|--------------------------------------------------------------|
| macOS   | `~/Library/Application Support/obs-studio/plugins/`          |
| Windows | `%APPDATA%\obs-studio\plugins\`                              |
| Linux   | `~/.config/obs-studio/plugins/`                              |

Restart OBS. You should see *SSP Source* in the Add Source menu.

### Build from source

```bash
git clone --recursive https://github.com/damienheiser/obs-ssp-suite.git
cd obs-ssp-suite
./setup.sh
```

`setup.sh` detects your platform, installs missing dependencies via the
system package manager, configures CMake with the correct paths for OBS's
bundled Qt, builds, and installs into the user plugin directory. See
[`docs/BUILDING.md`](docs/BUILDING.md) for the manual path.

## Supported cameras

Tested with Z CAM E2, E2C, E2-M4, E2-S6, E2-F6, and E2-F8. Any camera that
speaks the SSP wire format documented under `docs/ssp-wire-protocol.md`
should work; the plugin doesn't hard-code any model-specific control-plane
behavior beyond the mDNS discovery record (`_eagle._tcp.local`).

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).

`thirdpty/mdns` is a trimmed copy of [mjansson/mdns](https://github.com/mjansson/mdns),
retained under its original terms (`thirdpty/mdns/LICENSE`).
