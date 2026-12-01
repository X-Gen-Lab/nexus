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
