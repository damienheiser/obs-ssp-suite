cmake_minimum_required(VERSION 3.16)

add_library(obs-ssp MODULE
    obs-ssp.cpp
    obs-ssp-source.cpp
    ffmpeg-decode.c
    ssp-mdns.cpp
    ssp-controller.cpp
    controller/cameraconfig.cpp
    controller/cameracontroller.cpp
)

target_include_directories(obs-ssp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

find_package(libobs REQUIRED)
find_package(FFmpeg REQUIRED COMPONENTS avcodec avutil)
find_qt(COMPONENTS Widgets Core Network)

target_link_libraries(obs-ssp PRIVATE
    OBS::libobs
    ssp_client
    FFmpeg::avcodec
    FFmpeg::avutil
    Qt::Core
    Qt::Widgets
    Qt::Network
    mdns
)

target_compile_features(obs-ssp PRIVATE cxx_std_17)

target_compile_options(obs-ssp PRIVATE
    $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
)

set_target_properties(obs-ssp PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
    PREFIX ""
    SUFFIX ".so"
)

target_compile_definitions(obs-ssp PRIVATE ENABLE_HEVC)

# Use OBS plugin helper macros if available
if(COMMAND set_target_properties_plugin)
    set_target_properties_plugin(obs-ssp PROPERTIES OUTPUT_NAME obs-ssp)
endif()
