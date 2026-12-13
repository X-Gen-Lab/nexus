# Build the exact selected F103 update DMA owner.
# Author: Nexus Team
if("dma-burst" IN_LIST f1_timer_sequence)
    if(NEXUS_EXACT_PART STREQUAL "STM32F103RBT6")
        nexus_controller_modes(sequence_modes timer_sequence TIM1)
    elseif(NEXUS_EXACT_PART STREQUAL "STM32F103ZET6")
        nexus_controller_modes(sequence_modes timer_sequence TIM8)
    endif()
    if(NOT "dma-burst" IN_LIST sequence_modes)
        message(
            FATAL_ERROR
            "Timer sequence requires F103RB TIM1 or F103ZE TIM8"
        )
    endif()
    target_sources(nexus_soc_stm32f1 PRIVATE sequence.c)
    target_link_libraries(
        nexus_soc_stm32f1
        PRIVATE Nexus::IOTimerSequence Nexus::CoreRequest
    )
endif()
