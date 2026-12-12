cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f4xx_startup LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "Selected GD32F4xx assembly"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32f4xx_startup SOURCES main.c)
nexus_target_warnings(nexus_gd32f4xx_startup STRICT)
