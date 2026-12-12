include("${NEXUS_SOURCE_DIR}/drivers/ip/Engines.cmake")
include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
set(gd_private "${gd_engine}/private")
set(gd_vendor_includes
    "${gd_sdk}/CMSIS/GD/GD32F4xx/Include"
    "${gd_sdk}/GD32F4xx_standard_peripheral/Include"
)
set(gd_vendor_sources
    "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_rcu.c"
    "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_timer.c"
)
set(gd_sources ${gd_identity})
if(
    "eth" IN_LIST NEXUS_SELECTED_KINDS
    OR "eth_frames" IN_LIST NEXUS_SELECTED_KINDS
)
    nexus_controller_modes(gd_eth_modes eth)
    if("raw-rmii-wum" IN_LIST gd_eth_modes)
        list(APPEND gd_sources "${gd_engine}/drivers/ethernet/wake.c")
    endif()
    if("raw-rmii-msc" IN_LIST gd_eth_modes)
        list(APPEND gd_sources "${gd_engine}/drivers/ethernet/msc.c")
    endif()
    list(APPEND gd_sources "${gd_engine}/drivers/ethernet/raw.c")
endif()
if("usb_device" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_modes(gd_usb_modes usb_device)
    if(
        "device-hs-fs" IN_LIST gd_usb_modes
        OR "device-hs-ulpi" IN_LIST gd_usb_modes
    )
        set(gd_usb_cold "hs_device.c")
        list(APPEND gd_sources "${gd_engine}/drivers/usb/hs_io.c")
        set(gd_usb_define NX_DWC_GD32F470_HS=1)
    else()
        set(gd_usb_cold "device.c")
        set(gd_usb_define NX_DWC_GD32F470_FS=1)
    endif()
    list(APPEND gd_sources "${gd_engine}/drivers/usb/${gd_usb_cold}")
    list(
        APPEND gd_vendor_includes
        "${gd_sdk}/GD32F4xx_usb_library/driver/Include"
    )
endif()
if("usb_host" IN_LIST NEXUS_SELECTED_KINDS)
    list(
        APPEND gd_sources
        "${gd_engine}/drivers/usb/host.c"
        "${gd_engine}/drivers/usb/hs_io.c"
    )
    list(
        APPEND gd_vendor_includes
        "${gd_sdk}/GD32F4xx_usb_library/driver/Include"
    )
endif()
nexus_controller_names(gd_gpio_ports gpio)
if(
    "timer_capture" IN_LIST NEXUS_SELECTED_KINDS
    OR "encoder" IN_LIST NEXUS_SELECTED_KINDS
)
    list(APPEND gd_sources "${gd_engine}/drivers/timer_input/timer_input.c")
endif()
if("timer_capture" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_pad_banks(gd_capture_ports timer_capture)
    list(APPEND gd_gpio_ports ${gd_capture_ports})
    list(APPEND gd_sources "${gd_engine}/drivers/timer_capture/capture.c")
endif()
if("encoder" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_pad_banks(gd_encoder_ports encoder)
    list(APPEND gd_gpio_ports ${gd_encoder_ports})
    list(APPEND gd_sources "${gd_engine}/drivers/encoder/encoder.c")
endif()
if("pwm_group" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_pad_banks(gd_group_ports pwm_group)
    list(APPEND gd_gpio_ports ${gd_group_ports})
    list(
        APPEND gd_sources
        "${gd_engine}/drivers/pwm_group/group.c"
        "${gd_engine}/drivers/advanced_pwm/advanced_pwm.c"
    )
endif()
if("advanced_pwm" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_pad_banks(gd_pair_ports advanced_pwm)
    list(APPEND gd_gpio_ports ${gd_pair_ports})
    list(APPEND gd_sources "${gd_engine}/drivers/advanced_pwm/advanced_pwm.c")
endif()
if("exti" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_vendor_includes "${gd_engine}/../common/exti")
    nexus_controller_pad_banks(gd_exti_ports exti)
    list(APPEND gd_gpio_ports ${gd_exti_ports})
    list(
        APPEND gd_sources
        "${gd_engine}/drivers/exti/exti.c"
        "${gd_engine}/../common/exti/gd_exti_ops.c"
    )
endif()
set(gd_uart_selected 0)
set(gd_uart_rx_only FALSE)
set(gd_dma1_selected 0)
if("capture" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_dma1_selected 1)
    list(APPEND gd_gpio_ports GPIOA GPIOB GPIOC)
    list(APPEND gd_sources "${gd_engine}/drivers/dci/dci.c")
    nexus_controller_modes(gd_capture_modes capture)
    if(
        "raw-blocks" IN_LIST gd_capture_modes
        OR "jpeg-blocks" IN_LIST gd_capture_modes
    )
        list(APPEND gd_sources "${gd_engine}/drivers/dci/blocks.c")
    endif()
endif()
nexus_controller_modes(gd_uart_modes uart)
if("rx-dma-idle" IN_LIST gd_uart_modes)
    set(gd_dma1_selected 1)
    set(gd_uart_rx_only TRUE)
    list(APPEND gd_sources "${gd_engine}/drivers/uart/dma_rx.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_dma.c"
    )
endif()
if("dma-tx" IN_LIST gd_uart_modes)
    set(gd_dma1_selected 1)
    list(APPEND gd_sources "${gd_engine}/drivers/uart/dma_tx.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_dma.c"
    )
endif()
if("gpio" IN_LIST NEXUS_SELECTED_KINDS OR "pwm" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/gpio/gpio.c")
endif()
if("uart" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_uart_selected 1)
    list(APPEND gd_gpio_ports GPIOA)
    if(NOT gd_uart_rx_only)
        list(APPEND gd_sources "${gd_engine}/../common/uart/uart.c")
    endif()
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_usart.c"
    )
endif()
if("display" IN_LIST NEXUS_SELECTED_KINDS)
    list(
        APPEND gd_gpio_ports
        GPIOA
        GPIOB
        GPIOC
        GPIOD
        GPIOF
        GPIOG
    )
    list(APPEND gd_sources "${gd_engine}/drivers/tli/tli.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_tli.c"
    )
endif()
set(gd_exmc_uses_syscfg FALSE)
if("external_bus" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_exmc_uses_syscfg TRUE)
    list(APPEND gd_gpio_ports GPIOD)
    nexus_controller_modes(gd_exmc_modes external_bus)
    nexus_controller_names(gd_exmc_names external_bus)
    if("sdram-controller" IN_LIST gd_exmc_modes)
        list(APPEND gd_gpio_ports GPIOC GPIOE GPIOF GPIOG)
        list(APPEND gd_sources "${gd_engine}/drivers/exmc/sdram.c")
    elseif("external-memory" IN_LIST gd_exmc_modes)
        list(APPEND gd_gpio_ports GPIOE GPIOG)
        list(APPEND gd_sources "${gd_engine}/drivers/exmc/nand.c")
    elseif("EXMC_LCD" IN_LIST gd_exmc_names)
        list(APPEND gd_gpio_ports GPIOE GPIOG)
        list(
            APPEND gd_sources
            "${gd_engine}/drivers/exmc/exmc.c"
            "${gd_engine}/drivers/exmc/lcd8080.c"
        )
        set(gd_exmc_lcd ON)
    elseif("sqpi-psram" IN_LIST gd_exmc_modes)
        list(APPEND gd_sources "${gd_engine}/drivers/exmc/sqpi.c")
    else()
        list(APPEND gd_gpio_ports GPIOE GPIOF GPIOG)
        list(APPEND gd_sources "${gd_engine}/drivers/exmc/exmc.c")
    endif()
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_exmc.c"
    )
endif()
if("adc" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_modes(gd_adc_modes adc)
    if("trigger-dma" IN_LIST gd_adc_modes)
        set(gd_dma1_selected 1)
        list(APPEND gd_sources "${gd_engine}/drivers/adc/finite.c")
    endif()
    list(
        APPEND gd_sources
        "${gd_engine}/drivers/adc/adc.c"
        "${gd_engine}/../common/adc/single.c"
    )
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_adc.c"
    )
endif()
if("rtc" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/rtc/rtc.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_rtc.c"
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_pmu.c"
    )
endif()
if("watchdog/FWDGT/independent" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    list(APPEND gd_sources "${gd_engine}/drivers/watchdog/watchdog.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_fwdgt.c"
    )
endif()
if("can" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_can "${gd_engine}/../common/can")
    list(APPEND gd_sources "${gd_can}/can.c")
endif()
if("current_ref" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_gpio_ports GPIOB)
    list(APPEND gd_sources "${gd_engine}/drivers/iref/iref.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_iref.c"
    )
endif()
if("dac" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_gpio_ports GPIOA)
    list(APPEND gd_sources "${gd_engine}/drivers/dac/dac.c")
    nexus_controller_modes(gd_dac_modes dac)
    if("triggered" IN_LIST gd_dac_modes)
        if(NOT NEXUS_BACKEND STREQUAL "baremetal")
            message(FATAL_ERROR "DAC0 TIMER5 reference requires bare metal")
        endif()
        list(APPEND gd_sources "${gd_engine}/drivers/dac/dac_timer.c")
    endif()
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_dac.c"
    )
endif()
if("block" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_modes(gd_block_modes block)
    if("cf-pio-read" IN_LIST gd_block_modes)
        set(gd_exmc_uses_syscfg TRUE)
        list(APPEND gd_gpio_ports GPIOD GPIOE GPIOF GPIOG)
        list(APPEND gd_sources "${gd_engine}/drivers/pccard/pccard.c")
        list(
            APPEND gd_vendor_sources
            "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_exmc.c"
        )
        list(REMOVE_ITEM gd_block_modes "cf-pio-read")
    endif()
    if(gd_block_modes)
        list(APPEND gd_gpio_ports GPIOC GPIOD)
        list(APPEND gd_sources "${gd_engine}/drivers/sdio/sdio.c")
        list(
            APPEND gd_vendor_sources
            "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_sdio.c"
        )
        if(
            "sdio-rx-dma-poll" IN_LIST gd_block_modes
            OR "sdio-tx-dma-poll" IN_LIST gd_block_modes
        )
            set(gd_dma1_selected 1)
            list(APPEND gd_sources "${gd_engine}/drivers/sdio/sdio_dma.c")
            list(
                APPEND gd_vendor_sources
                "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_dma.c"
            )
        endif()
        if(
            "sdio-cmd52-poll" IN_LIST gd_block_modes
            OR "sdio-cmd53-read-poll" IN_LIST gd_block_modes
            OR "sdio-cmd53-write-poll" IN_LIST gd_block_modes
        )
            list(APPEND gd_sources "${gd_engine}/drivers/sdio/sdio_function.c")
        endif()
    endif()
endif()
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd_crc "${NEXUS_SOURCE_DIR}/soc/gd32/common/crc")
    add_library(nexus_gd32_crc_blocks INTERFACE)
    target_include_directories(
        nexus_gd32_crc_blocks
        INTERFACE "${gd_crc}/include"
    )
    target_link_libraries(nexus_gd32_crc_blocks INTERFACE ${gd_target})
    add_library(Nexus::GD32CrcBlocks ALIAS nexus_gd32_crc_blocks)
    list(APPEND gd_sources "${gd_crc}/crc.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_crc.c"
    )
endif()
if("flash" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/flash/flash.c")
    nexus_controller_modes(gd_flash_modes flash)
    if("poll-word" IN_LIST gd_flash_modes)
        if(NOT NEXUS_BACKEND STREQUAL "baremetal")
            message(
                FATAL_ERROR
                "Selected FMC Flash data mode requires bare metal"
            )
        endif()
        list(APPEND gd_sources "${gd_engine}/drivers/flash/data.c")
        list(
            APPEND gd_vendor_sources
            "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_fmc.c"
        )
    endif()
endif()
if("image" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/ipa/ipa.c")
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_ipa.c"
    )
endif()
if("entropy" IN_LIST NEXUS_SELECTED_KINDS)
    list(
        APPEND gd_sources
        "${gd_engine}/drivers/entropy/entropy.c"
        "${gd_engine}/drivers/entropy/ack.c"
    )
    add_library(nexus_gd32_trng_recovery INTERFACE)
    target_include_directories(
        nexus_gd32_trng_recovery
        INTERFACE "${gd_engine}/include"
    )
    target_link_libraries(nexus_gd32_trng_recovery INTERFACE ${gd_target})
    add_library(Nexus::GD32TrngRecovery ALIAS nexus_gd32_trng_recovery)
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_trng.c"
    )
endif()
if(
    "i2c" IN_LIST NEXUS_SELECTED_KINDS
    OR "i2c_target" IN_LIST NEXUS_SELECTED_KINDS
)
    list(APPEND gd_gpio_ports GPIOB)
    set(gd_i2c "${NEXUS_SOURCE_DIR}/soc/gd32/common/i2c")
    list(
        APPEND gd_sources
        "${gd_i2c}/master.c"
        "${gd_engine}/drivers/i2c/pins.c"
    )
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_i2c.c"
    )
endif()
if("i2c_target" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_sources "${gd_engine}/drivers/i2c/target.c")
endif()
if("pwm" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_gpio_ports GPIOA)
    list(APPEND gd_sources "${gd_engine}/drivers/pwm/pwm.c")
endif()
if("spi" IN_LIST NEXUS_SELECTED_KINDS)
    nexus_controller_modes(gd_spi_modes spi)
    if("short-poll" IN_LIST gd_spi_modes OR "dma" IN_LIST gd_spi_modes)
        list(
            APPEND gd_sources
            "${gd_engine}/../common/spi_words/gd_spi_core_ops.c"
        )
        list(APPEND gd_vendor_includes "${gd_engine}/../common/spi_words")
        nexus_controller_names(gd_spi_ports spi)
        nexus_controller_pad_banks(gd_short_ports spi)
        list(APPEND gd_gpio_ports ${gd_short_ports})
        if(
            "dma" IN_LIST gd_spi_modes
            OR "SPI1" IN_LIST gd_spi_ports
            OR "spi-transaction" IN_LIST NEXUS_SELECTED_DEVICE_DRIVERS
        )
            set(gd_spi_word_owner TRUE)
            list(
                APPEND gd_sources
                "${gd_engine}/drivers/spi/pads.c"
                "${gd_engine}/../common/spi_words/spi.c"
            )
            list(APPEND gd_vendor_includes "${gd_engine}/drivers/spi")
        else()
            list(APPEND gd_sources "${gd_engine}/drivers/spi/spi.c")
        endif()
    endif()
    if("dma" IN_LIST gd_spi_modes)
        if(NOT NEXUS_BACKEND STREQUAL "baremetal")
            message(FATAL_ERROR "GD32F470 SPI0 DMA requires bare metal")
        endif()
        set(gd_dma1_selected 1)
        list(APPEND gd_sources "${gd_engine}/drivers/spi/dma.c")
        list(
            APPEND gd_vendor_sources
            "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_dma.c"
        )
    endif()
    if("multiline-poll" IN_LIST gd_spi_modes)
        nexus_controller_pad_banks(gd_quad_ports spi)
        list(APPEND gd_gpio_ports ${gd_quad_ports})
        list(
            APPEND gd_sources
            "${gd_engine}/drivers/spi_quad/quad.c"
            "${gd_engine}/../common/spi_quad/gd_quad_ops.c"
        )
        list(APPEND gd_vendor_includes "${gd_engine}/../common/spi_quad")
    endif()
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_spi.c"
    )
endif()
if(gd_gpio_ports OR "adc" IN_LIST NEXUS_SELECTED_KINDS)
    list(
        APPEND gd_vendor_sources
        "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_gpio.c"
    )
endif()
add_library(${gd_target}_spl STATIC ${gd_vendor_sources})
target_link_libraries(${gd_target}_spl PRIVATE nexus_build_options)
target_include_directories(${gd_target}_spl PRIVATE "${gd_private}")
target_include_directories(
    ${gd_target}_spl
    SYSTEM
    PRIVATE ${gd_vendor_includes}
)
target_compile_definitions(${gd_target}_spl PRIVATE ${gd_define})
nexus_use_cmsis_core(${gd_target}_spl)
if(gd_sources)
    add_library(${gd_target} STATIC ${gd_sources})
    if(gd_exmc_lcd)
        target_compile_definitions(${gd_target} PRIVATE NX_GD_EXMC_LCD_8080=1)
    endif()
    if("poll-word" IN_LIST gd_flash_modes)
        set(pulse_check
            "${NEXUS_SOURCE_DIR}/cmake/platform/VerifySramPulse.cmake"
        )
        set_property(
            TARGET ${gd_target}
            APPEND
            PROPERTY LINK_DEPENDS "${pulse_check}"
        )
        add_custom_command(
            TARGET ${gd_target}
            POST_BUILD
            COMMAND
                "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}"
                "-DARCHIVE=$<TARGET_FILE:${gd_target}>"
                "-DNEXUS_FMC_SECTION=gd470_fmc_kernel" -P "${pulse_check}"
            VERBATIM
        )
    endif()
    target_link_libraries(
        ${gd_target}
        PUBLIC Nexus::IO Nexus::Arch
        PRIVATE
            Nexus::CoreTime
            Nexus::CoreFault
            ${gd_target}_spl
            nexus_build_options
            nexus_owned_warnings
    )
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_private}" "${gd_engine}"
    )

    if("pwm_group" IN_LIST NEXUS_SELECTED_KINDS)
        target_compile_definitions(${gd_target} PRIVATE NX_GD32_TIMER0_GROUP=1)
    endif()
    if("capture" IN_LIST NEXUS_SELECTED_KINDS)
        target_link_libraries(
            ${gd_target}
            PRIVATE Nexus::IOCapture Nexus::CoreRequest
        )
    endif()
    if("i2c_target" IN_LIST NEXUS_SELECTED_KINDS)
        target_link_libraries(${gd_target} PRIVATE Nexus::CoreRequest)
    endif()
    if(gd_dma1_selected)
        target_link_libraries(${gd_target} PRIVATE Nexus::IODMA)
    endif()
    if(gd_identity)
        target_include_directories(
            ${gd_target}
            PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
        )
        target_compile_definitions(
            ${gd_target}
            PRIVATE
                NX_GD32_UID_ADDRESS=0x1FFF7A10U
                NX_GD32_DENSITY_ADDRESS=0x1FFF7A20U
                NX_GD32_DENSITY_SHIFT=16U
        )
    endif()
    target_include_directories(
        ${gd_target}
        SYSTEM
        PRIVATE ${gd_vendor_includes}
    )
    target_compile_definitions(${gd_target} PRIVATE ${gd_define})
    nexus_use_cmsis_core(${gd_target})
