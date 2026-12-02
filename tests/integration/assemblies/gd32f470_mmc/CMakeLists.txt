# MMC 4.2 fixed-card GD32F470ZGT6 software reference.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f470_mmc LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_LIST_DIR}/assembly.toml")
nexus_add_firmware(nexus_gd32f470_mmc SOURCES main.c)
nexus_target_warnings(nexus_gd32f470_mmc STRICT)
