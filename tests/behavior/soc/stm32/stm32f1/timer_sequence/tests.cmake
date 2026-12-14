# Exercise the exact F103 update fixed-channel DMA owners.
# Author: Nexus Team
function(f1_timer_sequence_test target part)
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/sequence_test.cpp"
            "${f1_dir}/drivers/gpio/gpio.c"
            "${f1_dir}/drivers/timer_sequence/sequence.c"
        INCLUDES "${f1_dir}" "${NEXUS_SOURCE_DIR}/io/private"
        LIBRARIES Nexus::Arch Nexus::CoreRequest Nexus::CoreTime Nexus::IOGPIO Nexus::IOTimerSequence
    )
    nexus_use_cmsis_core(${target})
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1/Include"
            "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal/Inc"
    )
    target_compile_definitions(${target} PRIVATE ${part})
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/sequence_model.h"
    )
endfunction()

f1_timer_sequence_test(stm32f103_timer_sequence STM32F103xB)
f1_timer_sequence_test(stm32f103ze_timer_sequence STM32F103xE)
