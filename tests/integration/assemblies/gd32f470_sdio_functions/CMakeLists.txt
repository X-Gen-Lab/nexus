cmake_minimum_required(VERSION 3.31)
project(gd32_sdio_function_public LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "Exact one-bit pure SDIO I/O profile"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32_sdio_function_public SOURCES main.c)
nexus_target_warnings(gd32_sdio_function_public STRICT)
