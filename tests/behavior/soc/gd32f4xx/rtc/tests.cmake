# Production RTC and original SPL algorithms with modeled external registers.
set(nexus_behavior_domain "soc;gd32f4xx;rtc")
set(gd_rtc_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_rtc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_rtc_spl "${gd_rtc_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f4xx_rtc_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/rtc_test.cpp"
        "${gd_rtc_soc}/drivers/rtc/rtc.c"
        "${gd_rtc_spl}/Source/gd32f4xx_pmu.c"
        "${gd_rtc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_rtc_spl}/Source/gd32f4xx_rtc.c"
    LIBRARIES Nexus::IORTC Nexus::Arch
    INCLUDES "${gd_rtc_soc}/drivers/rtc" "${gd_rtc_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f4xx_rtc_test)
target_compile_definitions(
    gd32f4xx_rtc_test
    PRIVATE GD32F470 NX_GD470_RTC_ALARM_B=1 NX_GD470_RTC_SMOOTH=1
)
target_include_directories(
    gd32f4xx_rtc_test
    SYSTEM
    PRIVATE "${gd_rtc_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_rtc_spl}/Include"
)
target_compile_options(
    gd32f4xx_rtc_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/rtc_model.h"
)
target_link_options(gd32f4xx_rtc_test PRIVATE -Wl,--gc-sections)
# SPL's unchanged unsigned-long masks target ILP32; host MMIO is LP64.
set_property(
    SOURCE
        "${gd_rtc_spl}/Source/gd32f4xx_pmu.c"
        "${gd_rtc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_rtc_spl}/Source/gd32f4xx_rtc.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
