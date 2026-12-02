cmake_minimum_required(VERSION 3.31)
project(nexus_gd32_direct_dac LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "Exact DAC selection"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32_direct_dac SOURCES main.c)
nexus_target_warnings(nexus_gd32_direct_dac STRICT)
