# Optional control kernels retain caller-owned state and explicit execution.
# Author: Nexus Team
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if(TARGET Nexus::AlgorithmsMotion)
    get_target_property(motion Nexus::AlgorithmsMotion SOURCE_DIR)
    file(REAL_PATH "${motion}" motion)
    file(REAL_PATH "${root}/components/algorithms" expected)
    if(NOT motion STREQUAL expected)
        message(FATAL_ERROR "Control and Motion require the same Nexus source")
    endif()
endif()
if(NOT TARGET Nexus::Config)
    set(manifest "${root}/.nexus-source-sdk.json")
    if(EXISTS "${manifest}" OR IS_SYMLINK "${manifest}")
        # The algorithms subdirectory verifies the SDK if added below.
        if(TARGET Nexus::AlgorithmsMotion)
            include("${root}/cmake/NexusConfig.cmake")
        endif()
        # Watch the installed sources. Only leaf targets select compiled units.
        file(
            GLOB_RECURSE inputs
            "${CMAKE_CURRENT_SOURCE_DIR}/*.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
            "${root}/core/include/*.h"
            "${root}/arch/include/*.h"
        )
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}" ${inputs}
        )
    elseif(
        NEXUS_EXPECTED_SOURCE_REVISION
        OR DEFINED Nexus_SOURCE_REVISION
        OR (
            root MATCHES "/share/nexus/src$"
            AND EXISTS "${root}/../../../lib/cmake/Nexus/NexusConfig.cmake"
        )
    )
        message(FATAL_ERROR "Missing expected Nexus source SDK manifest")
    endif()
    if(NOT TARGET Nexus::AlgorithmsMotion)
        add_subdirectory(
            "${root}/components/algorithms"
            algorithms
            EXCLUDE_FROM_ALL
        )
    endif()
    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)
endif()

function(nexus_control_kernel target)
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${ARGN})
    target_include_directories(
        ${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    if(TARGET Nexus::Config)
        nexus_apply_target_policy(${target})
        target_link_libraries(
            ${target}
            PUBLIC Nexus::CoreTypes
            PRIVATE nexus_build_options nexus_owned_warnings
        )
    else()
        target_include_directories(${target} PUBLIC "${root}/core/include")
    endif()
    if(NOT MSVC)
        target_link_libraries(${target} PRIVATE m)
    endif()
endfunction()

add_subdirectory(motor)
add_subdirectory(axis)
add_subdirectory(current)
add_subdirectory(modulation)
add_subdirectory(drive)
