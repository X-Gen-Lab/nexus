# Use the GD32 general timer and GPIO SPL against modeled pads and registers.
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
set(gd_pwm_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_pwm_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_pwm_spl "${gd_pwm_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(nexus_gd32f4xx_pwm_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/pwm_test.cpp" "${gd_pwm_soc}/drivers/pwm/pwm.c"
        "${gd_pwm_soc}/drivers/gpio/gpio.c" "${gd_pwm_spl}/Source/gd32f4xx_gpio.c"
    INCLUDES "${gd_pwm_soc}" "${gd_pwm_soc}/private" "${NEXUS_SOURCE_DIR}/io/private" "${NEXUS_SOURCE_DIR}/arch/include"
    LIBRARIES Nexus::IOTimer Nexus::Arch
)
nexus_use_cmsis_core(nexus_gd32f4xx_pwm_test)
target_include_directories(
    nexus_gd32f4xx_pwm_test
    SYSTEM
    PRIVATE "${gd_pwm_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_pwm_spl}/Include"
)
target_compile_definitions(nexus_gd32f4xx_pwm_test PRIVATE GD32F470)
target_compile_options(
    nexus_gd32f4xx_pwm_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
target_link_options(nexus_gd32f4xx_pwm_test PRIVATE -Wl,--gc-sections)
set_property(
    SOURCE "${gd_pwm_spl}/Source/gd32f4xx_gpio.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
