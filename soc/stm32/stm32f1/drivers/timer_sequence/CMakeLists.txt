# Build the selected F103RB TIM1 update DMA owner.
# Author: Nexus Team
if("dma-burst" IN_LIST f1_timer_sequence)
    target_sources(nexus_soc_stm32f1 PRIVATE tim1.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOTimerSequence)
endif()
