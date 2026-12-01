# Compile the selected SPI owner only when the application selects it.
# Author: Nexus Team
if(
    "short-poll" IN_LIST f1_spi
    OR "dma" IN_LIST f1_spi
    OR "irq-transfer" IN_LIST f1_spi
)
    target_sources(nexus_soc_stm32f1 PRIVATE "${CMAKE_CURRENT_LIST_DIR}/spi.c")
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOSPI Nexus::IOGPIO)
endif()
if("irq-transfer" IN_LIST f1_spi)
    if(NOT NEXUS_EXACT_PART STREQUAL "STM32F103RBT6")
        message(FATAL_ERROR "SPI2 interrupt transfer requires exact F103RB")
    endif()
    target_sources(
        nexus_soc_stm32f1
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}/spi_irq.c"
    )
endif()
if("irq-frames" IN_LIST f1_spi)
    if(NOT NEXUS_EXACT_PART STREQUAL "STM32F103RBT6")
        message(FATAL_ERROR "SPI2 frames require exact F103RB")
    endif()
    set(frames_source "${CMAKE_CURRENT_LIST_DIR}/spi_frames.c")
    target_sources(nexus_soc_stm32f1 PRIVATE "${frames_source}")
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOSPI)
    file(READ "${NEXUS_CONFIG_DIR}/resolved.json" frames_selection)
    string(JSON count LENGTH "${frames_selection}" controllers)
    math(EXPR last "${count} - 1")
    foreach(index RANGE "${last}")
        string(JSON mode GET "${frames_selection}" controllers "${index}" mode)
        if(mode STREQUAL "irq-frames")
            string(
                JSON polynomial
                GET "${frames_selection}"
                controllers
                "${index}"
                frames
                crc_polynomial
            )
            if(polynomial)
                set_property(
                    SOURCE "${frames_source}" TARGET_DIRECTORY nexus_soc_stm32f1
                    APPEND
                    PROPERTY COMPILE_DEFINITIONS NX_STM32F1_SPI_FRAMES_CRC=1
                )
            endif()
            break()
        endif()
    endforeach()
endif()
if("dma" IN_LIST f1_spi)
    target_sources(
        nexus_soc_stm32f1
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}/spi_dma.c"
    )
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IODMA)
    file(READ "${NEXUS_CONFIG_DIR}/resolved.json" f1_spi_selection)
    string(JSON count LENGTH "${f1_spi_selection}" controllers)
    math(EXPR last "${count} - 1")
    foreach(index RANGE "${last}")
        string(
            JSON face
            ERROR_VARIABLE face_error
            GET "${f1_spi_selection}"
            controllers
            "${index}"
            interface_kind
        )
        if(face STREQUAL "spi_dma_transaction")
            target_compile_definitions(
                nexus_soc_stm32f1
                PRIVATE NX_STM32F1_SPI_DMA_SEQUENCE=1
            )
            break()
        endif()
    endforeach()
endif()
