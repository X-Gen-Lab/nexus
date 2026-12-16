# Production EXMC and original SPL algorithms with modeled external registers.
set(nexus_behavior_domain "soc;gd32f4xx;sdram")
set(gd_exmc_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_exmc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_exmc_spl "${gd_exmc_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f4xx_sdram_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/sdram_test.cpp"
        "${gd_exmc_soc}/drivers/exmc/sdram.c"
        "${gd_exmc_spl}/Source/gd32f4xx_gpio.c"
        "${gd_exmc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_exmc_spl}/Source/gd32f4xx_exmc.c"
        "${gd_exmc_soc}/drivers/tli/tli.c"
        "${gd_exmc_spl}/Source/gd32f4xx_tli.c"
    LIBRARIES Nexus::CoreTime Nexus::IODisplay Nexus::IOExternalBus Nexus::IOMemoryWindow Nexus::Arch
    INCLUDES "${gd_exmc_soc}/drivers/exmc" "${gd_exmc_soc}/private"
        "${gd_exmc_soc}/drivers/tli"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f4xx_sdram_test)
target_compile_definitions(gd32f4xx_sdram_test PRIVATE GD32F470)
target_include_directories(
    gd32f4xx_sdram_test
    SYSTEM
    PRIVATE "${gd_exmc_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_exmc_spl}/Include"
)
target_compile_options(
    gd32f4xx_sdram_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
target_link_options(gd32f4xx_sdram_test PRIVATE -Wl,--gc-sections)
# SPL's unchanged unsigned-long masks target ILP32; host MMIO is LP64.
set_property(
    SOURCE
        "${gd_exmc_spl}/Source/gd32f4xx_gpio.c"
        "${gd_exmc_spl}/Source/gd32f4xx_rcu.c"
        "${gd_exmc_spl}/Source/gd32f4xx_exmc.c"
        "${gd_exmc_spl}/Source/gd32f4xx_tli.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