else()
    add_library(${gd_target} INTERFACE)
    target_link_libraries(
        ${gd_target}
        INTERFACE Nexus::IO Nexus::Arch ${gd_target}_spl
    )
endif()
if("irq-wire" IN_LIST gd_uart_modes)
    target_compile_definitions(${gd_target} PRIVATE NX_GD32_USART0_LIN=1)
endif()
add_library(${gd_target}_startup_usage INTERFACE)
if("timer_capture" IN_LIST NEXUS_SELECTED_KINDS)
    target_link_libraries(${gd_target} PRIVATE nexus_ip_timer_headers)
    target_link_libraries(
        ${gd_target}_startup_usage
        INTERFACE nexus_ip_timer_headers
    )
endif()
if(
    "usb_host" IN_LIST NEXUS_SELECTED_KINDS
    OR "usb_device" IN_LIST NEXUS_SELECTED_KINDS
)
    target_include_directories(${gd_target} PRIVATE "${gd_engine}/drivers/usb")
    target_link_libraries(
        ${gd_target}_startup_usage
        INTERFACE nexus_ip_dwc_otg_device_headers
    )
endif()
if("usb_device" IN_LIST NEXUS_SELECTED_KINDS)
    target_compile_definitions(${gd_target} PRIVATE ${gd_usb_define})
    target_link_libraries(
        ${gd_target}
        PRIVATE Nexus::IODMA nexus_ip_dwc_otg_device
    )
