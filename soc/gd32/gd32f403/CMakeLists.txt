include("${NEXUS_SOURCE_DIR}/drivers/ip/Engines.cmake")
set(gd_root "${CMAKE_CURRENT_LIST_DIR}")
set(supplier "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403")
set(firmware "${supplier}/Firmware")
set(spl "${firmware}/GD32F403_standard_peripheral")
if(NOT NEXUS_VENDOR_DEVICE_DEFINE STREQUAL "GD32F403")
    message(FATAL_ERROR "The F403 package requires the exact F403 SDK device")
endif()
add_library(nexus_gd403_usage INTERFACE)
target_include_directories(nexus_gd403_usage INTERFACE "${gd_root}")
target_include_directories(
    nexus_gd403_usage
    SYSTEM
    INTERFACE "${firmware}/CMSIS/GD/GD32F403/Include" "${spl}/Include"
)
target_compile_definitions(nexus_gd403_usage INTERFACE GD32F403)
nexus_use_cmsis_core(nexus_gd403_usage)
add_library(
    nexus_gd403_spl
    STATIC
    "${spl}/Source/gd32f403_rcu.c"
    "${spl}/Source/gd32f403_timer.c"
)
target_link_libraries(
    nexus_gd403_spl
    PRIVATE nexus_gd403_usage nexus_build_options
)
target_include_directories(
    nexus_gd403_usage
    INTERFACE "${gd_root}/../common/uart"
)
set(gd403_sources "${gd_root}/../common/identity/chip.c")
if(
    "gpio" IN_LIST NEXUS_SELECTED_KINDS
    OR "exti" IN_LIST NEXUS_SELECTED_KINDS
    OR "spi" IN_LIST NEXUS_SELECTED_KINDS
    OR "uart" IN_LIST NEXUS_SELECTED_KINDS
    OR "adc" IN_LIST NEXUS_SELECTED_KINDS
    OR "i2c" IN_LIST NEXUS_SELECTED_KINDS
    OR "audio" IN_LIST NEXUS_SELECTED_KINDS
)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_gpio.c")
endif()
if("adc" IN_LIST NEXUS_SELECTED_KINDS)
    list(
        APPEND gd403_sources
        "${gd_root}/../common/adc/single.c"
        drivers/adc/adc.c
    )
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_adc.c")
    target_include_directories(
        nexus_gd403_usage
        INTERFACE "${gd_root}/../common/adc" "${gd_root}/drivers/adc"
    )
endif()
if(
    "gpio" IN_LIST NEXUS_SELECTED_KINDS
    OR "exti" IN_LIST NEXUS_SELECTED_KINDS
    OR "spi" IN_LIST NEXUS_SELECTED_KINDS
)
    include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
    nexus_controller_names(gd403_gpio_ports gpio)
    if("exti" IN_LIST NEXUS_SELECTED_KINDS)
        nexus_controller_pad_banks(gd403_exti_ports exti)
        list(APPEND gd403_gpio_ports ${gd403_exti_ports})
        list(
            APPEND gd403_sources
            drivers/exti/exti.c
            "${gd_root}/../common/exti/gd_exti_ops.c"
        )
        target_include_directories(
            nexus_gd403_usage
            INTERFACE
                "${gd_root}/../common/exti"
                "${NEXUS_SOURCE_DIR}/io/private"
        )
    endif()
    set(gd403_banks
        GPIOA
        GPIOB
        GPIOC
        GPIOD
        GPIOE
        GPIOF
        GPIOG
    )
    set(gd403_gpio_mask 0)
    if("spi" IN_LIST NEXUS_SELECTED_KINDS)
        nexus_controller_pad_banks(gd403_spi_ports spi)
        list(APPEND gd403_gpio_ports ${gd403_spi_ports})
        # AFIO supplies the readable default remap selection on this route.
        nexus_controller_names(gd403_spi_devices spi)
        if("SPI0" IN_LIST gd403_spi_devices)
            set(gd403_gpio_mask 1)
        endif()
        nexus_controller_modes(gd403_spi_modes spi)
        if("multiline-poll" IN_LIST gd403_spi_modes)
            list(
                APPEND gd403_sources
                drivers/spi_quad/quad.c
                "${gd_root}/../common/spi_quad/gd_quad_ops.c"
            )
            target_include_directories(
                nexus_gd403_usage
                INTERFACE "${gd_root}/../common/spi_quad"
            )
        endif()
        if("short-poll" IN_LIST gd403_spi_modes)
            list(
                APPEND gd403_sources
                drivers/spi/pads.c
                "${gd_root}/../common/spi_words/spi.c"
                "${gd_root}/../common/spi_words/gd_spi_core_ops.c"
            )
            target_include_directories(
                nexus_gd403_usage
                INTERFACE
                    "${gd_root}/drivers/spi"
                    "${gd_root}/../common/spi_words"
            )
        endif()
    endif()
    foreach(port IN LISTS gd403_gpio_ports)
        list(FIND gd403_banks "${port}" index)
        if(index LESS 0)
            message(FATAL_ERROR "Unknown F403 APB2 GPIO bank ${port}")
        endif()
        math(EXPR gd403_gpio_mask "${gd403_gpio_mask} | (4 << ${index})")
    endforeach()
    target_compile_definitions(
        nexus_gd403_usage
        INTERFACE "NX_GD403_GPIO_PORT_MASK=${gd403_gpio_mask}U"
    )
    list(APPEND gd403_sources gpio.c)
