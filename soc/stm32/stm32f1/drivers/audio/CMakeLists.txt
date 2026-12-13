# STM32F103ZE I2S master modes.
# Author: Nexus Team
if("master-tx" IN_LIST f1_audio OR "master-tx-blocks" IN_LIST f1_audio)
    target_sources(nexus_soc_stm32f1 PRIVATE i2s_tx.c)
    target_link_libraries(
        nexus_soc_stm32f1
        PRIVATE Nexus::IOAudio Nexus::CoreRequest
    )
endif()
if("master-tx-blocks" IN_LIST f1_audio)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NX_STM32F1_I2S_TX_BLOCKS=1
    )
endif()
if("master-rx" IN_LIST f1_audio OR "master-rx-blocks" IN_LIST f1_audio)
    target_sources(nexus_soc_stm32f1 PRIVATE i2s2_rx.c)
    target_link_libraries(
        nexus_soc_stm32f1
        PRIVATE Nexus::IOAudio Nexus::CoreRequest
    )
endif()
if("master-rx-blocks" IN_LIST f1_audio)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NX_STM32F1_I2S2_RX_BLOCKS=1
    )
endif()
