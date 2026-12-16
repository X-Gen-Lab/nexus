include("${NEXUS_SOURCE_DIR}/drivers/ip/Engines.cmake")
# One package-local build graph for the selected F1 assembly.
# Author: Nexus Team
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")

if(
    NOT NEXUS_CPU_ARCH STREQUAL "cortex-m3"
    OR NOT NEXUS_CPU_FPU STREQUAL "none"
    OR NOT NEXUS_FLOAT_ABI STREQUAL "soft"
    OR NOT NEXUS_VENDOR_DEVICE_DEFINE
        MATCHES
        "^(STM32F100x[BE]|STM32F10[13]x[6BEG]|STM32F102x[6B]|STM32F10[57]xC)$"
)
    message(
        FATAL_ERROR
        "STM32F1 requires a reviewed Cortex-M3 device and soft ABI"
    )
endif()
string(TOLOWER "${NEXUS_VENDOR_DEVICE_DEFINE}" f1_device_stem)
if(
    NOT NEXUS_VENDOR_DEVICE_HEADER STREQUAL "Include/${f1_device_stem}.h"
    OR NOT NEXUS_VENDOR_DEVICE_STARTUP
        STREQUAL
        "Source/Templates/gcc/startup_${f1_device_stem}.s"
)
    message(
        FATAL_ERROR
        "STM32F1 device, header and startup must use the same density"
    )
endif()
# The resolved assembly already validates controller modes and routes against
# the exact device. The target below maps selected modes to source files.
set(f1_device "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f1")
set(f1_hal "${NEXUS_SOURCE_DIR}/vendors/st/stm32f1_hal")
include("${CMAKE_CURRENT_LIST_DIR}/sdk/Official.cmake")
nexus_stm32f1_official()

add_library(nexus_soc_stm32f1 STATIC system/platform.c)
# Keep retained fault file names relative to either source checkout or SDK.
set(f1_source_map
    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang>:-fmacro-prefix-map=${NEXUS_SOURCE_DIR}/=>"
)
target_compile_options(nexus_soc_stm32f1 PRIVATE "${f1_source_map}")
target_include_directories(
    nexus_soc_stm32f1
    PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${NEXUS_SOURCE_DIR}/io/private"
)
target_include_directories(
    nexus_soc_stm32f1
    SYSTEM
    PRIVATE "${f1_device}/Include" "${f1_hal}/Inc"
)
target_compile_definitions(
    nexus_soc_stm32f1
    PRIVATE ${NEXUS_VENDOR_DEVICE_DEFINE}
)
target_link_libraries(
    nexus_soc_stm32f1
    PUBLIC nexus_io
    PRIVATE
        Nexus::Arch
        Nexus::CoreTime
        Nexus::CoreFault
        nexus_build_options
        nexus_owned_warnings
)
nexus_use_cmsis_core(nexus_soc_stm32f1)
if(NEXUS_OS_TIMEBASE_LOWPOWER)
    add_library(nx_stm32f1_lowpower_binding OBJECT system/timebase_lowpower.c)
    target_compile_options(
        nx_stm32f1_lowpower_binding
        PRIVATE "${f1_source_map}"
    )
    target_link_libraries(
        nx_stm32f1_lowpower_binding
        PRIVATE
            Nexus::Arch
            Nexus::CoreTypes
            nexus_build_options
            nexus_owned_warnings
    )
    target_include_directories(
        nx_stm32f1_lowpower_binding
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}"
    )
    target_include_directories(
        nx_stm32f1_lowpower_binding
        SYSTEM
        PRIVATE "${f1_device}/Include"
    )
    nexus_use_cmsis_core(nx_stm32f1_lowpower_binding)
    target_compile_definitions(
        nx_stm32f1_lowpower_binding
        PRIVATE ${NEXUS_VENDOR_DEVICE_DEFINE} NX_STM32F1_TIMEBASE_LOWPOWER=1
    )
    set_property(
        TARGET nexus_soc_stm32f1
        APPEND
        PROPERTY NEXUS_TIMEBASE_BINDING nx_stm32f1_lowpower_binding
    )
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NX_STM32F1_TIMEBASE_LOWPOWER=1
    )
endif()