elseif("usb_host" IN_LIST NEXUS_SELECTED_KINDS)
    target_link_libraries(${gd_target} PRIVATE nexus_ip_dwc_otg_device_headers)
endif()
set(gd_system_sources "${gd_engine}/system/system.c")
if(NEXUS_MEMORY_TCM OR NEXUS_MEMORY_ADDSRAM)
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_OPTIONAL_RAM
    )
endif()
if(
    NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal25-pll240"
    AND "uart" IN_LIST NEXUS_SELECTED_KINDS
)
    target_compile_definitions(${gd_target} PRIVATE NX_GD32_USART0_PLL240=1)
endif()
if(NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal25-pll240-rgb32")
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD_PIXEL32=1
    )
endif()
if(
    NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal25-pll240"
    OR NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal25-pll240-rgb32"
)
    list(APPEND gd_system_sources "${gd_engine}/system/pll_run.c")
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_PLL240=1
    )
endif()
if(NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal8-pll168")
    list(APPEND gd_system_sources "${gd_engine}/system/pll_run.c")
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_PLL168=1
    )
endif()
if(gd_spi_word_owner)
    target_compile_definitions(${gd_target} PRIVATE NX_GD_SPI_WORD_OWNER=1)
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD_SPI_WORD_OWNER=1
    )
