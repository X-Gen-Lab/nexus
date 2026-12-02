set(gd403_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_spl "${gd403_sdk}/GD32F403_standard_peripheral")
nexus_google_test(gd32f403_fwdgt_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/fwdgt_test.cpp"
        "${gd403_soc}/drivers/fwdgt/fwdgt.c"
        "${gd403_spl}/Source/gd32f403_fwdgt.c"
    LIBRARIES Nexus::IOWatchdog Nexus::Arch
    INCLUDES "${gd403_soc}" "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f403_fwdgt_test)
target_compile_definitions(gd32f403_fwdgt_test PRIVATE GD32F403)
target_include_directories(
    gd32f403_fwdgt_test
    SYSTEM
    PRIVATE "${gd403_sdk}/CMSIS/GD/GD32F403/Include" "${gd403_spl}/Include"
)
target_compile_options(
    gd32f403_fwdgt_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/fwdgt_model.h"
)
target_link_options(
    gd32f403_fwdgt_test
    PRIVATE "-Wl,--wrap=fwdgt_enable,--wrap=fwdgt_counter_reload"
)
