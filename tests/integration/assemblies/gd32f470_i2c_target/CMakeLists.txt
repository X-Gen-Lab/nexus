# Exact GD32F470ZGT6 model fixtures for the public I2C0 target contract.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f470_i2c_target LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "I2C target reference assembly"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32f470_i2c_target SOURCES main.c)
nexus_target_warnings(nexus_gd32f470_i2c_target STRICT)
nexus_controller_modes(target_modes i2c_target)
if("target-tx-irq" IN_LIST target_modes)
    target_compile_definitions(nexus_gd32f470_i2c_target PRIVATE TX_FIXTURE=1)
endif()
