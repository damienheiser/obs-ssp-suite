#!/usr/bin/env bash
#
# setup.sh — One-command build and install for OBS-SSP Suite
#
# Usage:
#   ./setup.sh              # Build everything detected on this system
#   ./setup.sh --no-obs     # Core libraries + CLI only (skip OBS plugins)
#   ./setup.sh --help       # Show help
#
# What this does:
#   1. Detects your platform (macOS / Linux / Windows-MSYS2)
#   2. Installs missing dependencies via your package manager
#   3. Configures and builds the project
#   4. Installs OBS plugins to the correct directory (if OBS is available)
#   5. Runs the test suite
#
set -euo pipefail

# ── Defaults ──────────────────────────────────────────────────────────────

BUILD_DIR="build"
BUILD_TYPE="RelWithDebInfo"
SKIP_OBS=0
SKIP_DEPS=0
SKIP_TESTS=0
INSTALL_PLUGINS=1
JOBS=""

# ── Colors ────────────────────────────────────────────────────────────────

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
BOLD='\033[1m'
NC='\033[0m'

info()  { echo -e "${BLUE}==>${NC} ${BOLD}$*${NC}"; }
ok()    { echo -e "${GREEN}==>${NC} $*"; }
warn()  { echo -e "${YELLOW}WARNING:${NC} $*"; }
fail()  { echo -e "${RED}ERROR:${NC} $*" >&2; exit 1; }

# ── Usage ─────────────────────────────────────────────────────────────────

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Build and install OBS-SSP Suite.

Options:
  --no-obs          Skip OBS plugin build (core libs + CLI only)
  --no-deps         Skip automatic dependency installation
  --no-tests        Skip running tests after build
  --no-install      Build but don't install OBS plugins
  --build-dir DIR   Build directory (default: build)
  --build-type TYPE CMake build type (default: RelWithDebInfo)
  --jobs N          Parallel build jobs (default: auto-detect)
  --help            Show this help

Examples:
  ./setup.sh                    # Full build + install
  ./setup.sh --no-obs           # Just core libs and ssp-connector CLI
  ./setup.sh --jobs 4           # Limit to 4 parallel compile jobs
EOF
    exit 0
}

# ── Parse args ────────────────────────────────────────────────────────────

while [[ $# -gt 0 ]]; do
    case "$1" in
        --no-obs)       SKIP_OBS=1; shift ;;
        --no-deps)      SKIP_DEPS=1; shift ;;
        --no-tests)     SKIP_TESTS=1; shift ;;
        --no-install)   INSTALL_PLUGINS=0; shift ;;
        --build-dir)    BUILD_DIR="$2"; shift 2 ;;
        --build-type)   BUILD_TYPE="$2"; shift 2 ;;
        --jobs)         JOBS="$2"; shift 2 ;;
        --help|-h)      usage ;;
        *)              fail "Unknown option: $1 (try --help)" ;;
    esac
done

# ── Detect project root ──────────────────────────────────────────────────

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

[[ -f CMakeLists.txt ]] || fail "CMakeLists.txt not found. Run this from the project root."

# ── Detect platform ──────────────────────────────────────────────────────

detect_platform() {
    case "$(uname -s)" in
        Darwin*)  PLATFORM="macos" ;;
        Linux*)   PLATFORM="linux" ;;
        MINGW*|MSYS*|CYGWIN*) PLATFORM="windows" ;;
        *)        fail "Unsupported platform: $(uname -s)" ;;
    esac
    info "Platform: $PLATFORM ($(uname -m))"
}

# ── Detect parallel jobs ─────────────────────────────────────────────────

detect_jobs() {
    if [[ -n "$JOBS" ]]; then
        return
    fi
    case "$PLATFORM" in
        macos)   JOBS=$(sysctl -n hw.ncpu 2>/dev/null || echo 4) ;;
        linux)   JOBS=$(nproc 2>/dev/null || echo 4) ;;
        windows) JOBS=${NUMBER_OF_PROCESSORS:-4} ;;
    esac
}

# ── Check if a command exists ─────────────────────────────────────────────