nexus_controller_modes(f1_gpio gpio)
nexus_controller_modes(f1_uart uart)
nexus_controller_modes(f1_i2c i2c)
nexus_controller_modes(f1_i2c_target i2c_target)
nexus_controller_modes(f1_spi spi)
nexus_controller_modes(f1_adc adc)
set(f1_adc_pad_modes ${f1_adc})
list(REMOVE_ITEM f1_adc_pad_modes "internal-scan")
nexus_controller_modes(f1_exti exti)
nexus_controller_modes(f1_pwm pwm)
nexus_controller_modes(f1_pwm_group pwm_group)
nexus_controller_modes(f1_encoder encoder)
nexus_controller_modes(f1_timer_capture timer_capture)
nexus_controller_modes(f1_timer_pulse timer_pulse)
nexus_controller_modes(f1_timer_sequence timer_sequence)
nexus_controller_modes(f1_advanced_pwm advanced_pwm)
nexus_controller_modes(f1_pwm_adc pwm_adc)
nexus_controller_modes(f1_dac dac)
nexus_controller_modes(f1_audio audio)
nexus_controller_modes(f1_can can)
set(f1_can_filters FALSE)
if("classic-poll" IN_LIST f1_can OR "classic-poll-normal" IN_LIST f1_can)
    file(READ "${NEXUS_CONFIG_DIR}/resolved.json" f1_can_selection)
    string(JSON f1_can_domain TYPE "${f1_can_selection}" can_domain)
    if(f1_can_domain STREQUAL "OBJECT")
        set(f1_can_filters TRUE)
    endif()
endif()
nexus_controller_modes(f1_mdio mdio)
nexus_controller_modes(f1_eth eth)
nexus_controller_modes(f1_eth_frames eth_frames)
if(f1_eth_frames)
    set(f1_eth_compile_definitions NX_ETH_NORMAL_VLAN=1)
    if("mii-vlan-tx-sg-ptp" IN_LIST f1_eth_frames)
        list(
            APPEND f1_eth_compile_definitions
            NX_ETH_NORMAL_TX_SG=1
            NX_ETH_NORMAL_PTP=1
        )
    elseif("mii-vlan-tx-sg" IN_LIST f1_eth_frames)
        list(APPEND f1_eth_compile_definitions NX_ETH_NORMAL_TX_SG=1)
    endif()
endif()
if("phy_wiring=mb784-rmii-mco" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "STM32F107VCT6"
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hse25-crystal-pll72"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NOT "pin:PA8=rmii-mco" IN_LIST NEXUS_BOARD_RESERVED_PINS
        OR NOT "raw-rmii" IN_LIST f1_eth
    )
        message(
            FATAL_ERROR
            "RMII MCO requires F107 HSE25 baremetal, raw RMII and exclusive PA8"
        )
    endif()
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE NX_STM32F1_RMII_MCO=1)
endif()
nexus_controller_modes(f1_usb usb_device)
set(f1_pma_ep2 FALSE)
if("device-pma-bulk-notify" IN_LIST f1_usb)
    if(NOT NEXUS_EXACT_PART STREQUAL "STM32F103RBT6")
        message(FATAL_ERROR "PMA CDC notification requires exact F103RB")
    endif()
    set(f1_pma_ep2 TRUE)
endif()
set(f1_pma_ep1 FALSE)
if(
    f1_pma_ep2
    OR "device-pma-bulk" IN_LIST f1_usb
    OR "device-pma-interrupt" IN_LIST f1_usb
)
    set(f1_pma_ep1 TRUE)
endif()
nexus_controller_modes(f1_usb_host usb_host)
set(f1_usb_host_bulk FALSE)
if("host-fs-bulk" IN_LIST f1_usb_host)
    set(f1_usb_host_bulk TRUE)
endif()
if(
    "host-fs" IN_LIST f1_usb_host
    AND "st-usb-host" IN_LIST NEXUS_SELECTED_COMPONENTS
    AND NEXUS_EXACT_PART STREQUAL "STM32F107VCT6"
)
    set(f1_usb_host_core TRUE)
endif()

