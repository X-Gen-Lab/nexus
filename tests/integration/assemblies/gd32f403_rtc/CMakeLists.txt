# Exact GD32F403ZET6 retained backup consumer.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f403_retained_backup LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
if(NOT NEXUS_ASSEMBLY_FILE)
    set(NEXUS_ASSEMBLY_FILE "${CMAKE_CURRENT_LIST_DIR}/assembly.toml")
endif()
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32f403_retained_backup SOURCES main.c)
nexus_target_warnings(nexus_gd32f403_retained_backup STRICT)
