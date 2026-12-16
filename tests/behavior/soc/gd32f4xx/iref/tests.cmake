# Production IREF and original SPL algorithms with modeled external registers.
set(nexus_behavior_domain "soc;gd32f4xx;iref")
set(gd_iref_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_iref_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_iref_spl "${gd_iref_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f4xx_iref_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/iref_test.cpp"
        "${gd_iref_soc}/drivers/iref/iref.c"
        "${gd_iref_soc}/drivers/iref/iref_trim.c"
        "${gd_iref_spl}/Source/gd32f4xx_gpio.c"
        "${gd_iref_spl}/Source/gd32f4xx_rcu.c"
        "${gd_iref_spl}/Source/gd32f4xx_iref.c"
    LIBRARIES Nexus::IOCurrentRef Nexus::Arch
    INCLUDES "${gd_iref_soc}/include" "${gd_iref_soc}/drivers/iref" "${gd_iref_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f4xx_iref_test)
target_compile_definitions(gd32f4xx_iref_test PRIVATE GD32F407)
target_include_directories(
    gd32f4xx_iref_test
    SYSTEM
    PRIVATE "${gd_iref_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_iref_spl}/Include"
)
target_compile_options(
    gd32f4xx_iref_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
target_link_options(gd32f4xx_iref_test PRIVATE -Wl,--gc-sections)
# SPL's unchanged unsigned-long masks target ILP32; host MMIO is LP64.
set_property(
    SOURCE
        "${gd_iref_spl}/Source/gd32f4xx_gpio.c"
        "${gd_iref_spl}/Source/gd32f4xx_rcu.c"
        "${gd_iref_spl}/Source/gd32f4xx_iref.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
