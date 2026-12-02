cmake_minimum_required(VERSION 3.31)
project(gd32f403_exti LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "External GPIO interrupts"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32f403_exti SOURCES main.c)
nexus_target_warnings(gd32f403_exti STRICT)
