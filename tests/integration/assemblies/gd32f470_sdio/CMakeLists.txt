cmake_minimum_required(VERSION 3.31)
project(gd32_sd_readonly LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "Exact SDHC selection"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32_sd_readonly SOURCES main.c)
nexus_target_warnings(gd32_sd_readonly STRICT)
