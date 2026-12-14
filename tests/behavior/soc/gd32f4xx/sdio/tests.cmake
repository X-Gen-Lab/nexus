# The actual direct owner and supplier algorithms share only modeled MMIO.
set(nexus_behavior_domain "soc;gd32f4xx;sdio")
set(gd_sdio_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_sdio_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_sdio_spl "${gd_sdio_sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f4xx_sdio_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/sdio_test.cpp"
        "${gd_sdio_soc}/drivers/sdio/sdio.c"
        "${gd_sdio_soc}/drivers/sdio/sdio_dma.c"
        "${gd_sdio_spl}/Source/gd32f4xx_sdio.c"
        "${gd_sdio_spl}/Source/gd32f4xx_gpio.c"
        "${gd_sdio_spl}/Source/gd32f4xx_rcu.c"
        "${gd_sdio_spl}/Source/gd32f4xx_dma.c"
    LIBRARIES Nexus::CoreTime Nexus::IOBlockAsync Nexus::IODMA Nexus::Arch
    INCLUDES "${gd_sdio_soc}/drivers/sdio" "${gd_sdio_soc}/private"
        "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f4xx_sdio_test)
nexus_gd32_scs(gd32f4xx_sdio_test)
target_compile_definitions(
    gd32f4xx_sdio_test
    PRIVATE GD32F470 NX_GD32_SDIO_MMC=1
)
target_include_directories(
    gd32f4xx_sdio_test
    SYSTEM
    PRIVATE "${gd_sdio_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd_sdio_spl}/Include"
)
target_compile_options(
    gd32f4xx_sdio_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/sdio_model.h"
)
target_link_options(gd32f4xx_sdio_test PRIVATE -Wl,--gc-sections)
# The unchanged supplier targets ILP32; its host-only mask operations are LP64.
set_property(
    SOURCE
        "${gd_sdio_spl}/Source/gd32f4xx_sdio.c"
        "${gd_sdio_spl}/Source/gd32f4xx_gpio.c"
        "${gd_sdio_spl}/Source/gd32f4xx_rcu.c"
        "${gd_sdio_spl}/Source/gd32f4xx_dma.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
