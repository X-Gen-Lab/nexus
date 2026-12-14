# Scalar algorithms are opt-in and retain no execution/OS state.
# Author: Nexus Team
function(nexus_scalar target alias)
    cmake_parse_arguments(PARSE_ARGV 2 ALG "MATH" "" "")
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${ALG_UNPARSED_ARGUMENTS})
    nexus_apply_target_policy(${target})
    target_include_directories(
        ${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(
        ${target}
        PUBLIC Nexus::CoreTypes
        PRIVATE nexus_build_options nexus_owned_warnings
    )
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
include("${CMAKE_CURRENT_SOURCE_DIR}/cmsis_dsp/CMSISDSP.cmake")
