# Exercise both reviewed NVIC widths with the same production mailbox code.
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
set(gd_can_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_can_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_can_shared "${NEXUS_SOURCE_DIR}/io/private/bxcan")
set(gd_can_model "${NEXUS_SOURCE_DIR}/tests/support/native/drivers")
foreach(gd_can_device IN ITEMS GD32F405 GD32F470)
    string(TOLOWER "${gd_can_device}" gd_can_lower)
    set(gd_can_target "nexus_${gd_can_lower}_can_test")
    nexus_google_test(${gd_can_target}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/can_test.cpp" "${gd_can_soc}/drivers/can/can.c"
            "${gd_can_shared}/can_controller.c" "${gd_can_model}/can.c"
        INCLUDES "${gd_can_soc}" "${gd_can_soc}/private" "${gd_can_shared}" "${gd_can_model}"
            "${NEXUS_SOURCE_DIR}/io/private" "${NEXUS_SOURCE_DIR}/arch/include"
        LIBRARIES Nexus::IOCAN Nexus::IOWake Nexus::Core
    )
    nexus_use_cmsis_core(${gd_can_target})
    target_include_directories(
        ${gd_can_target}
        SYSTEM
        PRIVATE
            "${gd_can_sdk}/CMSIS/GD/GD32F4xx/Include"
            "${gd_can_sdk}/GD32F4xx_standard_peripheral/Include"
    )
    target_compile_definitions(
        ${gd_can_target}
        PRIVATE ${gd_can_device} NEXUS_CLOCK_APB1_HZ=16000000U
    )
    target_compile_options(
        ${gd_can_target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
    )
endforeach()
