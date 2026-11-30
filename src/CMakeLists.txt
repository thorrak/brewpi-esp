FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS "." "displays" "wireless" "tplink" "rest"
    PRIV_REQUIRES espcoredump mbedtls esp_http_client
)
