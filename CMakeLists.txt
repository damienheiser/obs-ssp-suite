cmake_minimum_required(VERSION 3.16...3.26)

project(obs-ssp-suite VERSION 2.0.0)

set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)

option(ENABLE_QT "Use Qt functionality" ON)
option(BUILD_OBS_PLUGINS "Build OBS Studio plugins" ON)
option(BUILD_SSP_CONNECTOR "Build standalone ssp-connector CLI" OFF)
option(SSP_BUILD_TESTS "Build SSP protocol unit tests" OFF)

# CMake module path
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake/Modules")

# Platform detection
if(APPLE)
    set(OS_MACOS ON)
elseif(WIN32)
    set(OS_WINDOWS ON)
elseif(UNIX)
    set(OS_LINUX ON)
endif()

# Third-party
add_subdirectory(thirdpty/mdns)

# Libraries
add_subdirectory(lib/ssp)
add_subdirectory(lib/ssp-server)

# OBS Plugins
if(BUILD_OBS_PLUGINS)
    # OBS cmake infrastructure (from obs-ssp original project)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/cmake/common/bootstrap.cmake")
        include(cmake/common/bootstrap.cmake NO_POLICY_SCOPE)
    endif()
    include(compilerconfig OPTIONAL)
    include(defaults OPTIONAL)
    include(helpers OPTIONAL)

    add_subdirectory(plugins/obs-ssp)
    add_subdirectory(plugins/obs-ssp-output)
endif()

# CLI tool
if(BUILD_SSP_CONNECTOR)
    add_subdirectory(tools/ssp-connector)
endif()
