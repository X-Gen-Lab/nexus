# Host behavior tests use the ordinary platform targets and pinned framework.
# Author: Nexus Team
if(CMAKE_CROSSCOMPILING OR NOT NEXUS_SOC_FAMILY STREQUAL "native")
    message(FATAL_ERROR "GoogleTest/GoogleMock require the Native test profile")
endif()
include("${NEXUS_SOURCE_DIR}/tests/cmake/GoogleTest.cmake")
include("${NEXUS_SOURCE_DIR}/tests/cmake/CMSISHostModel.cmake")
nexus_host_google_test()
set(nexus_google_root "${CMAKE_CURRENT_SOURCE_DIR}")
include("${NEXUS_SOURCE_DIR}/tests/cmake/BehaviorTest.cmake")
add_custom_target(nexus_google_contracts)

# Include domain entries in one scope so model source properties stay explicit.
foreach(
    nexus_behavior_domain
    core
    arch
    components
    io
    os
)
    include("${nexus_google_root}/${nexus_behavior_domain}/tests.cmake")
endforeach()
set(nexus_behavior_domain soc)
include("${nexus_google_root}/soc/gd32/can/tests.cmake")
include("${nexus_google_root}/soc/gd32/crc/tests.cmake")
include("${nexus_google_root}/soc/gd32/watchdog/tests.cmake")
include("${nexus_google_root}/soc/gd32/pwm/tests.cmake")
include("${nexus_google_root}/soc/gd32/identity/tests.cmake")
include("${nexus_google_root}/soc/gd32/debug_hold/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/gpio/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/exti/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/spi_quad/tests.cmake")
include("${nexus_google_root}/soc/gd32/spi_words/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/system/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/fwdgt/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/stop/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/uart/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/flash/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/i2c/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/adc/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/audio/tests.cmake")
include("${nexus_google_root}/soc/gd32f403/rtc/tests.cmake")
include("${nexus_google_root}/soc/gd32f4xx/tests.cmake")
include("${nexus_google_root}/soc/stm32/stm32f4/tests.cmake")
include("${nexus_google_root}/soc/stm32/stm32f4/shared_models.cmake")
include("${nexus_google_root}/soc/stm32/stm32f1/tests.cmake")
include("${NEXUS_SOURCE_DIR}/tests/cmake/GooglePlan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/soc/gd32f4xx/usbfs/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/soc/gd32f4xx/usbhs/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/soc/gd32f4xx/usbhost/tests.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/soc/gd32f4xx/dci/tests.cmake")
