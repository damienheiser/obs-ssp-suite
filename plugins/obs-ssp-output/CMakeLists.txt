project(obs-ssp-output)

add_library(obs-ssp-output MODULE
    obs-ssp-output.cpp
    obs-ssp-output-impl.cpp
    ssp-mdns-announce.cpp
)

target_include_directories(obs-ssp-output PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(obs-ssp-output PRIVATE cxx_std_17)

find_package(libobs REQUIRED)

target_link_libraries(obs-ssp-output PRIVATE
    OBS::libobs
    ssp_server
    mdns
)

target_compile_definitions(obs-ssp-output PRIVATE ENABLE_HEVC)

if(OS_MACOS)
    set_target_properties(obs-ssp-output PROPERTIES
        PREFIX ""
        SUFFIX ".so"
    )
endif()

if(COMMAND setup_plugin_target)
    setup_plugin_target(obs-ssp-output)
elseif(COMMAND set_target_properties_plugin)
    set_target_properties_plugin(obs-ssp-output PROPERTIES OUTPUT_NAME obs-ssp-output)
endif()
