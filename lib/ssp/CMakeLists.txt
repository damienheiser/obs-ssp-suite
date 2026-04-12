project(ssp_client C)

find_package(OpenSSL REQUIRED)

add_library(ssp_client STATIC
    src/ssp.c
    src/ssp_ringbuf.c
    src/ssp_spsc_queue.c
)

target_include_directories(ssp_client
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(ssp_client PUBLIC OpenSSL::Crypto)

# C11 required for atomics
target_compile_features(ssp_client PUBLIC c_std_11)

if(SSP_BUILD_TESTS)
    add_executable(test-ssp tests/test_ssp.c)
    target_link_libraries(test-ssp PRIVATE ssp_client)
endif()
