# Real F4 finite-DMA providers share only an external CPU/time fixture.
foreach(dma_multi_kind uart spi)
    set(dma_multi_target
        "nexus_stm32f4_${dma_multi_kind}_multi_controller_test"
    )
    nexus_google_test(${dma_multi_target} STM32F4_LL
        SOURCES "${nexus_google_root}/soc/stm32/stm32f4/${dma_multi_kind}/${dma_multi_kind}_multi_controller_test.cpp"
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/${dma_multi_kind}/${dma_multi_kind}.c"
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/${dma_multi_kind}/${dma_multi_kind}_dma.c"
            "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4/model.c"
        LIBRARIES Nexus::IODMA Nexus::CoreTime
        INCLUDES "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/dma_multi_controller"
            "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
            "${NEXUS_SOURCE_DIR}/arch/include"
    )
    if(dma_multi_kind STREQUAL "spi")
        target_link_libraries(${dma_multi_target} PRIVATE Nexus::IOSPIAsync)
        target_sources(
            ${dma_multi_target}
            PRIVATE "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
        )
        target_include_directories(
            ${dma_multi_target}
            PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
        )
    else()
        target_link_libraries(${dma_multi_target} PRIVATE Nexus::IOUART)
        target_sources(
            ${dma_multi_target}
            PRIVATE
                "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
        )
    endif()
    target_compile_options(
        ${dma_multi_target}
        PRIVATE
            "-include${nexus_google_root}/soc/stm32/stm32f4/${dma_multi_kind}/${dma_multi_kind}_multi_controller_model.h"
    )
    target_include_directories(
        ${dma_multi_target}
        SYSTEM
        PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
    )
    target_compile_definitions(
        ${dma_multi_target}
        PRIVATE STM32F407xx NX_DMA_MULTI_STM32
    )
endforeach()
