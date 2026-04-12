#
# FindLibobs.cmake — Locate libobs for OBS Studio plugin development
#
# This module finds libobs headers and libraries. It checks:
#   1. Standard CMake paths (CMAKE_PREFIX_PATH, system paths)
#   2. OBS.app framework bundle on macOS
#   3. Downloaded OBS SDK headers (see setup.sh)
#
# Defines:
#   libobs_FOUND        - True if libobs was found
#   OBS::libobs         - Imported target for linking
#

# If already found via config mode, skip
if(TARGET OBS::libobs)
    set(libobs_FOUND TRUE)
    return()
endif()

# ── Search for headers ────────────────────────────────────────────────────

find_path(LIBOBS_INCLUDE_DIR
    NAMES obs.h obs-module.h
    PATH_SUFFIXES obs
    HINTS
        "${OBS_SDK_DIR}/include"
        "${CMAKE_SOURCE_DIR}/obs-sdk/include"
        "${CMAKE_SOURCE_DIR}/deps/obs-sdk/include"
        ENV OBS_SDK_DIR
    PATHS
        /usr/include
        /usr/local/include
        /opt/homebrew/include
)

# ── Search for library ────────────────────────────────────────────────────

set(_libobs_lib_found FALSE)

# Check for framework in OBS.app (macOS)
if(APPLE)
    set(_obs_framework "/Applications/OBS.app/Contents/Frameworks/libobs.framework")
    if(EXISTS "${_obs_framework}")
        set(_libobs_lib_found TRUE)
        set(LIBOBS_FRAMEWORK "${_obs_framework}")
    endif()
endif()

# Check for shared/static library
if(NOT _libobs_lib_found)
    find_library(LIBOBS_LIBRARY
        NAMES obs libobs
        PATH_SUFFIXES lib lib64 bin
        HINTS
            "${OBS_SDK_DIR}"
            "${CMAKE_SOURCE_DIR}/obs-sdk"
            ENV OBS_SDK_DIR
        PATHS
            /usr/lib
            /usr/local/lib
            /opt/homebrew/lib
    )
    if(LIBOBS_LIBRARY)
        set(_libobs_lib_found TRUE)
    endif()
endif()

# ── Validate ──────────────────────────────────────────────────────────────

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(libobs
    REQUIRED_VARS LIBOBS_INCLUDE_DIR
    FAIL_MESSAGE "Could not find libobs. Run ./setup.sh, set -DOBS_SDK_DIR=..., install libobs-dev, or build OBS from source."
)

if(NOT libobs_FOUND)
    return()
endif()

# ── Create imported target ────────────────────────────────────────────────

add_library(OBS::libobs INTERFACE IMPORTED)

target_include_directories(OBS::libobs INTERFACE "${LIBOBS_INCLUDE_DIR}")

if(LIBOBS_FRAMEWORK)
    # Link against the dylib inside the framework directly, rather than
    # using the framework path. This avoids adding -F <OBS Frameworks dir>
    # to compiler flags, which would cause OBS.app's bundled Qt runtime
    # frameworks (which lack headers) to shadow the real Qt SDK.
    set(_libobs_dylib "${LIBOBS_FRAMEWORK}/libobs")
    if(EXISTS "${_libobs_dylib}")
        target_link_libraries(OBS::libobs INTERFACE "${_libobs_dylib}")
    else()
        target_link_libraries(OBS::libobs INTERFACE "${LIBOBS_FRAMEWORK}")
    endif()
    # Add rpath so plugins can find libobs.framework at runtime
    get_filename_component(_obs_frameworks_dir "${LIBOBS_FRAMEWORK}" DIRECTORY)
    target_link_options(OBS::libobs INTERFACE "LINKER:-rpath,${_obs_frameworks_dir}")
elseif(LIBOBS_LIBRARY)
    target_link_libraries(OBS::libobs INTERFACE "${LIBOBS_LIBRARY}")
endif()

# OBS modules need these defines
target_compile_definitions(OBS::libobs INTERFACE
    $<$<BOOL:${APPLE}>:OS_MACOS>
    $<$<BOOL:${WIN32}>:OS_WINDOWS>
    $<$<BOOL:${UNIX}>:$<$<NOT:$<BOOL:${APPLE}>>:OS_LINUX>>
)

# OBS 32+ on non-x86 platforms uses SIMDE for SSE compatibility.
# Detect and add it to include paths.
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|i[3-6]86)$")
    find_path(SIMDE_INCLUDE_DIR
        NAMES simde/x86/sse2.h
        HINTS
            ENV SIMDE_DIR
        PATHS
            /opt/homebrew/include
            /usr/include
            /usr/local/include
    )
    if(SIMDE_INCLUDE_DIR)
        # Use -idirafter so SIMDE's broad include dir (e.g. /opt/homebrew/include)
        # doesn't shadow Qt6 framework headers with Qt5 headers on the same path.
        target_compile_options(OBS::libobs INTERFACE "-idirafter${SIMDE_INCLUDE_DIR}")
    else()
        message(WARNING "SIMDE not found — OBS headers may fail to compile on this architecture. "
                        "Install via: brew install simde (macOS) or apt install libsimde-dev (Linux)")
    endif()
    mark_as_advanced(SIMDE_INCLUDE_DIR)
endif()

# Generate obsconfig.h if not present (normally created by OBS's cmake build).
# Plugins only need the defines to exist, not meaningful paths.
set(_obsconfig "${LIBOBS_INCLUDE_DIR}/obsconfig.h")
if(NOT EXISTS "${_obsconfig}")
    file(WRITE "${_obsconfig}"
        "#pragma once\n"
        "#define OBS_DATA_PATH \"obs-studio/data\"\n"
        "#define OBS_PLUGIN_PATH \"obs-studio/plugins\"\n"
        "#define OBS_PLUGIN_DESTINATION \"obs-plugins\"\n"
        "#define OBS_INSTALL_PREFIX \"/usr/local\"\n"
        "#define OBS_RELEASE_CANDIDATE 0\n"
        "#define OBS_BETA 0\n"
    )
endif()

mark_as_advanced(LIBOBS_INCLUDE_DIR LIBOBS_LIBRARY LIBOBS_FRAMEWORK)