endif()
target_include_directories(
    ${gd_target}_startup_usage
    INTERFACE "${gd_private}" "${gd_engine}"
)
if(gd_uart_rx_only)
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_UART_RX_ONLY=1
    )
    target_link_libraries(${gd_target} PRIVATE Nexus::IOUARTStream Nexus::IODMA)
endif()
target_include_directories(
    ${gd_target}_startup_usage
    SYSTEM
    INTERFACE ${gd_vendor_includes}
)
if("can" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(${gd_target} PRIVATE "${gd_can}")
    target_include_directories(${gd_target}_startup_usage INTERFACE "${gd_can}")
    target_link_libraries(${gd_target} PRIVATE nexus_ip_bxcan)
    target_link_libraries(
        ${gd_target}_startup_usage
        INTERFACE nexus_ip_bxcan_headers
    )
endif()
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_crc}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(${gd_target}_startup_usage INTERFACE "${gd_crc}")
endif()
if("rtc" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}
        PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}"
    )
endif()
if("entropy" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}"
    )
endif()
if(gd_i2c)
    if("i2c_target/I2C0/target-tx-irq" IN_LIST NEXUS_SELECTED_CONTROLLERS)
        target_compile_definitions(${gd_target} PRIVATE NX_GD32_I2C_TARGET_TX=1)
    endif()
    if("i2c/I2C0/smbus-host-poll" IN_LIST NEXUS_SELECTED_CONTROLLERS)
        include("${gd_i2c}/host.cmake")
        nexus_gd32_smbus_host(${gd_target})
    endif()
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_i2c}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(${gd_target}_startup_usage INTERFACE "${gd_i2c}")
endif()
if("adc" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_engine}/../common/adc" "${gd_engine}/drivers/adc"
    )
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}/../common/adc"
    )
