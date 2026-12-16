# Exercise the STM32F103ZE finite and staged I2S2 master receive owners.
# Author: Nexus Team
set(f1_i2s_dir "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f1")
nexus_google_test(
    stm32f103_i2s2_rx_contracts
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/i2s2_rx_test.cpp"
        "${f1_i2s_dir}/drivers/gpio/gpio.c"
        "${f1_i2s_dir}/drivers/audio/i2s2_rx.c"
    INCLUDES "${f1_i2s_dir}" "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::Arch Nexus::CoreRequest Nexus::CoreTime Nexus::IOAudio Nexus::IOGPIO Nexus::IODMA
)
nexus_use_cmsis_core(stm32f103_i2s2_rx_contracts)
target_include_directories(
    stm32f103_i2s2_rx_contracts
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
)
target_compile_definitions(
    stm32f103_i2s2_rx_contracts
    PRIVATE STM32F103xE NX_STM32F1_I2S2_RX_BLOCKS=1
)
target_compile_options(
    stm32f103_i2s2_rx_contracts
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