has_cmd() { command -v "$1" &>/dev/null; }

# ── Detect OBS installation ──────────────────────────────────────────────

OBS_FOUND=0
OBS_PREFIX=""
OBS_PLUGIN_DIR=""
OBS_SDK_DIR=""
OBS_HAS_HEADERS=0

detect_obs() {
    if [[ $SKIP_OBS -eq 1 ]]; then
        info "Skipping OBS detection (--no-obs)"
        return
    fi

    case "$PLATFORM" in
        macos)
            # Check for libobs cmake config (e.g. from source build)
            if cmake --find-package -DNAME=libobs -DCOMPILER_ID=AppleClang -DLANGUAGE=CXX -DMODE=EXIST &>/dev/null 2>&1; then
                OBS_FOUND=1
                OBS_HAS_HEADERS=1
            fi
            # Check Homebrew
            if [[ $OBS_FOUND -eq 0 ]] && has_cmd brew; then
                local obs_prefix
                obs_prefix="$(brew --prefix obs-studio 2>/dev/null || true)"
                if [[ -n "$obs_prefix" && -d "$obs_prefix" ]]; then
                    OBS_FOUND=1
                    OBS_PREFIX="$obs_prefix"
                    [[ -d "$obs_prefix/include" ]] && OBS_HAS_HEADERS=1
                fi
            fi
            # Check /Applications/OBS.app (runtime only — no headers)
            if [[ $OBS_FOUND -eq 0 && -d "/Applications/OBS.app" ]]; then
                local fw="/Applications/OBS.app/Contents/Frameworks/libobs.framework"
                if [[ -d "$fw" ]]; then
                    OBS_FOUND=1
                    OBS_PREFIX="/Applications/OBS.app/Contents"
                    OBS_HAS_HEADERS=0
                fi
            fi
            # Check for previously downloaded SDK headers
            if [[ -f "${SCRIPT_DIR}/obs-sdk/include/obs/obs.h" ]]; then
                OBS_HAS_HEADERS=1
                OBS_SDK_DIR="${SCRIPT_DIR}/obs-sdk"
            fi
            OBS_PLUGIN_DIR="$HOME/Library/Application Support/obs-studio/plugins"
            ;;
        linux)
            # Check pkg-config
            if pkg-config --exists libobs 2>/dev/null; then
                OBS_FOUND=1
                OBS_HAS_HEADERS=1
                OBS_PREFIX="$(pkg-config --variable=prefix libobs 2>/dev/null || echo /usr)"
            fi
            # Check common paths
            if [[ $OBS_FOUND -eq 0 ]]; then
                for p in /usr /usr/local; do
                    if [[ -f "$p/include/obs/obs.h" || -f "$p/include/obs/obs-module.h" ]]; then
                        OBS_FOUND=1
                        OBS_HAS_HEADERS=1
                        OBS_PREFIX="$p"
                        break
                    fi
                done
            fi
            OBS_PLUGIN_DIR="$HOME/.config/obs-studio/plugins"
            ;;
        windows)
            # Check common install paths
            for p in "/c/Program Files/obs-studio" "/c/Program Files (x86)/obs-studio" "$PROGRAMFILES/obs-studio"; do
                if [[ -d "$p" ]]; then
                    OBS_FOUND=1
                    OBS_PREFIX="$p"
                    break
                fi
            done
            OBS_PLUGIN_DIR="${APPDATA:-$HOME/AppData/Roaming}/obs-studio/plugins"
            ;;
    esac

    if [[ $OBS_FOUND -eq 1 ]]; then
        ok "OBS Studio found${OBS_PREFIX:+ at $OBS_PREFIX}"
    else
        warn "OBS Studio not found. Building core libraries only."
        warn "Install OBS Studio to build plugins (see docs/BUILDING.md)."
        SKIP_OBS=1
    fi
}

# ── Download OBS SDK headers ─────────────────────────────────────────────

OBS_SDK_VERSION=""