endif()
if(
    "eth" IN_LIST NEXUS_SELECTED_KINDS
    OR "eth_frames" IN_LIST NEXUS_SELECTED_KINDS
)
    if("raw-rmii-wum" IN_LIST gd_eth_modes)
        target_compile_definitions(
            ${gd_target}
            PRIVATE NX_GD32_ETH_MAGIC_WAKE=1
        )
        target_include_directories(${gd_target} PUBLIC "${gd_engine}/include")
    endif()
    if("raw-rmii-msc" IN_LIST gd_eth_modes)
        target_compile_definitions(
            ${gd_target}
            PRIVATE NX_ETH_HARDWARE_COUNTERS=1
        )
        target_compile_definitions(
            ${gd_target}_startup_usage
            INTERFACE NX_ETH_HARDWARE_COUNTERS=1
        )
    endif()
    if("eth_frames" IN_LIST NEXUS_SELECTED_KINDS)
        target_compile_definitions(
            ${gd_target}
            PRIVATE
                NX_GD32_ETH_PTP=1
                NX_ETH_FRAMES_VERIFY_CLOCK=nx_gd32_eth_ptp_clock_ready
        )
        target_compile_definitions(
            ${gd_target}_startup_usage
            INTERFACE NX_GD32_ETH_PTP=1
        )
        target_link_libraries(${gd_target} PRIVATE Nexus::IOEthernetFrames)
    endif()
    target_compile_definitions(
        ${gd_target}
        PRIVATE NX_ETH_SINGLE_FRAME=1 NX_ETH_STANDARD_IFG=1
    )
    target_link_libraries(
        ${gd_target}
        PRIVATE Nexus::IOEthernet Nexus::IOMDIO Nexus::IODMA
    )
    if("eth_frames" IN_LIST NEXUS_SELECTED_KINDS)
        target_link_libraries(${gd_target} PRIVATE nexus_ip_dwmac_frames)
    else()
        target_link_libraries(${gd_target} PRIVATE nexus_ip_dwmac)
    endif()
    target_link_libraries(
        ${gd_target}_startup_usage
        INTERFACE nexus_ip_dwmac_headers
    )
