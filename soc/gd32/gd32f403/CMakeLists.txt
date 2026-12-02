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
        set(gd403_gpio_mask 1)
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
if("i2c/I2C0/smbus-host-poll" IN_LIST NEXUS_SELECTED_CONTROLLERS)
    include("${gd403_i2c}/host.cmake")
    nexus_gd32_smbus_host(nexus_soc_gd32f403)
endif()
if("flash" IN_LIST NEXUS_SELECTED_KINDS)
    include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
    nexus_controller_modes(gd403_flash_modes flash)
    if("poll-word" IN_LIST gd403_flash_modes)
        set(pulse_check "${gd_root}/drivers/flash/verify_pulse.cmake")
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
                "-DARCHIVE=$<TARGET_FILE:nexus_soc_gd32f403>" -P
                "${pulse_check}"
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
        nexus_gd403_usage
        nexus_gd403_spl
        nexus_build_options
        nexus_owned_warnings
)
set_target_properties(
    nexus_soc_gd32f403
    PROPERTIES
        NEXUS_STARTUP_USAGE_TARGET nexus_gd403_usage
        NEXUS_STARTUP_SOURCES
            "${supplier}/${NEXUS_VENDOR_DEVICE_STARTUP};${gd_root}/system.c"
)

set(gd_debug_usage nexus_gd403_usage)
add_subdirectory("${gd_root}/../common/debug" gd32_debug_hold)
