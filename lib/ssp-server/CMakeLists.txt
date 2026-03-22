project(ssp_server C)

find_package(OpenSSL REQUIRED)

add_library(ssp_server STATIC src/ssp_server.c)

target_include_directories(ssp_server
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../ssp/src    # ssp_platform.h
)

target_link_libraries(ssp_server
    PUBLIC  ssp_client
    PRIVATE OpenSSL::Crypto
)

target_compile_features(ssp_server PUBLIC c_std_11)

if(NOT WIN32)
    target_link_libraries(ssp_server PRIVATE pthread)
endif()