endif()
# RM chapter 4 assigns AHB1EN bits 0 through 8 to banks A through I.
set(gd_gpio_banks
    GPIOA
    GPIOB
    GPIOC
    GPIOD
    GPIOE
    GPIOF
    GPIOG
    GPIOH
    GPIOI
)
set(gd_gpio_gates 0)
foreach(port IN LISTS gd_gpio_ports)
    list(FIND gd_gpio_banks "${port}" bank)
    if(bank LESS 0)
        message(FATAL_ERROR "Unsupported GPIO clock bank: ${port}")
    endif()
    math(EXPR gd_gpio_gates "${gd_gpio_gates} | (1 << ${bank})")
endforeach()
if("exti" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}
        PRIVATE "${gd_engine}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}" "${NEXUS_SOURCE_DIR}/io/private"
    )
endif()
# A single driver keeps its own lease. Composed users share the platform lease.
set(gd_syscfg_users)
if(gd_exmc_uses_syscfg)
    list(APPEND gd_syscfg_users exmc)
endif()
if("exti" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd_syscfg_users exti)
endif()
if(
    "eth" IN_LIST NEXUS_SELECTED_KINDS
    OR "eth_frames" IN_LIST NEXUS_SELECTED_KINDS
)
    list(APPEND gd_syscfg_users enet)
