cmake_minimum_required(VERSION 3.31)
project(gd32_timer_inputs LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "TIMER3 capture and TIMER4 quadrature"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32_timer_inputs SOURCES main.c)
nexus_target_warnings(gd32_timer_inputs STRICT)
