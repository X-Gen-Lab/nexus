# Build the selected F103 one-pulse owners.
# Author: Nexus Team
if("one-pulse" IN_LIST f1_timer_pulse)
    target_sources(nexus_soc_stm32f1 PRIVATE pulse.c)
    target_link_libraries(
        nexus_soc_stm32f1
        PRIVATE Nexus::IOTimerPulse Nexus::CoreRequest
    )
    nexus_controller_modes(f1_tim1_pulse timer_pulse TIM1)
    if("one-pulse" IN_LIST f1_tim1_pulse)
        target_compile_definitions(
            nexus_soc_stm32f1
            PRIVATE NX_STM32F1_TIMER_PULSE_SYNC=1
        )
    endif()
endif()
