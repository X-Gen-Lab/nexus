# Production ADC and original SPL algorithms with modeled external registers.
set(nexus_behavior_domain "soc;gd32f4xx;adc")
set(gd_adc_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_adc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_adc_spl "${gd_adc_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f470_adc_finite_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/finite_test.cpp"
        "${gd_adc_soc}/drivers/adc/adc.c"
        "${gd_adc_soc}/drivers/adc/finite.c"
        "${gd_adc_soc}/../common/adc/single.c"
        "${gd_adc_spl}/Source/gd32f4xx_gpio.c"
        "${gd_adc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_adc_spl}/Source/gd32f4xx_adc.c"
    LIBRARIES Nexus::CoreTime Nexus::IOADCStream Nexus::IODMA Nexus::Arch
    INCLUDES "${gd_adc_soc}/../common/adc" "${gd_adc_soc}/drivers/adc" "${gd_adc_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/tests/cmake/CMSISHostModel.cmake")
nexus_use_cmsis_core(gd32f470_adc_finite_test)
target_compile_definitions(gd32f470_adc_finite_test PRIVATE GD32F470)
target_include_directories(
    gd32f470_adc_finite_test
    SYSTEM
    PRIVATE "${gd_adc_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_adc_spl}/Include"
)
target_compile_options(
    gd32f470_adc_finite_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
target_link_options(gd32f470_adc_finite_test PRIVATE -Wl,--gc-sections)
# SPL's unchanged unsigned-long masks target ILP32; host MMIO is LP64.
set_property(
    SOURCE
        "${gd_adc_spl}/Source/gd32f4xx_gpio.c"
        "${gd_adc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_adc_spl}/Source/gd32f4xx_adc.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
