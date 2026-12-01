# Select the exact bounded F1 SD memory block provider.
# Author: Nexus Team
if(f1_sdio)
    target_sources(nexus_soc_stm32f1 PRIVATE transport.c sd_block.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOBlock)
endif()
if("sdio-rx-dma-poll" IN_LIST f1_sdio OR "sdio-rx-dma-irq" IN_LIST f1_sdio)
    set(sdio_definitions NX_STM32F1_SDIO_4BIT=1 NX_STM32F1_SDIO_RX_DMA=1)
    if("sdio-rx-dma-irq" IN_LIST f1_sdio)
        list(APPEND sdio_definitions NX_STM32F1_SDIO_RX_DMA_IRQ=1)
    endif()
elseif("sdio-tx-dma-poll" IN_LIST f1_sdio OR "sdio-tx-dma-irq" IN_LIST f1_sdio)
    set(sdio_definitions NX_STM32F1_SDIO_4BIT=1 NX_STM32F1_SDIO_TX_DMA=1)
    if("sdio-tx-dma-irq" IN_LIST f1_sdio)
        list(APPEND sdio_definitions NX_STM32F1_SDIO_TX_DMA_IRQ=1)
    endif()
elseif("sdio-mmc-poll" IN_LIST f1_sdio)
    set(sdio_definitions NX_STM32F1_SDIO_MMC=1)
elseif(
    "sdio-cmd52-poll" IN_LIST f1_sdio
    OR "sdio-cmd53-read-poll" IN_LIST f1_sdio
    OR "sdio-cmd53-read-dma-poll" IN_LIST f1_sdio
    OR "sdio-cmd53-read-dma-irq" IN_LIST f1_sdio
    OR "sdio-cmd53-write-poll" IN_LIST f1_sdio
)
    set(sdio_definitions NX_STM32F1_SDIO_FUNCTION=1)
    if(
        "sdio-cmd53-read-poll" IN_LIST f1_sdio
        OR "sdio-cmd53-read-dma-poll" IN_LIST f1_sdio
        OR "sdio-cmd53-read-dma-irq" IN_LIST f1_sdio
    )
        list(
            APPEND sdio_definitions
            NX_STM32F1_SDIO_FUNCTION_PAYLOAD=1
            NX_STM32F1_SDIO_FUNCTION_READ=1
        )
        if(
            "sdio-cmd53-read-dma-poll" IN_LIST f1_sdio
            OR "sdio-cmd53-read-dma-irq" IN_LIST f1_sdio
        )
            list(APPEND sdio_definitions NX_STM32F1_SDIO_FUNCTION_RX_DMA=1)
        endif()
        if("sdio-cmd53-read-dma-irq" IN_LIST f1_sdio)
            list(APPEND sdio_definitions NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ=1)
        endif()
    elseif("sdio-cmd53-write-poll" IN_LIST f1_sdio)
        list(
            APPEND sdio_definitions
            NX_STM32F1_SDIO_FUNCTION_PAYLOAD=1
            NX_STM32F1_SDIO_FUNCTION_WRITE=1
        )
    endif()
    target_sources(nexus_soc_stm32f1 PRIVATE sdio_function.c)
elseif(
    "sdio-poll-4bit" IN_LIST f1_sdio
    OR "sdio-poll-4bit-write" IN_LIST f1_sdio
)
    set(sdio_definitions NX_STM32F1_SDIO_4BIT=1)
endif()
if(sdio_definitions)
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE ${sdio_definitions})
    set(f1_sdio_definitions "${sdio_definitions}" PARENT_SCOPE)
endif()
