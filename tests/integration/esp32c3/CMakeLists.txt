# Build only the vendor components reached from this consumer.
cmake_minimum_required(VERSION 3.22)
set(PROJECT_VER "component-probe")
set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")
include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
idf_build_set_property(MINIMAL_BUILD ON)
project(nexus_c3_probe)

# Read the kernel configuration already selected by IDF. Never edit sdkconfig.
if(
    DEFINED NEXUS_EXPECT_FREERTOS_HZ
    AND NOT NEXUS_EXPECT_FREERTOS_HZ STREQUAL CONFIG_FREERTOS_HZ
)
    message(
        FATAL_ERROR
        "FreeRTOS tick conflicts with the ESP-IDF configuration"
    )
endif()
