file(GLOB SOURCES "*.cpp" "audio/*.cpp")

idf_component_register(
    SRCS ${SOURCES}
    INCLUDE_DIRS "."
    EMBED_TXTFILES "web/index.html"
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_timer lwip
             esp_hw_support esp_driver_i2s esp_driver_gpio driver
)

# The vendored libraries trip warnings that newer GCC treats as errors.
idf_build_set_property(COMPILE_OPTIONS "-Wno-error;-Wno-sizeof-array-div;-Wno-overloaded-virtual" APPEND)

set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)
set(BELL_DISABLE_SINKS ON CACHE BOOL "" FORCE)
set(BELL_DISABLE_CODECS ON CACHE BOOL "" FORCE)
set(BELL_DISABLE_MQTT ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../cspot/cspot" ${CMAKE_CURRENT_BINARY_DIR}/cspot)

target_link_libraries(${COMPONENT_LIB} PUBLIC cspot)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20)
