# Real F403 SPL clock/timer algorithms execute against modeled external MMIO.
set(nexus_behavior_domain "soc;gd32f403")
set(gd403_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_spl "${gd403_sdk}/GD32F403_standard_peripheral")
nexus_google_test(
    gd32f403_system_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/system_test.cpp"
        "${gd403_soc}/system.c"
        "${gd403_spl}/Source/gd32f403_rcu.c"
        "${gd403_spl}/Source/gd32f403_timer.c"
    INCLUDES "${gd403_soc}" "${NEXUS_SOURCE_DIR}/arch/include" "${NEXUS_SOURCE_DIR}/io/include"
    LIBRARIES Nexus::Core
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f403_system_test)
target_include_directories(
    gd32f403_system_test
    SYSTEM
    PRIVATE "${gd403_sdk}/CMSIS/GD/GD32F403/Include" "${gd403_spl}/Include"
)
target_compile_options(
    gd32f403_system_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/nvic_model.h"
)
set_property(
    SOURCE
        "${gd403_spl}/Source/gd32f403_rcu.c"
        "${gd403_spl}/Source/gd32f403_timer.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
