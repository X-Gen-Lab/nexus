# The actual direct owner and supplier algorithms share only modeled MMIO.
set(nexus_behavior_domain "soc;gd32f4xx;dac")
set(gd_dac_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_dac_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_dac_spl "${gd_dac_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f4xx_dac_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/dac_test.cpp"
        "${gd_dac_soc}/drivers/dac/dac.c"
        "${gd_dac_soc}/drivers/dac/dac_timer.c"
        "${gd_dac_spl}/Source/gd32f4xx_timer.c"
        "${gd_dac_spl}/Source/gd32f4xx_dac.c"
        "${gd_dac_spl}/Source/gd32f4xx_gpio.c"
        "${gd_dac_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::CoreTime Nexus::IODAC Nexus::Arch
    INCLUDES "${gd_dac_soc}/drivers/dac" "${gd_dac_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f4xx_dac_test)
target_compile_definitions(gd32f4xx_dac_test PRIVATE GD32F470)
target_include_directories(
    gd32f4xx_dac_test
    SYSTEM
    PRIVATE "${gd_dac_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_dac_spl}/Include"
)
target_compile_options(
    gd32f4xx_dac_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/dac_model.h"
)
target_link_options(gd32f4xx_dac_test PRIVATE -Wl,--gc-sections)
# The unchanged supplier targets ILP32; its host-only mask operations are LP64.
set_property(
    SOURCE
        "${gd_dac_spl}/Source/gd32f4xx_timer.c"
        "${gd_dac_spl}/Source/gd32f4xx_dac.c"
        "${gd_dac_spl}/Source/gd32f4xx_gpio.c"
        "${gd_dac_spl}/Source/gd32f4xx_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
