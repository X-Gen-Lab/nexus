# Exact PE2 open-drain firmware fixtures for two GD32 GPIO IP variants.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_gd32_gpio_open_drain LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/f470.toml"
    CACHE FILEPATH
    "GPIO electrical reference assembly"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32_gpio_open_drain SOURCES main.c)
nexus_target_warnings(nexus_gd32_gpio_open_drain STRICT)
