# Building OBS-SSP Suite

Build guide for OBS-SSP Suite v2.0.0 on macOS, Linux, and Windows.

The project has two tiers:
- **Core libraries** — easy, minimal deps (OpenSSL only)
- **OBS plugins** — needs the OBS SDK, FFmpeg, and Qt

---

## One-command build

The `setup.sh` script handles everything: installs dependencies, configures,
builds, runs tests, and installs OBS plugins.

```bash
# Full build — deps, core libs, OBS plugins, install
./setup.sh

# Core libraries + CLI only (no OBS needed)
./setup.sh --no-obs

# Build without auto-installing dependencies
./setup.sh --no-deps

# See all options
./setup.sh --help
```

The script will:
1. Detect your platform and package manager
2. Install missing dependencies (cmake, openssl, ffmpeg, qt, etc.)
3. Detect OBS Studio and its SDK
4. Configure an out-of-source build
5. Build everything
6. Run the test suite (54 tests)
7. Install OBS plugins to the correct per-platform directory

If OBS Studio isn't installed, the script gracefully falls back to building
core libraries only.

---

## What gets built

### Core (always)

| Artifact | Description |
|----------|-------------|
| `build/lib/ssp/libssp_client.a` | SSP client library (C) |
| `build/lib/ssp-server/libssp_server.a` | SSP server library (C) |
| `build/tools/ssp-connector/ssp-connector` | Standalone CLI client |
| `build/lib/ssp/test-ssp` | Unit test suite |

### OBS plugins (when OBS SDK is available)

| Plugin | What it does |
|--------|-------------|
| `obs-ssp` | **Source/input** — receives SSP streams into OBS |
| `obs-ssp-output` | **Output/sink** — broadcasts OBS output via SSP |