endif()
list(LENGTH gd_syscfg_users gd_syscfg_user_count)
if(gd_syscfg_user_count GREATER 1)
    target_compile_definitions(
        ${gd_target}_startup_usage
        INTERFACE NX_GD32_SHARED_SYSCFG=1
    )
endif()
nexus_use_cmsis_core(${gd_target}_startup_usage)
target_compile_definitions(
    ${gd_target}_startup_usage
    INTERFACE
        ${gd_define}
        "NX_GD32_GPIO_GATES=${gd_gpio_gates}"
        "NX_GD32_UART_SELECTED=${gd_uart_selected}"
        "NX_GD32_DMA1_SELECTED=${gd_dma1_selected}"
)
set_target_properties(
    ${gd_target}
    PROPERTIES
        NEXUS_STARTUP_USAGE_TARGET ${gd_target}_startup_usage
        NEXUS_STARTUP_SOURCES "${gd_startup};${gd_system_sources}"
)

if(
    "watchdog/WWDGT/window" IN_LIST NEXUS_SELECTED_CONTROLLERS
    OR "watchdog/WWDGT/window-early-warning" IN_LIST NEXUS_SELECTED_CONTROLLERS
)
    set(gd_wwdgt "${gd_engine}/../common/wwdgt")
    target_sources(${gd_target} PRIVATE "${gd_wwdgt}/window.c")
    target_sources(
        ${gd_target}_spl
        PRIVATE "${gd_sdk}/GD32F4xx_standard_peripheral/Source/gd32f4xx_wwdgt.c"
    )
    target_include_directories(${gd_target} PRIVATE "${gd_wwdgt}")
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_wwdgt}"
    )
    include("${gd_wwdgt}/warning.cmake")
    nexus_gd_window_warning(${gd_target})
endif()
if("watchdog" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}"
    )
endif()

if("image" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        ${gd_target}_startup_usage
        INTERFACE "${gd_engine}"
    )
    target_include_directories(
        ${gd_target}
        PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
    )
    if(
        "image/IPA/polled-compose" IN_LIST NEXUS_SELECTED_CONTROLLERS
        OR "image/IPA/polled-indexed-l8" IN_LIST NEXUS_SELECTED_CONTROLLERS
    )
        target_compile_definitions(${gd_target} PRIVATE NX_GD_IPA_COMPOSE=1)
    endif()
    if("image/IPA/polled-indexed-l8" IN_LIST NEXUS_SELECTED_CONTROLLERS)
        target_compile_definitions(${gd_target} PRIVATE NX_GD_IPA_LOOKUP=1)
        target_include_directories(${gd_target} PRIVATE "${gd_engine}/include")
        target_sources(${gd_target} PRIVATE "${gd_engine}/drivers/ipa/ipa_l8.c")
        add_library(nexus_gd32_ipa_l8 INTERFACE)
        target_include_directories(
            nexus_gd32_ipa_l8
            INTERFACE "${gd_engine}/include"
        )
        target_link_libraries(
            nexus_gd32_ipa_l8
            INTERFACE ${gd_target} Nexus::IOImage
        )
        add_library(Nexus::GD32IpaL8 ALIAS nexus_gd32_ipa_l8)
    endif()
    target_link_libraries(${gd_target} PRIVATE Nexus::IOImage)
endif()

if("sdio-mmc-poll" IN_LIST gd_block_modes)
    target_compile_definitions(${gd_target} PRIVATE NX_GD32_SDIO_MMC=1)
endif()
if("rtc/RTC/retained-calendar-smooth" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    target_compile_definitions(${gd_target} PRIVATE NX_GD470_RTC_SMOOTH=1)
endif()
if("rtc/RTC/retained-calendar-alarm" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    target_compile_definitions(${gd_target} PRIVATE NX_GD470_RTC_ALARM_B=1)
endif()