download_obs_sdk() {
    if [[ $SKIP_OBS -eq 1 || $OBS_HAS_HEADERS -eq 1 ]]; then
        return
    fi

    # Detect installed OBS version
    case "$PLATFORM" in
        macos)
            OBS_SDK_VERSION=$(defaults read /Applications/OBS.app/Contents/Info.plist CFBundleShortVersionString 2>/dev/null || true)
            ;;
        linux)
            OBS_SDK_VERSION=$(obs --version 2>/dev/null | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' || true)
            ;;
    esac

    if [[ -z "$OBS_SDK_VERSION" ]]; then
        warn "Could not detect OBS version. Using latest release."
        OBS_SDK_VERSION="32.1.0"
    fi

    info "OBS $OBS_SDK_VERSION found but no SDK headers. Downloading..."

    local sdk_dir="${SCRIPT_DIR}/obs-sdk"
    local tarball="${sdk_dir}/obs-studio-${OBS_SDK_VERSION}.tar.gz"
    local url="https://github.com/obsproject/obs-studio/archive/refs/tags/${OBS_SDK_VERSION}.tar.gz"

    mkdir -p "$sdk_dir"

    # Download if not cached
    if [[ ! -f "$tarball" ]]; then
        info "Downloading OBS Studio ${OBS_SDK_VERSION} source..."
        if ! curl -fSL --progress-bar -o "$tarball" "$url"; then
            warn "Failed to download OBS SDK. Falling back to core-only build."
            rm -f "$tarball"
            SKIP_OBS=1
            return
        fi
    fi

    # Extract just the libobs headers
    info "Extracting OBS SDK headers..."
    local extract_dir="${sdk_dir}/obs-studio-${OBS_SDK_VERSION}"

    if [[ ! -d "$extract_dir/libobs" ]]; then
        tar xzf "$tarball" -C "$sdk_dir"
    fi

    # Set up include directory structure: obs-sdk/include/obs/*.h
    local include_dir="${sdk_dir}/include/obs"
    if [[ ! -f "${include_dir}/obs.h" ]]; then
        mkdir -p "$include_dir"
        # Copy all headers from libobs/ preserving subdirectory structure
        (cd "$extract_dir/libobs" && find . -name "*.h" -exec sh -c '
            for f; do
                dir=$(dirname "$f")
                mkdir -p "'"$include_dir"'/$dir"
                cp "$f" "'"$include_dir"'/$dir/"
            done
        ' sh {} +)
    fi

    if [[ -f "${include_dir}/obs.h" ]]; then
        ok "OBS SDK headers installed to ${sdk_dir}/include/"
        OBS_SDK_DIR="$sdk_dir"
        OBS_HAS_HEADERS=1
    else
        warn "Failed to extract OBS SDK headers. Falling back to core-only build."
        SKIP_OBS=1
    fi
}

# ── Install dependencies ─────────────────────────────────────────────────

install_deps_macos() {
    if ! has_cmd brew; then
        fail "Homebrew not found. Install it from https://brew.sh"
    fi

    local needed=()

    has_cmd cmake || needed+=(cmake)
    # OpenSSL
    if ! brew list openssl@3 &>/dev/null; then
        needed+=(openssl@3)
    fi

    if [[ $SKIP_OBS -eq 0 ]]; then
        brew list simde &>/dev/null  || needed+=(simde)
        # Qt6 — required to match OBS 32+'s Qt version
        if ! brew list qtbase &>/dev/null; then
            needed+=(qtbase)
        fi
    fi

    if [[ ${#needed[@]} -gt 0 ]]; then
        info "Installing: ${needed[*]}"
        brew install "${needed[@]}"
    else
        ok "All dependencies already installed"
    fi
}

install_deps_linux() {
    if has_cmd apt-get; then
        local needed=()
        dpkg -s build-essential &>/dev/null || needed+=(build-essential)
        dpkg -s cmake &>/dev/null           || needed+=(cmake)
        dpkg -s libssl-dev &>/dev/null      || needed+=(libssl-dev)

        if [[ $SKIP_OBS -eq 0 ]]; then
            dpkg -s libobs-dev &>/dev/null     || needed+=(libobs-dev)
            dpkg -s libavcodec-dev &>/dev/null  || needed+=(libavcodec-dev)
            dpkg -s libavutil-dev &>/dev/null   || needed+=(libavutil-dev)
            dpkg -s qtbase5-dev &>/dev/null     || needed+=(qtbase5-dev)
            dpkg -s libsimde-dev &>/dev/null    || needed+=(libsimde-dev)
        fi

        if [[ ${#needed[@]} -gt 0 ]]; then
            info "Installing: ${needed[*]}"
            sudo apt-get update -qq
            sudo apt-get install -y "${needed[@]}"
        else
            ok "All dependencies already installed"
        fi

    elif has_cmd dnf; then
        local needed=()
        rpm -q gcc-c++ &>/dev/null      || needed+=(gcc-c++)
        rpm -q cmake &>/dev/null         || needed+=(cmake)
        rpm -q openssl-devel &>/dev/null || needed+=(openssl-devel)

        if [[ $SKIP_OBS -eq 0 ]]; then
            rpm -q obs-studio-devel &>/dev/null  || needed+=(obs-studio-devel)
            rpm -q ffmpeg-free-devel &>/dev/null || needed+=(ffmpeg-free-devel)
            rpm -q qt5-qtbase-devel &>/dev/null  || needed+=(qt5-qtbase-devel)
        fi

        if [[ ${#needed[@]} -gt 0 ]]; then
            info "Installing: ${needed[*]}"
            sudo dnf install -y "${needed[@]}"
        else
            ok "All dependencies already installed"
        fi

    elif has_cmd pacman; then
        local needed=()
        pacman -Q base-devel &>/dev/null || needed+=(base-devel)
        pacman -Q cmake &>/dev/null      || needed+=(cmake)
        pacman -Q openssl &>/dev/null    || needed+=(openssl)

        if [[ $SKIP_OBS -eq 0 ]]; then
            pacman -Q obs-studio &>/dev/null || needed+=(obs-studio)
            pacman -Q ffmpeg &>/dev/null     || needed+=(ffmpeg)
            pacman -Q qt5-base &>/dev/null   || needed+=(qt5-base)
        fi

        if [[ ${#needed[@]} -gt 0 ]]; then
            info "Installing: ${needed[*]}"
            sudo pacman -S --noconfirm "${needed[@]}"
        else
            ok "All dependencies already installed"
        fi
    else
        warn "Unknown package manager. Install dependencies manually (see docs/BUILDING.md)."
    fi
}

install_deps_windows() {
    warn "Automatic dependency installation is not supported on Windows."
    warn "Please install dependencies manually:"
    echo "  - CMake:   https://cmake.org/download/"
    echo "  - OpenSSL: vcpkg install openssl:x64-windows"
    echo "  - FFmpeg:  vcpkg install ffmpeg:x64-windows"
    echo "  - Qt:      vcpkg install qt5:x64-windows"
    echo "  - OBS SDK: https://github.com/obsproject/obs-studio/releases"
    echo ""
    echo "Then re-run: ./setup.sh --no-deps"
}

install_deps() {
    if [[ $SKIP_DEPS -eq 1 ]]; then
        info "Skipping dependency installation (--no-deps)"
        return
    fi

    info "Checking dependencies..."

    case "$PLATFORM" in
        macos)   install_deps_macos ;;
        linux)   install_deps_linux ;;
        windows) install_deps_windows ;;
    esac
}

# ── Build CMAKE_PREFIX_PATH ──────────────────────────────────────────────

build_prefix_path() {
    local paths=()

    case "$PLATFORM" in
        macos)
            # OpenSSL (keg-only on Homebrew)
            local ssl_prefix
            ssl_prefix="$(brew --prefix openssl@3 2>/dev/null || true)"
            [[ -n "$ssl_prefix" ]] && paths+=("$ssl_prefix")

            # Qt6 (must match OBS 32+'s Qt version)
            for qt_pkg in qtbase qt@6 qt; do
                local qt_prefix
                qt_prefix="$(brew --prefix "$qt_pkg" 2>/dev/null || true)"
                if [[ -n "$qt_prefix" && -d "$qt_prefix" ]]; then
                    paths+=("$qt_prefix")
                    break
                fi
            done

            # OBS — only add if it's NOT OBS.app (to avoid Qt framework conflicts)
            if [[ -n "$OBS_PREFIX" && "$OBS_PREFIX" != */OBS.app/* ]]; then
                paths+=("$OBS_PREFIX")
            fi
            ;;
        linux)
            [[ -n "$OBS_PREFIX" ]] && paths+=("$OBS_PREFIX")
            ;;
    esac

    if [[ ${#paths[@]} -gt 0 ]]; then
        CMAKE_PREFIX_PATH=$(IFS=';'; echo "${paths[*]}")
    else
        CMAKE_PREFIX_PATH=""
    fi
}

# ── Configure ─────────────────────────────────────────────────────────────

configure() {
    info "Configuring build..."

    # Clean stale in-source CMake artifacts
    rm -f CMakeCache.txt cmake_install.cmake 2>/dev/null || true
    rm -rf CMakeFiles 2>/dev/null || true

    local cmake_args=(
        -S .
        -B "$BUILD_DIR"
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
        -DBUILD_SSP_CONNECTOR=ON
        -DSSP_BUILD_TESTS=ON
    )

    if [[ $SKIP_OBS -eq 1 ]]; then
        cmake_args+=(-DBUILD_OBS_PLUGINS=OFF)
    else
        cmake_args+=(-DBUILD_OBS_PLUGINS=ON)
    fi

    if [[ -n "$CMAKE_PREFIX_PATH" ]]; then
        cmake_args+=(-DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH")
    fi

    if [[ -n "$OBS_SDK_DIR" ]]; then
        cmake_args+=(-DOBS_SDK_DIR="$OBS_SDK_DIR")
    fi

    cmake "${cmake_args[@]}" 2>&1

    ok "Configuration complete"
}

# ── Build ─────────────────────────────────────────────────────────────────

build() {
    info "Building (${JOBS} jobs)..."
    cmake --build "$BUILD_DIR" -j "$JOBS" 2>&1
    ok "Build complete"
}

# ── Test ──────────────────────────────────────────────────────────────────

run_tests() {
    if [[ $SKIP_TESTS -eq 1 ]]; then
        info "Skipping tests (--no-tests)"
        return
    fi

    info "Running tests..."
    local test_bin="$BUILD_DIR/lib/ssp/test-ssp"
    if [[ -x "$test_bin" ]]; then
        "$test_bin"
    else
        warn "Test binary not found at $test_bin"
    fi
}

# ── Install OBS plugins ──────────────────────────────────────────────────

install_obs_plugins() {
    if [[ $SKIP_OBS -eq 1 || $INSTALL_PLUGINS -eq 0 ]]; then
        return
    fi

    info "Installing OBS plugins..."

    # Find built plugins
    local plugin_ext
    case "$PLATFORM" in
        macos)   plugin_ext="so" ;;
        linux)   plugin_ext="so" ;;
        windows) plugin_ext="dll" ;;
    esac

    local source_plugin="$BUILD_DIR/plugins/obs-ssp/obs-ssp.${plugin_ext}"
    local output_plugin="$BUILD_DIR/plugins/obs-ssp-output/obs-ssp-output.${plugin_ext}"

    if [[ ! -f "$source_plugin" && ! -f "$output_plugin" ]]; then
        warn "No OBS plugin binaries found. Skipping installation."
        return
    fi

    if [[ "$PLATFORM" == "macos" ]]; then
        # macOS OBS 32+ loads plugins as .plugin bundles from OBS.app/Contents/PlugIns/
        install_obs_plugin_bundle "obs-ssp" "$source_plugin"
        install_obs_plugin_bundle "obs-ssp-output" "$output_plugin"
    else
        # Linux/Windows: flat directory structure in user plugin dir
        install_obs_plugin_flat "obs-ssp" "$source_plugin"
        install_obs_plugin_flat "obs-ssp-output" "$output_plugin"
    fi
}

# Install a plugin as a macOS .plugin bundle into OBS.app
install_obs_plugin_bundle() {
    local name="$1"
    local binary="$2"

    if [[ ! -f "$binary" ]]; then
        return
    fi

    local obs_plugins_dir="/Applications/OBS.app/Contents/PlugIns"
    if [[ ! -d "$obs_plugins_dir" ]]; then
        warn "OBS.app PlugIns directory not found at $obs_plugins_dir"
        return
    fi

    local bundle="$obs_plugins_dir/${name}.plugin"

    # Create bundle structure
    mkdir -p "$bundle/Contents/MacOS"
    mkdir -p "$bundle/Contents/Resources/locale"

    # Copy binary (strip .so extension for bundle executable)
    cp "$binary" "$bundle/Contents/MacOS/$name"

    # Copy locale data
    cp data/locale/*.ini "$bundle/Contents/Resources/locale/"

    # Create Info.plist
    cat > "$bundle/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleDisplayName</key>
	<string>${name}</string>
	<key>CFBundleExecutable</key>
	<string>${name}</string>
	<key>CFBundleIdentifier</key>
	<string>com.obsproject.${name}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>${name}</string>
	<key>CFBundlePackageType</key>
	<string>BNDL</string>
	<key>CFBundleShortVersionString</key>
	<string>2.0.0</string>
	<key>CFBundleSignature</key>
	<string>????</string>
	<key>CFBundleSupportedPlatforms</key>
	<array>
		<string>MacOSX</string>
	</array>
	<key>LSMinimumSystemVersion</key>
	<string>12.0</string>
</dict>
</plist>
PLIST

    ok "Installed ${name}.plugin -> $obs_plugins_dir/"
}

# Install a plugin as flat directory (Linux/Windows)
install_obs_plugin_flat() {
    local name="$1"
    local binary="$2"

    if [[ ! -f "$binary" ]]; then
        return
    fi

    local dest="$OBS_PLUGIN_DIR/$name/bin"
    mkdir -p "$dest"
    cp "$binary" "$dest/"

    local locale_dest="$OBS_PLUGIN_DIR/$name/data/locale"
    mkdir -p "$locale_dest"
    cp data/locale/*.ini "$locale_dest/"

    ok "Installed $name -> $dest"
}

# ── Summary ───────────────────────────────────────────────────────────────

print_summary() {
    echo ""
    echo -e "${GREEN}${BOLD}Build complete!${NC}"
    echo ""
    echo "  Build artifacts in: $BUILD_DIR/"
    echo ""
    echo "  Core libraries:"
    echo "    $BUILD_DIR/lib/ssp/libssp_client.a"
    echo "    $BUILD_DIR/lib/ssp-server/libssp_server.a"
    echo ""
    echo "  CLI tool:"
    echo "    $BUILD_DIR/tools/ssp-connector/ssp-connector"
    echo ""

    if [[ $SKIP_OBS -eq 0 ]]; then
        echo "  OBS plugins:"
        echo "    $BUILD_DIR/plugins/obs-ssp/obs-ssp.${plugin_ext:-so}"
        echo "    $BUILD_DIR/plugins/obs-ssp-output/obs-ssp-output.${plugin_ext:-so}"

        if [[ $INSTALL_PLUGINS -eq 1 ]]; then
            echo ""
            echo "  Plugins installed to:"
            if [[ "$PLATFORM" == "macos" ]]; then
                echo "    /Applications/OBS.app/Contents/PlugIns/"
            else
                echo "    $OBS_PLUGIN_DIR/"
            fi
        fi
        echo ""
        echo "  Restart OBS Studio to load the new plugins."
    fi

    echo ""
}

# ── Main ──────────────────────────────────────────────────────────────────

main() {
    echo ""
    echo -e "${BOLD}OBS-SSP Suite v2.0.0 — Build & Install${NC}"
    echo ""

    detect_platform
    detect_jobs
    install_deps
    detect_obs
    download_obs_sdk
    build_prefix_path
    configure
    build
    run_tests
    install_obs_plugins
    print_summary
}

main
