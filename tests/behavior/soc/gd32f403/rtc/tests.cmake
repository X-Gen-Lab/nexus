# Retained GD32F403 counter/backup interface, including real SPL indexing.
set(nexus_behavior_domain "soc;gd32f403")
set(gd403_rtc_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_rtc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_rtc_spl "${gd403_rtc_sdk}/GD32F403_standard_peripheral")
nexus_google_test(
    gd32f403_rtc_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/rtc_test.cpp"
        "${gd403_rtc_soc}/drivers/rtc/counter.c"
        "${gd403_rtc_spl}/Source/gd32f403_bkp.c"
        "${gd403_rtc_spl}/Source/gd32f403_rcu.c"
    INCLUDES "${gd403_rtc_soc}" "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::IORTC Nexus::CoreTime Nexus::Arch
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f403_rtc_test)
target_compile_definitions(gd32f403_rtc_test PRIVATE NX_GD403_RTC_RAW_COUNTER=1)
target_include_directories(
    gd32f403_rtc_test
    SYSTEM
    PRIVATE
        "${gd403_rtc_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_rtc_spl}/Include"
)
target_compile_options(
    gd32f403_rtc_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
set_property(
    SOURCE
        "${gd403_rtc_spl}/Source/gd32f403_bkp.c"
        "${gd403_rtc_spl}/Source/gd32f403_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
