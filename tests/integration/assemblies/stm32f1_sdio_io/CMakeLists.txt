cmake_minimum_required(VERSION 3.31)
project(nexus_f103ze_sdio_io_fixture LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/ze-1bit.toml"
    CACHE FILEPATH
    "F103ZE software SDIO function assembly"
)

if(NEXUS_SOURCE_ROOT)
    set(Nexus_DIR "${NEXUS_SOURCE_ROOT}/cmake")
endif()
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_f103ze_sdio_io_consumer SOURCES main.c)
nexus_target_warnings(nexus_f103ze_sdio_io_consumer STRICT)
nexus_controller_modes(block_modes block)
if("sdio-cmd53-read-poll" IN_LIST block_modes)
    target_compile_definitions(
        nexus_f103ze_sdio_io_consumer
        PRIVATE FIXTURE_MAX_BLOCK_BYTES=512U
    )
elseif("sdio-cmd53-write-poll" IN_LIST block_modes)
    target_compile_definitions(
        nexus_f103ze_sdio_io_consumer
        PRIVATE FIXTURE_MAX_BLOCK_BYTES=32U
    )
endif()

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_target_property(fixture_source Nexus::Config NEXUS_SOURCE_DIR)
get_target_property(fixture_config Nexus::Platform NEXUS_CONFIG_DIR)
set(retention_check "${fixture_source}/tools/measurement/retention.py")
set(retention_report "${CMAKE_CURRENT_BINARY_DIR}/bin/provider-retention.json")
set_property(
    TARGET nexus_f103ze_sdio_io_consumer
    APPEND
    PROPERTY LINK_DEPENDS "${retention_check}"
)
add_custom_command(
    TARGET nexus_f103ze_sdio_io_consumer
    POST_BUILD
    BYPRODUCTS "${retention_report}"
    COMMAND
        "${Python3_EXECUTABLE}" -B "${retention_check}" --elf
        "$<TARGET_FILE:nexus_f103ze_sdio_io_consumer>" --bindings
        "${fixture_config}/bindings.c" --resolved
        "${fixture_config}/resolved.json" --output "${retention_report}"
    VERBATIM
)
