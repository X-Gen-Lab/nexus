cmake_minimum_required(VERSION 3.31)
project(gd32_spi_words LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/f470.toml"
    CACHE FILEPATH
    "Synchronous SPI0 and SPI1 word transfers"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32_spi_words SOURCES main.c)
nexus_target_warnings(gd32_spi_words STRICT)
