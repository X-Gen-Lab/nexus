cmake_minimum_required(VERSION 3.31)
project(nexus_gd32_family_matrix LANGUAGES C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(
    Nexus
    CONFIG
    REQUIRED
    PATHS "${NEXUS_SOURCE_ROOT}/cmake"
    NO_DEFAULT_PATH
)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(nexus_gd32_family_consumer SOURCES main.c)
nexus_target_warnings(nexus_gd32_family_consumer STRICT)
if(NEXUS_GD32_MATRIX_FAULT)
    nexus_add_fault_m4_entry()
    target_sources(nexus_gd32_family_consumer PRIVATE fault_profile.c)
    target_link_libraries(
        nexus_gd32_family_consumer
        PRIVATE Nexus::FaultM4Entry
    )
    set(fault_layout "${CMAKE_CURRENT_LIST_DIR}/fault_noinit.ld")
    target_link_options(
        nexus_gd32_family_consumer
        BEFORE
        PRIVATE "LINKER:-T,${fault_layout}"
    )
    set_property(
        TARGET nexus_gd32_family_consumer
        APPEND
        PROPERTY LINK_DEPENDS "${fault_layout}"
    )
endif()
foreach(kind IN ITEMS BSS ROM)
    if(NEXUS_GD32_MATRIX_${kind}_BYTES)
        target_compile_definitions(
            nexus_gd32_family_consumer
            PRIVATE
                "NX_GD32_MATRIX_${kind}_BYTES=${NEXUS_GD32_MATRIX_${kind}_BYTES}"
        )
    endif()
endforeach()
if(NEXUS_GD32_MATRIX_GPIO)
    target_compile_definitions(
        nexus_gd32_family_consumer
        PRIVATE NX_GD32_MATRIX_GPIO=1
    )
endif()

if(NEXUS_GD32_MATRIX_DEBUG_HOLD)
    target_link_libraries(
        nexus_gd32_family_consumer
        PRIVATE Nexus::GD32DebugHold
    )
    target_compile_definitions(
        nexus_gd32_family_consumer
        PRIVATE NX_GD32_MATRIX_DEBUG_HOLD=1
    )
endif()
