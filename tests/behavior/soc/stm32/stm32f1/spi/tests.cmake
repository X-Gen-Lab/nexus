# Exercise the selected STM32F1 SPI byte and transaction owners.
# Author: Nexus Team
set(f1_spi_dir "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1")
foreach(family IN ITEMS stm32f103 stm32f107)
    set(target "${family}_spi_contracts")
    if(family STREQUAL "stm32f107")
        set(selector STM32F107xC)
        set(irq_source)
        set(irq_contract)
    else()
        set(selector STM32F103xB)
        set(irq_source "${f1_spi_dir}/drivers/spi/spi_irq.c")
        set(irq_contract Nexus::IOSPIAsync)
    endif()
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/spi_test.cpp"
            "${f1_spi_dir}/drivers/gpio/gpio.c"
            "${f1_spi_dir}/drivers/spi/spi.c"
            ${irq_source}
        INCLUDES "${f1_spi_dir}" "${NEXUS_SOURCE_DIR}/io/private"
        LIBRARIES Nexus::Arch Nexus::CoreTime Nexus::IOSPITransaction ${irq_contract}
    )
    nexus_use_cmsis_core(${target})
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
            "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
    )
    target_compile_definitions(${target} PRIVATE "${selector}")
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/spi_model.h"
    )
endforeach()

nexus_google_test(
    stm32f103_spi_frames_contracts
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/spi_frames_test.cpp"
        "${f1_spi_dir}/drivers/gpio/gpio.c"
        "${f1_spi_dir}/drivers/spi/spi_frames.c"
    INCLUDES "${f1_spi_dir}" "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::Arch Nexus::CoreTime Nexus::IOSPIFrames
)
nexus_use_cmsis_core(stm32f103_spi_frames_contracts)
target_include_directories(
    stm32f103_spi_frames_contracts
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
)
target_compile_definitions(
    stm32f103_spi_frames_contracts
    PRIVATE STM32F103xB NX_STM32F1_SPI_FRAMES_CRC=1
)
target_compile_options(
    stm32f103_spi_frames_contracts
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/spi_model.h"
)
