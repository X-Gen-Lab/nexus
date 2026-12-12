# External read-only EEPROM application and its C++17 ABI consumer.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_eeprom_consumer LANGUAGES C CXX ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
foreach(language c cpp)
    nexus_add_firmware(eeprom_${language}
        SOURCES main.${language} application.c
        LIBRARIES Nexus::AT24C02
    )
    nexus_target_warnings(eeprom_${language} STRICT)
endforeach()
target_compile_options(
    eeprom_cpp
    PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>"
)
get_target_property(sdk_root Nexus::Config NEXUS_SOURCE_DIR)
get_target_property(config_root Nexus::Platform NEXUS_CONFIG_DIR)
file(WRITE "${CMAKE_BINARY_DIR}/resolved-sdk.txt" "${sdk_root}")
file(WRITE "${CMAKE_BINARY_DIR}/resolved-config.txt" "${config_root}")