Together, these enable **machine-to-machine video transfer**: one OBS
instance broadcasts via `obs-ssp-output`, and any number of other OBS
instances receive via `obs-ssp`. See [Machine-to-Machine Streaming](#machine-to-machine-streaming) below.

---

## Machine-to-machine streaming

OBS-SSP Suite supports direct OBS-to-OBS video transfer over any TCP
network. No Z CAM camera required.

```
Sender (Machine A)                    Receiver (Machine B)
┌─────────────────────┐              ┌─────────────────────┐
│ OBS Studio          │              │ OBS Studio          │
│  + obs-ssp-output   │◄────SSP─────│  + obs-ssp source   │
│    (SSP server)     │   TCP:9999   │    (SSP client)     │
│                     │              │                     │
│ Encodes H.264/H.265 │              │ Decodes + displays  │
│ Streams to clients  │              │ Auto-reconnects     │
└─────────────────────┘              └─────────────────────┘
```

### Setup

**On the sender:**
1. In OBS, go to Settings > Output
2. Set output type to "SSP Output"
3. Configure port (default 9999) and device name
4. Start streaming

**On the receiver:**
1. Add a new "SSP Source" to your scene
2. Enter the sender's IP address
3. Select "Low" latency mode (default)
4. The stream connects automatically

Multiple receivers can connect to a single sender simultaneously (up to 32
clients by default).

---

## Latency optimizations

The SSP protocol and these plugins are designed for low-latency streaming.
Here's what's under the hood:

### Network layer (lib/ssp and lib/ssp-server)
- **TCP_NODELAY** — disables Nagle's algorithm on both client and server
- **TCP_QUICKACK** — disables delayed ACKs on Linux (reapplied after each recv)
- **4 MB receive buffer** (SO_RCVBUF) — prevents kernel drops on burst traffic
- **4 MB send buffer** (SO_SNDBUF) — matched to receive buffer for throughput
- **2-second send timeout** — drops slow clients instead of blocking the server

### Video decode (obs-ssp plugin)
- **Zero decoder delay** (`AVCodecContext.delay = 0`) — frames output immediately
- **Hardware acceleration** — QSV, CUDA, DXVA2, D3D11VA, VideoToolbox
- **Inline decode** — no intermediate queue between network and decoder
- **Async unbuffered** — tells OBS to skip internal frame buffering

### Data path (lib/ssp)
- **Zero-copy ring buffer** — 16 pre-allocated 4 MB slots, no per-frame malloc
- **Atomic refcounting** — lock-free slot management
- **Direct callback** — frames dispatched immediately from network thread

### OBS source settings

| Setting | Values | Effect |
|---------|--------|--------|
| Latency Mode | Normal / **Low** (default) | Low disables OBS internal buffering |
| Hardware Acceleration | On / Off | GPU decode for lower CPU usage + latency |
| Sync | Internal / SSP Protocol | Internal uses wall clock (lowest latency) |
| Wait for I-Frame | On / Off | On waits for keyframe before showing video |

---

## Manual build (without setup.sh)

### Prerequisites

| Tool | Minimum version | Notes |
|------|-----------------|-------|
| CMake | 3.16 | 3.26 max for policy compat |
| C compiler | C11 + atomics | Clang, GCC, or MSVC |
| C++ compiler | C++17 | Only needed for OBS plugins |
| OpenSSL | 3.x | Only `libcrypto` is used |

#### macOS (Homebrew)

```bash
brew install cmake openssl@3

# For OBS plugins:
brew install ffmpeg qt@5 simde    # or qt@6
```

OBS Studio must be installed (either `/Applications/OBS.app` or via brew).
The setup script auto-downloads matching SDK headers if only the app bundle
is present.

#### Linux (apt)

```bash
sudo apt install build-essential cmake libssl-dev

# For OBS plugins:
sudo apt install libobs-dev libavcodec-dev libavutil-dev qtbase5-dev libsimde-dev
```

#### Windows (vcpkg)

```powershell
vcpkg install openssl:x64-windows

# For OBS plugins:
vcpkg install ffmpeg:x64-windows qt5:x64-windows
```

### Core libraries only

```bash
cmake -S . -B build \
    -DBUILD_OBS_PLUGINS=OFF \
    -DBUILD_SSP_CONNECTOR=ON \
    -DSSP_BUILD_TESTS=ON

cmake --build build

# Run tests
./build/lib/ssp/test-ssp
```

### With OBS plugins

You need the OBS Studio SDK (libobs). On Linux, `libobs-dev` from your
package manager works. On macOS/Windows, build OBS from source:

```bash
git clone --recursive https://github.com/obsproject/obs-studio.git
cmake -S obs-studio -B obs-studio/build \
    -DENABLE_BROWSER=OFF -DENABLE_UI=OFF
cmake --build obs-studio/build
cmake --install obs-studio/build --prefix /path/to/obs-install
```

Then configure this project:

```bash
cmake -S . -B build \
    -DBUILD_OBS_PLUGINS=ON \
    -DBUILD_SSP_CONNECTOR=ON \
    -DSSP_BUILD_TESTS=ON \
    -DCMAKE_PREFIX_PATH="/path/to/obs-install;$(brew --prefix qt@5)"

cmake --build build
```

### Install plugins manually

Copy the plugin `.so` / `.dll` to your OBS plugins directory, along with
the `data/locale/` files:

| Platform | Plugin directory |
|----------|-----------------|
| macOS | `~/Library/Application Support/obs-studio/plugins/` |
| Linux | `~/.config/obs-studio/plugins/` |
| Windows | `%APPDATA%\obs-studio\plugins\` |

Each plugin needs this structure:
```
obs-studio/plugins/
  obs-ssp/
    bin/obs-ssp.so
    data/locale/en-US.ini
  obs-ssp-output/
    bin/obs-ssp-output.so
    data/locale/en-US.ini
```

---

## CMake options reference

| Option | Default | Description |
|--------|---------|-------------|
| `BUILD_OBS_PLUGINS` | `ON` | Build obs-ssp and obs-ssp-output plugins |
| `BUILD_SSP_CONNECTOR` | `OFF` | Build standalone ssp-connector CLI |
| `SSP_BUILD_TESTS` | `OFF` | Build SSP protocol unit tests |
| `ENABLE_QT` | `ON` | Enable Qt functionality in plugins |

---

## Project structure

```
obs-ssp-suite-PartyCentral/
├── setup.sh                 # One-command build + install script
├── buildspec.json           # OBS plugin metadata
├── lib/
│   ├── ssp/                 # libssp_client — SSP client protocol (C)
│   └── ssp-server/          # libssp_server — SSP server protocol (C)
├── plugins/
│   ├── obs-ssp/             # OBS source plugin (receive streams)
│   └── obs-ssp-output/      # OBS output plugin (broadcast streams)
├── tools/
│   └── ssp-connector/       # Standalone CLI SSP client
├── thirdpty/
│   └── mdns/                # mDNS/DNS-SD discovery (bundled)
├── cmake/                   # CMake modules and OBS helpers
├── data/locale/             # OBS plugin localization strings
└── docs/
    ├── BUILDING.md          # This file
    └── ssp-wire-protocol.md # SSP wire protocol specification
```

---

## Troubleshooting

### `In-source builds are not supported`

Stale `CMakeCache.txt` in source root. The setup script handles this
automatically, or manually:

```bash
rm -f CMakeCache.txt cmake_install.cmake && rm -rf CMakeFiles
```

### `Could not find a package configuration file provided by "libobs"`

OBS Studio SDK not found. Either install `libobs-dev` (Linux) or build OBS
from source and pass `-DCMAKE_PREFIX_PATH=/path/to/obs-install`.

### `buildspec.json: No such file or directory`

Missing from the project root. Should be included in the repo — check your
checkout.

### OpenSSL not found (macOS)

Homebrew's OpenSSL is keg-only:

```bash
cmake -S . -B build -DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3) ...
```

The setup script handles this automatically.

### Tests fail

Each test prints PASS/FAIL individually:

```bash
./build/lib/ssp/test-ssp
```

File an issue with the full output.
