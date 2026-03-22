project(ssp-connector C)

add_executable(ssp-connector ssp_connector_main.c)

target_include_directories(ssp-connector PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(ssp-connector PRIVATE ssp_client)
