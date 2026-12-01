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
get_target_property(fixture_config Nexus::Platform NEXUS_CONFIG_DIR)
set(fixture_unit_bytes_multiple 4)
if(
    "sdio-cmd53-read-dma-poll" IN_LIST block_modes
    OR "sdio-cmd53-read-dma-irq" IN_LIST block_modes
)
    set(fixture_max_block_bytes 512)
    set(fixture_unit_bytes_multiple 512)
elseif("sdio-cmd53-read-poll" IN_LIST block_modes)
    set(fixture_max_block_bytes 512)
elseif("sdio-cmd53-write-poll" IN_LIST block_modes)
    set(fixture_max_block_bytes 32)
endif()
if(DEFINED fixture_max_block_bytes)
    file(READ "${fixture_config}/resolved.json" fixture_resolved)
    string(
        JSON fixture_max_blocks
        GET "${fixture_resolved}"
        controllers
        0
        max_blocks
    )
    target_compile_definitions(
        nexus_f103ze_sdio_io_consumer
        PRIVATE
            FIXTURE_MAX_BLOCK_BYTES=${fixture_max_block_bytes}U
            FIXTURE_MAX_BLOCKS=${fixture_max_blocks}U
            FIXTURE_UNIT_BYTES_MULTIPLE=${fixture_unit_bytes_multiple}U
    )
endif()

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_target_property(fixture_source Nexus::Config NEXUS_SOURCE_DIR)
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