endif()
if("i2c" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd403_i2c "${gd_root}/../common/i2c")
    list(APPEND gd403_sources "${gd403_i2c}/master.c" drivers/i2c/pins.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_i2c.c")
    target_include_directories(nexus_gd403_usage INTERFACE "${gd403_i2c}")
endif()
if("audio" IN_LIST NEXUS_SELECTED_KINDS OR "spi" IN_LIST NEXUS_SELECTED_KINDS)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_spi.c")
endif()
if("audio" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd403_sources drivers/audio/tx.c drivers/audio/hardware.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_dma.c")
endif()
if("uart" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd403_sources "${gd_root}/../common/uart/uart.c" uart_route.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_usart.c")
    target_compile_definitions(
        nexus_gd403_usage
        INTERFACE NX_GD403_UART_SELECTED=1
    )
endif()
if("rtc" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd403_sources drivers/rtc/counter.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_bkp.c")
endif()
if("flash" IN_LIST NEXUS_SELECTED_KINDS)
    list(APPEND gd403_sources drivers/flash/flash.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_fmc.c")
endif()
if("crc" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd403_crc "${gd_root}/../common/crc")
    add_library(nexus_gd32_crc_blocks INTERFACE)
    target_include_directories(
        nexus_gd32_crc_blocks
        INTERFACE "${gd403_crc}/include"
    )
    target_link_libraries(nexus_gd32_crc_blocks INTERFACE nexus_soc_gd32f403)
    add_library(Nexus::GD32CrcBlocks ALIAS nexus_gd32_crc_blocks)
    list(APPEND gd403_sources "${gd403_crc}/crc.c")
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_crc.c")
    target_include_directories(nexus_gd403_usage INTERFACE "${gd403_crc}")
endif()
add_library(nexus_soc_gd32f403 STATIC ${gd403_sources})
if("can" IN_LIST NEXUS_SELECTED_KINDS)
    set(gd403_can "${gd_root}/../common/can")
    target_sources(nexus_soc_gd32f403 PRIVATE "${gd403_can}/can.c")
    target_include_directories(nexus_gd403_usage INTERFACE "${gd403_can}")
    target_link_libraries(nexus_gd403_usage INTERFACE nexus_ip_bxcan_headers)
    target_link_libraries(
        nexus_soc_gd32f403
        PRIVATE Nexus::IOCAN Nexus::IOWake nexus_ip_bxcan
    )
endif()

if("rtc/RTC/backup-adopt-counter" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    target_compile_definitions(
        nexus_soc_gd32f403
        PRIVATE NX_GD403_RTC_RAW_COUNTER=1
    )
endif()

if("i2c/I2C0/smbus-host-poll" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    include("${gd403_i2c}/host.cmake")
    nexus_gd32_smbus_host(nexus_soc_gd32f403)
endif()
if("watchdog/FWDGT/independent" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    if(NOT NEXUS_BACKEND STREQUAL "baremetal")
        message(FATAL_ERROR "F403 independent watchdog requires bare metal")
    endif()
    target_sources(nexus_soc_gd32f403 PRIVATE drivers/fwdgt/fwdgt.c)
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_fwdgt.c")
endif()
if(
    "watchdog/WWDGT/window" IN_LIST NEXUS_SELECTED_CONTROLLERS
    OR "watchdog/WWDGT/window-early-warning" IN_LIST NEXUS_SELECTED_CONTROLLERS
)
    set(gd_wwdgt "${gd_root}/../common/wwdgt")
    target_sources(nexus_soc_gd32f403 PRIVATE "${gd_wwdgt}/window.c")
    target_sources(nexus_gd403_spl PRIVATE "${spl}/Source/gd32f403_wwdgt.c")
    target_include_directories(nexus_gd403_usage INTERFACE "${gd_wwdgt}")
    include("${gd_wwdgt}/warning.cmake")
    nexus_gd_window_warning(nexus_soc_gd32f403)
endif()
if("flash" IN_LIST NEXUS_SELECTED_KINDS)
    include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
    nexus_controller_modes(gd403_flash_modes flash)
    if("poll-word" IN_LIST gd403_flash_modes)
        set(pulse_check
            "${NEXUS_SOURCE_DIR}/cmake/platform/VerifySramPulse.cmake"
        )
        set_property(
            TARGET nexus_soc_gd32f403
            APPEND
            PROPERTY LINK_DEPENDS "${pulse_check}"
        )
        add_custom_command(
            TARGET nexus_soc_gd32f403
            POST_BUILD
            COMMAND
                "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}"
                "-DARCHIVE=$<TARGET_FILE:nexus_soc_gd32f403>"
                "-DNEXUS_FMC_SECTION=gd403_fmc_kernel" -P "${pulse_check}"
            VERBATIM
        )
    endif()
endif()
target_compile_definitions(
    nexus_soc_gd32f403
    PRIVATE
        NX_GD32_UID_ADDRESS=0x1FFFF7E8U
        NX_GD32_DENSITY_ADDRESS=0x1FFFF7E0U
        NX_GD32_DENSITY_SHIFT=0U
)
target_include_directories(
    nexus_soc_gd32f403
    PRIVATE "${NEXUS_SOURCE_DIR}/io/private"
)
target_link_libraries(
    nexus_soc_gd32f403
    PUBLIC Nexus::IO Nexus::Arch
    PRIVATE
        Nexus::CoreTime
        Nexus::CoreFault
        nexus_gd403_usage
        nexus_gd403_spl
        nexus_build_options
        nexus_owned_warnings
)
if("audio" IN_LIST NEXUS_SELECTED_KINDS)
    target_link_libraries(nexus_soc_gd32f403 PRIVATE Nexus::CoreRequest)
endif()
# ---------------------------------------------------------------------------
# Cold startup sources
# ---------------------------------------------------------------------------
set(gd403_system_sources "${gd_root}/system.c")
if(NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hxtal25-pll168")
    list(APPEND gd403_system_sources "${gd_root}/clock_168.c")
    target_compile_definitions(nexus_gd403_usage INTERFACE NX_GD403_PLL168=1)
endif()
set_target_properties(
    nexus_soc_gd32f403
    PROPERTIES
        NEXUS_STARTUP_USAGE_TARGET nexus_gd403_usage
        NEXUS_STARTUP_SOURCES
            "${supplier}/${NEXUS_VENDOR_DEVICE_STARTUP};${gd403_system_sources}"
)

if("ctc_reference=running-lxtal32768" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    include("${gd_root}/../common/ctc/ctc.cmake")
    nexus_gd_ctc(nexus_gd403_usage GD32F403ZET6 irc8)
endif()

set(gd_debug_usage nexus_gd403_usage)
add_subdirectory("${gd_root}/../common/debug" gd32_debug_hold)

if("stop_wakeup=key-k2-pa0" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "GD32F403ZET6"
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "irc8"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NEXUS_SELECTED_KINDS
        OR NOT "pin:PA0=wake-k2" IN_LIST NEXUS_BOARD_RESERVED_PINS
    )
        message(
            FATAL_ERROR
            "K2 Deep-sleep requires the dedicated IRC8M PA0 assembly"
        )
    endif()
    add_library(nexus_gd32f403_stop STATIC EXCLUDE_FROM_ALL stop.c)
    target_include_directories(nexus_gd32f403_stop PUBLIC "${gd_root}/include")
    target_link_libraries(
        nexus_gd32f403_stop
        PUBLIC Nexus::ClockDomain
        PRIVATE
            Nexus::Platform
            Nexus::Arch
            nexus_gd403_usage
            nexus_build_options
            nexus_owned_warnings
    )
    add_library(Nexus::GD32F403Stop ALIAS nexus_gd32f403_stop)
endif()
