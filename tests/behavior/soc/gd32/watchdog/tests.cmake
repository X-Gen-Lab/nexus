# F470 AHB/APB and irreversible FWDGT behavior against the locked SPL.
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
set(gd_wd_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_wd_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_wd_spl "${gd_wd_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(nexus_gd32f470_watchdog_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/watchdog_test.cpp"
        "${gd_wd_soc}/drivers/watchdog/watchdog.c"
        "${gd_wd_spl}/Source/gd32f4xx_fwdgt.c"
    LIBRARIES Nexus::IOWatchdog Nexus::Arch
    INCLUDES "${gd_wd_soc}/drivers/watchdog" "${gd_wd_soc}/private"
)
target_include_directories(
    nexus_gd32f470_watchdog_test
    SYSTEM
    PRIVATE "${gd_wd_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_wd_spl}/Include"
)
nexus_use_cmsis_core(nexus_gd32f470_watchdog_test)
target_compile_definitions(nexus_gd32f470_watchdog_test PRIVATE GD32F470)
target_compile_options(
    nexus_gd32f470_watchdog_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/watchdog_model.h"
)
