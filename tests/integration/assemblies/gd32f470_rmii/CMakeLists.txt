cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f470_rmii LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "GD32F470 RMII assembly"
)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32f470_rmii SOURCES main.c LIBRARIES Nexus::DP83848)
nexus_target_warnings(nexus_gd32f470_rmii STRICT)

get_target_property(fixture_root Nexus::Config NEXUS_SOURCE_DIR)
include("${fixture_root}/cmake/platform/ControllerModes.cmake")
nexus_controller_modes(ethernet_modes eth)
if("raw-rmii-msc" IN_LIST ethernet_modes)
    target_compile_definitions(
        nexus_gd32f470_rmii
        PRIVATE FIXTURE_ETH_COUNTERS=1
    )
endif()
if("raw-rmii-wum" IN_LIST ethernet_modes)
    target_compile_definitions(nexus_gd32f470_rmii PRIVATE FIXTURE_ETH_MAGIC=1)
endif()
nexus_controller_modes(frame_modes eth_frames)
if("rmii-vlan-sg-ptp" IN_LIST frame_modes)
    target_compile_definitions(nexus_gd32f470_rmii PRIVATE FIXTURE_ETH_PTP=1)
    target_sources(nexus_gd32f470_rmii PRIVATE timestamp.c)
endif()
