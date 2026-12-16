# Real F403 SPL clock/timer algorithms execute against modeled external MMIO.
set(nexus_behavior_domain "soc;gd32f403")
set(gd403_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_spl "${gd403_sdk}/GD32F403_standard_peripheral")
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
function(gd403_system_test target)
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/system_test.cpp"
            "${gd403_soc}/system.c"
            "${gd403_spl}/Source/gd32f403_rcu.c"
            "${gd403_spl}/Source/gd32f403_timer.c"
            ${ARGN}
        INCLUDES
            "${gd403_soc}" "${NEXUS_SOURCE_DIR}/arch/include"
            "${NEXUS_SOURCE_DIR}/io/include"
        LIBRARIES nexus_platform_lifecycle_model Nexus::CoreFault
    )
    nexus_use_cmsis_core(${target})
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE "${gd403_sdk}/CMSIS/GD/GD32F403/Include" "${gd403_spl}/Include"
    )
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/nvic_model.h"
    )
endfunction()

gd403_system_test(gd32f403_system_test)
gd403_system_test(gd32f403_clock_168_test "${gd403_soc}/clock_168.c")
target_compile_definitions(gd32f403_clock_168_test PRIVATE NX_GD403_PLL168=1)
set_property(
    SOURCE
        "${gd403_spl}/Source/gd32f403_rcu.c"
        "${gd403_spl}/Source/gd32f403_timer.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
