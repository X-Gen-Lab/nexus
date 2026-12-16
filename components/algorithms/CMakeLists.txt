# Scalar algorithms are opt-in and retain no execution/OS state.
# Author: Nexus Team
if(NOT TARGET Nexus::Config)
    # In a standalone C project the application owns the ABI and toolchain.
    get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    set(manifest "${root}/.nexus-source-sdk.json")
    if(EXISTS "${manifest}" OR IS_SYMLINK "${manifest}")
        # A relocated SDK still requires the normal source and revision checks.
        include("${root}/cmake/NexusConfig.cmake")
        # Watch the installed inputs for edits. Only nexus_scalar selects sources.
        file(
            GLOB inputs
            "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/include/nexus/algorithms/*.h"
        )
        set_property(
            DIRECTORY
            APPEND
            PROPERTY
                CMAKE_CONFIGURE_DEPENDS
                    "${manifest}"
                    "${root}/core/include/nexus/core/status.h"
                    ${inputs}
        )
    elseif(NEXUS_EXPECTED_SOURCE_REVISION OR DEFINED Nexus_SOURCE_REVISION)
        message(FATAL_ERROR "Missing expected Nexus source SDK manifest")
    endif()
    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)
endif()

function(nexus_scalar target alias)
    cmake_parse_arguments(PARSE_ARGV 2 ALG "MATH" "" "")
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${ALG_UNPARSED_ARGUMENTS})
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
    if(ALG_MATH AND NOT MSVC)
        target_link_libraries(${target} PRIVATE m)
    endif()
    add_library(Nexus::${alias} ALIAS ${target})
endfunction()

nexus_scalar(nexus_algorithms_crc AlgorithmsCRC src/crc.c)
nexus_scalar(nexus_algorithms_endian AlgorithmsEndian src/endian.c)
nexus_scalar(nexus_algorithms_numeric AlgorithmsNumeric src/numeric.c)
nexus_scalar(nexus_algorithms_filter AlgorithmsFilter MATH src/filter.c)
nexus_scalar(nexus_algorithms_pid AlgorithmsPID MATH src/control.c src/pid.c)
nexus_scalar(nexus_algorithms_calibration AlgorithmsCalibration src/calibration.c)
nexus_scalar(nexus_algorithms_motion AlgorithmsMotion MATH src/motion.c)
nexus_scalar(nexus_algorithms_attitude AlgorithmsAttitude MATH src/attitude.c)
target_link_libraries(
    nexus_algorithms_attitude
    PRIVATE Nexus::AlgorithmsCalibration
)

# Keep operators with no separate consumer in the explicit full profile.
nexus_scalar(nexus_algorithms Algorithms MATH
    src/statistics.c src/interpolation.c src/dsp.c
)
target_link_libraries(
    nexus_algorithms
    PUBLIC
        Nexus::AlgorithmsCRC
        Nexus::AlgorithmsEndian
        Nexus::AlgorithmsNumeric
        Nexus::AlgorithmsFilter
        Nexus::AlgorithmsPID
        Nexus::AlgorithmsCalibration
        Nexus::AlgorithmsMotion
        Nexus::AlgorithmsAttitude
)
if(TARGET Nexus::Config)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmsis_dsp/CMSISDSP.cmake")
endif()
