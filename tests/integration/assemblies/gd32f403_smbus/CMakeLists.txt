cmake_minimum_required(VERSION 3.31)
project(gd32f403_smbus LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "Assembly"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32f403_smbus SOURCES "${CMAKE_CURRENT_LIST_DIR}/../gd32_smbus/host.c")
target_link_libraries(gd32f403_smbus PRIVATE Nexus::SMBus Nexus::GD32SmbusHost)
nexus_target_warnings(gd32f403_smbus STRICT)
