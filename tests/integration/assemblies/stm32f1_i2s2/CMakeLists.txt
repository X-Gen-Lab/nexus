cmake_minimum_required(VERSION 3.31)
project(nexus_stm32f1_i2s2_reference LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/f103ze-i2s2.toml"
    CACHE FILEPATH
    "STM32F103ZE I2S provider fixture assembly"
)

if(NEXUS_SOURCE_ROOT)
    set(Nexus_DIR "${NEXUS_SOURCE_ROOT}/cmake")
endif()
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
cmake_path(GET NEXUS_ASSEMBLY_FILE FILENAME assembly_name)
if(assembly_name STREQUAL "f103ze-i2s2-rx.toml")
    set(fixture_source_file main_rx.c)
elseif(assembly_name STREQUAL "f103ze-i2s2-rx-blocks.toml")
    set(fixture_source_file main_rx_blocks.c)
elseif(assembly_name STREQUAL "f103ze-i2s3-tx-blocks.toml")
    set(fixture_source_file main_tx_blocks.c)
else()
    set(fixture_source_file main.c)
endif()
nexus_add_firmware(nexus_stm32f1_i2s2_consumer SOURCES "${fixture_source_file}")
nexus_target_warnings(nexus_stm32f1_i2s2_consumer STRICT)

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_target_property(fixture_source Nexus::Config NEXUS_SOURCE_DIR)
get_target_property(fixture_config Nexus::Platform NEXUS_CONFIG_DIR)
set(retention_check "${fixture_source}/tools/measurement/retention.py")
set(retention_report "${CMAKE_CURRENT_BINARY_DIR}/bin/provider-retention.json")
set_property(
    TARGET nexus_stm32f1_i2s2_consumer
    APPEND
    PROPERTY LINK_DEPENDS "${retention_check}"
)
add_custom_command(
    TARGET nexus_stm32f1_i2s2_consumer
    POST_BUILD
    BYPRODUCTS "${retention_report}"
    COMMAND
        "${Python3_EXECUTABLE}" -B "${retention_check}" --elf
        "$<TARGET_FILE:nexus_stm32f1_i2s2_consumer>" --bindings
        "${fixture_config}/bindings.c" --resolved
        "${fixture_config}/resolved.json" --output "${retention_report}"
    VERBATIM
)