nexus_controller_modes(f1_fsmc external_bus)
nexus_controller_modes(f1_sdio block)
nexus_controller_modes(f1_cec cec)
# Pad ownership is private. Selected GPIO ports already come through nexus_io.
if(
    f1_gpio
    OR f1_uart
    OR f1_i2c
    OR f1_i2c_target
    OR f1_spi
    OR f1_adc_pad_modes
    OR f1_exti
    OR f1_pwm
    OR f1_pwm_group
    OR f1_encoder
    OR f1_timer_capture
    OR f1_timer_pulse
    OR f1_timer_sequence
    OR f1_advanced_pwm
    OR f1_pwm_adc
    OR f1_dac
    OR f1_audio
    OR f1_mdio
    OR f1_eth
    OR f1_eth_frames
    OR f1_fsmc
    OR f1_sdio
    OR f1_cec
    OR "classic-poll-normal" IN_LIST f1_can
    OR f1_usb_host
    OR "device-fs" IN_LIST f1_usb
    OR "device-pma" IN_LIST f1_usb
    OR f1_pma_ep1
)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/gpio/gpio.c)
endif()
if("irq-frames" IN_LIST f1_cec)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/cec/cec.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOCEC)
endif()
if("irq-words" IN_LIST f1_uart)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/uart_word.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOUARTWord)
endif()
set(f1_uart_byte_modes ${f1_uart})
list(REMOVE_ITEM f1_uart_byte_modes "irq-words" "poll-bytes")
if(f1_uart_byte_modes)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/uart.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOUART)
endif()
if("poll-bytes" IN_LIST f1_uart)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/poll.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOUART)
endif()
if("irq-blocks" IN_LIST f1_uart)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NEXUS_STM32F1_UART_IRQ_BLOCKS=1
    )
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IOStream)
endif()
nexus_controller_modes(f1_usart1 uart USART1)
if("irq-byte-event" IN_LIST f1_usart1)
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE NEXUS_STM32F1_UART1=1)
endif()
nexus_controller_modes(f1_usart3 uart USART3)
if("irq-byte-event" IN_LIST f1_usart3)
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE NEXUS_STM32F1_UART3=1)
endif()
nexus_controller_modes(f1_uart4 uart UART4)
if(f1_uart4)
    if(NOT NEXUS_EXACT_PART STREQUAL "STM32F103ZET6")
        message(FATAL_ERROR "UART4 fixed route requires exact F103ZE")
    endif()
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE NEXUS_STM32F1_UART4=1)
endif()
nexus_controller_modes(f1_uart5 uart UART5)
if("irq-byte-event" IN_LIST f1_uart5)
    if(NOT NEXUS_EXACT_PART STREQUAL "STM32F103ZET6")
        message(FATAL_ERROR "UART5 split-bank route requires exact F103ZE")
    endif()
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE NEXUS_STM32F1_UART5=1)
endif()
if("irq-wire" IN_LIST f1_uart)
    # The resolver owns routing. Select only wire code present in this image.
    file(READ "${NEXUS_CONFIG_DIR}/resolved.json" f1_resolved)
    string(JSON f1_controller_count LENGTH "${f1_resolved}" controllers)
    math(EXPR f1_last_controller "${f1_controller_count} - 1")
    set(f1_wire_features)
    foreach(index RANGE "${f1_last_controller}")
        string(JSON kind GET "${f1_resolved}" controllers "${index}" kind)
        string(JSON mode GET "${f1_resolved}" controllers "${index}" mode)
        if(kind STREQUAL "uart" AND mode STREQUAL "irq-wire")
            string(
                JSON protocol
                GET "${f1_resolved}"
                controllers
                "${index}"
                wire
                protocol
            )
            string(REPLACE "-" "_" protocol "${protocol}")
            string(TOUPPER "${protocol}" protocol)
            list(APPEND f1_wire_features "(1U << NX_UART_WIRE_${protocol})")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES f1_wire_features)
    list(JOIN f1_wire_features " | " f1_wire_mask)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE "NEXUS_STM32F1_UART_WIRE=(${f1_wire_mask})"
    )
endif()
if("dma-tx" IN_LIST f1_uart OR "dma-duplex" IN_LIST f1_uart)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/uart_dma.c)
    target_link_libraries(nexus_soc_stm32f1 PRIVATE Nexus::IODMA)
endif()
if(
    "rx-dma-idle" IN_LIST f1_uart
    OR "dma-duplex" IN_LIST f1_uart
    OR "rx-dma-circular" IN_LIST f1_uart
)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/uart_rx_dma.c)
    target_link_libraries(
        nexus_soc_stm32f1
        PRIVATE Nexus::IOStream Nexus::IODMA
    )
endif()
if("rx-dma-circular" IN_LIST f1_uart)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NEXUS_STM32F1_UART_CIRCULAR_RX=1
    )
