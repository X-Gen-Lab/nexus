# Exercise the F103 TIM1 UPDATE fixed-channel DMA owner.
# Author: Nexus Team
nexus_google_test(
    stm32f103_timer_sequence
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/sequence_test.cpp"
        "${f1_dir}/drivers/gpio/gpio.c"
        "${f1_dir}/drivers/timer_sequence/tim1.c"
    INCLUDES "${f1_dir}" "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::Arch Nexus::Core Nexus::IOGPIO Nexus::IOTimerSequence
)
nexus_use_cmsis_core(stm32f103_timer_sequence)
target_include_directories(
    stm32f103_timer_sequence
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
        "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
)
target_compile_definitions(stm32f103_timer_sequence PRIVATE STM32F103xB)
target_compile_options(
    stm32f103_timer_sequence
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/sequence_model.h"
)
