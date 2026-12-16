# Real F403 STOP owner with a modeled WFI boundary and Platform transitions.
set(nexus_behavior_domain "soc;gd32f403")
set(gd403_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
nexus_google_test(
    gd32f403_stop_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/stop_test.cpp" "${gd403_soc}/stop.c"
    LIBRARIES Nexus::ClockDomain Nexus::Platform Nexus::IOContract Nexus::Arch
    INCLUDES "${gd403_soc}" "${gd403_soc}/include"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f403_stop_test)
nexus_gd32_scs(gd32f403_stop_test)
target_compile_options(
    gd32f403_stop_test
    PRIVATE
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_include_directories(
    gd32f403_stop_test
    SYSTEM
    PRIVATE
        "${gd403_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_sdk}/GD32F403_standard_peripheral/Include"
)
