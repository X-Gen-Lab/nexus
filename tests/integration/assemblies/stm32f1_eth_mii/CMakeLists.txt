cmake_minimum_required(VERSION 3.31)
project(nexus_f1_eth_mii_fixture LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/f107vc.toml"
    CACHE FILEPATH
    "F107 MB784 Ethernet software assembly"
)

if(NEXUS_SOURCE_ROOT)
    set(Nexus_DIR "${NEXUS_SOURCE_ROOT}/cmake")
endif()
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
get_target_property(fixture_source Nexus::Config NEXUS_SOURCE_DIR)
include("${fixture_source}/cmake/platform/ControllerModes.cmake")
nexus_controller_modes(frame_modes eth_frames)
set(consumer_source main.c)
if(
    "mii-vlan" IN_LIST frame_modes
    OR "mii-vlan-tx-sg" IN_LIST frame_modes
    OR "mii-vlan-tx-sg-ptp" IN_LIST frame_modes
)
    set(consumer_source vlan.c)
endif()
nexus_add_firmware(nexus_f1_eth_mii_consumer SOURCES "${consumer_source}")
nexus_target_warnings(nexus_f1_eth_mii_consumer STRICT)

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_target_property(fixture_config Nexus::Platform NEXUS_CONFIG_DIR)
set(retention_check "${fixture_source}/tools/measurement/retention.py")
set(retention_report "${CMAKE_CURRENT_BINARY_DIR}/bin/provider-retention.json")
set_property(
    TARGET nexus_f1_eth_mii_consumer
    APPEND
    PROPERTY LINK_DEPENDS "${retention_check}"
)
add_custom_command(
    TARGET nexus_f1_eth_mii_consumer
    POST_BUILD
    BYPRODUCTS "${retention_report}"
    COMMAND
        "${Python3_EXECUTABLE}" -B "${retention_check}" --elf
        "$<TARGET_FILE:nexus_f1_eth_mii_consumer>" --bindings
        "${fixture_config}/bindings.c" --resolved
        "${fixture_config}/resolved.json" --output "${retention_report}"
    VERBATIM
)
