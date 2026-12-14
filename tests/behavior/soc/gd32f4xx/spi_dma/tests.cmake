set(soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(shared "${soc}/../common/spi_words")
set(sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(spl "${sdk}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f470_spi_dma_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/spi_dma_test.cpp"
        "${soc}/drivers/spi/dma.c" "${soc}/drivers/spi/pads.c"
        "${shared}/spi.c" "${shared}/gd_spi_core_ops.c"
        "${spl}/Source/gd32f4xx_spi.c" "${spl}/Source/gd32f4xx_rcu.c"
        "${spl}/Source/gd32f4xx_dma.c"
    LIBRARIES Nexus::IOSPIAsync Nexus::CoreTime Nexus::IODMA Nexus::Arch
    INCLUDES "${soc}" "${soc}/private" "${soc}/drivers/spi" "${shared}" "${NEXUS_SOURCE_DIR}/io/private"
)
target_include_directories(
    gd32f470_spi_dma_test
    SYSTEM
    PRIVATE "${sdk}/CMSIS/GD/GD32F4xx/Include" "${spl}/Include"
)
nexus_use_cmsis_core(gd32f470_spi_dma_test)
nexus_gd32_scs(gd32f470_spi_dma_test)
target_compile_definitions(gd32f470_spi_dma_test PRIVATE GD32F470)
target_compile_options(
    gd32f470_spi_dma_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/nvic_model.h"
)
set_property(
    SOURCE
        "${spl}/Source/gd32f4xx_spi.c"
        "${spl}/Source/gd32f4xx_rcu.c"
        "${spl}/Source/gd32f4xx_dma.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