endif()
if("dma-duplex" IN_LIST f1_uart)
    target_sources(nexus_soc_stm32f1 PRIVATE drivers/uart/uart_duplex.c)
    target_compile_definitions(
        nexus_soc_stm32f1
        PRIVATE NEXUS_STM32F1_UART_DUPLEX=1
    )
endif()
add_subdirectory(drivers/flash)
add_subdirectory(drivers/crc)
add_subdirectory(drivers/identity)
add_subdirectory(drivers/watchdog)
add_subdirectory(drivers/i2c)
add_subdirectory(drivers/spi)
add_subdirectory(drivers/adc)
add_subdirectory(drivers/exti)
set(f1_power_source "")
if("stop-wake" IN_LIST f1_exti)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "STM32F103RBT6"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
    )
        message(FATAL_ERROR "STOP wake requires exact F103RB baremetal")
    endif()
    set(f1_power_source system/stop.c)
    set(f1_power_owner NX_STM32F1_STOP_OWNER=1)
endif()
if("standby_wakeup=pa0-wkup" IN_LIST NEXUS_SELECTED_BOARD_HARDWARE)
    if(
        NOT NEXUS_EXACT_PART STREQUAL "STM32F103RBT6"
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL "hsi8"
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NOT "pin:PA0=standby-pa0" IN_LIST NEXUS_BOARD_RESERVED_PINS
        OR "stop-wake" IN_LIST f1_exti
    )
        message(
            FATAL_ERROR
            "Standby requires exact F103RB HSI8 baremetal and exclusive PA0"
        )
    endif()
    set(f1_power_source system/standby.c)
    set(f1_power_owner NX_STM32F1_STANDBY_OWNER=1)
endif()
if(f1_power_source)
    add_library(nexus_stm32f1_power OBJECT "${f1_power_source}")
    target_compile_definitions(nexus_soc_stm32f1 PRIVATE "${f1_power_owner}")
    # TIM2 and the wake source stay with the provider. The calling side
    # receives the generated lifecycle declarations only at composition.
    target_include_directories(
        nexus_soc_stm32f1
        PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include"
    )
    target_link_libraries(nexus_soc_stm32f1 PUBLIC Nexus::ClockDomain)
    target_compile_options(nexus_stm32f1_power PRIVATE "${f1_source_map}")
    target_compile_definitions(
        nexus_stm32f1_power
        PRIVATE ${NEXUS_VENDOR_DEVICE_DEFINE} "${f1_power_owner}"
    )
    target_include_directories(
        nexus_stm32f1_power
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(
        nexus_stm32f1_power
        SYSTEM
        PRIVATE "${f1_device}/Include" "${f1_hal}/Inc"
    )
    nexus_use_cmsis_core(nexus_stm32f1_power)
    target_link_libraries(
        nexus_stm32f1_power
        PRIVATE
            nexus_soc_stm32f1
            Nexus::Arch
            nexus_build_options
            nexus_owned_warnings
    )
    set_property(
        TARGET nexus_soc_stm32f1
        APPEND
        PROPERTY NEXUS_POWER_BINDING nexus_stm32f1_power
    )
endif()
add_subdirectory(drivers/pwm)
add_subdirectory(drivers/encoder)
add_subdirectory(drivers/timer_capture)
add_subdirectory(drivers/timer_pulse)
add_subdirectory(drivers/timer_sequence)
add_subdirectory(drivers/advanced_pwm)
add_subdirectory(drivers/pwm_adc)
add_subdirectory(drivers/pvd)
add_subdirectory(drivers/can)
add_subdirectory(drivers/ethernet)
add_subdirectory(drivers/sdio)
add_subdirectory(drivers/usb)

# Only the image's startup and generated bindings consume these requirements.
add_library(nexus_stm32f1_startup_usage INTERFACE)
if("exti" IN_LIST NEXUS_SELECTED_KINDS)
    target_include_directories(
        nexus_stm32f1_startup_usage
        INTERFACE "${NEXUS_SOURCE_DIR}/io/private"
    )
endif()

if("rx-dma-circular" IN_LIST f1_uart)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NEXUS_STM32F1_UART_CIRCULAR_RX=1
    )
endif()
if(f1_sdio_definitions)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE ${f1_sdio_definitions}
    )
endif()
if(f1_pma_ep1)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_PMA_EP1=1
    )
endif()
if(f1_pma_ep2)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_PMA_EP2=1
    )
