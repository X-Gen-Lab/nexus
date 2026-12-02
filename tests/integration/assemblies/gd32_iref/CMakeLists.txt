cmake_minimum_required(VERSION 3.31)
project(nexus_gd32_iref LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
if(NOT DEFINED NEXUS_ASSEMBLY_FILE)
    set(NEXUS_ASSEMBLY_FILE "${CMAKE_CURRENT_LIST_DIR}/low.toml")
endif()
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
if(DEFINED NEXUS_EXAMPLE_IREF_TRIM_CODE)
    nexus_add_firmware(nexus_gd32_iref SOURCES trim.c)
    target_link_libraries(nexus_gd32_iref PRIVATE Nexus::GD32IrefTrim)
    target_compile_definitions(
        nexus_gd32_iref
        PRIVATE NX_EXAMPLE_IREF_TRIM_CODE=${NEXUS_EXAMPLE_IREF_TRIM_CODE}
    )
else()
    nexus_add_firmware(nexus_gd32_iref SOURCES main.c)
endif()
nexus_target_warnings(nexus_gd32_iref STRICT)