endif()
if(NEXUS_FEATURE_USB_REMOTE_WAKEUP)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_PMA_REMOTE=1
    )
endif()
if(f1_usb_host_core)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_HOST_CORE=1
    )
endif()
if(f1_usb_host_bulk)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_HOST_BULK=1
    )
endif()
if(f1_usb_host)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_USB_HOST=1
    )
    target_include_directories(
        nexus_stm32f1_startup_usage
        INTERFACE
            "${NEXUS_SOURCE_DIR}/soc/stm32/common/dwc_otg_host"
            "${CMAKE_CURRENT_LIST_DIR}/sdk/hal_config/usb"
    )
endif()

target_include_directories(
    nexus_stm32f1_startup_usage
    INTERFACE "${CMAKE_CURRENT_LIST_DIR}"
)
target_include_directories(
    nexus_stm32f1_startup_usage
    SYSTEM
    INTERFACE "${f1_device}/Include" "${f1_hal}/Inc"
)
target_compile_definitions(
    nexus_stm32f1_startup_usage
    INTERFACE ${NEXUS_VENDOR_DEVICE_DEFINE}
)
if(f1_eth OR f1_eth_frames)
    target_link_libraries(
        nexus_stm32f1_startup_usage
        INTERFACE nexus_ip_dwmac_headers
    )
endif()
if(f1_eth_frames)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE ${f1_eth_compile_definitions}
    )
endif()
if(
    "irq-messages" IN_LIST f1_i2c
    OR "irq-write-messages" IN_LIST f1_i2c
    OR "dma-write-messages" IN_LIST f1_i2c
    OR "dma-read-messages" IN_LIST f1_i2c
)
    target_include_directories(
        nexus_stm32f1_startup_usage
        INTERFACE "${CMAKE_CURRENT_LIST_DIR}/../common/i2c_v1_async"
    )
endif()
if("dma-write-messages" IN_LIST f1_i2c)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_I2C_DMA_WRITE=1
    )
elseif("dma-read-messages" IN_LIST f1_i2c)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_I2C_DMA_READ=1
    )
endif()
if("classic-irq" IN_LIST f1_can OR f1_can_filters)
    target_link_libraries(
        nexus_stm32f1_startup_usage
        INTERFACE nexus_ip_bxcan_headers
    )
endif()
if(f1_can_filters)
    target_compile_definitions(
        nexus_stm32f1_startup_usage
        INTERFACE NX_STM32F1_CAN_FILTERS=1
    )
endif()
if("device-fs" IN_LIST f1_usb)
    target_link_libraries(
        nexus_stm32f1_startup_usage
        INTERFACE nexus_ip_dwc_otg_device_headers
    )
endif()
nexus_use_cmsis_core(nexus_stm32f1_startup_usage)
include("${CMAKE_CURRENT_LIST_DIR}/system/Handoff.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/drivers/watchdog/EarlyWarning.cmake")
if(
    NEXUS_EXACT_PART STREQUAL "STM32F103RBT6"
    AND NEXUS_BACKEND STREQUAL "baremetal"
)
    add_library(nexus_stm32f103rb_fault STATIC EXCLUDE_FROM_ALL system/fault.c)
    nexus_apply_target_policy(nexus_stm32f103rb_fault)
    target_include_directories(
        nexus_stm32f103rb_fault
        PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include"
    )
    target_link_libraries(
        nexus_stm32f103rb_fault
        PUBLIC Nexus::Fault
        PRIVATE
            nexus_stm32f1_startup_usage
            Nexus::Arch
            nexus_build_options
            nexus_owned_warnings
    )
    add_library(Nexus::STM32F103RBFault ALIAS nexus_stm32f103rb_fault)
endif()
set_property(
    TARGET nexus_soc_stm32f1
    PROPERTY NEXUS_STARTUP_USAGE_TARGET nexus_stm32f1_startup_usage
)
set_property(
    TARGET nexus_soc_stm32f1
    PROPERTY
        NEXUS_STARTUP_SOURCES
            "${f1_device}/${NEXUS_VENDOR_DEVICE_STARTUP}"
            "${CMAKE_CURRENT_LIST_DIR}/system/startup.c"
            "${CMAKE_CURRENT_LIST_DIR}/system/runtime.c"
)
add_subdirectory(drivers/rtc)
add_subdirectory(drivers/dac)
add_subdirectory(drivers/fsmc)
add_subdirectory(drivers/audio)
