# Platform owns only the assembled models. NativeModel adds independent
# fixtures, sharing every selected translation unit with the Platform.
add_library(nexus_io_native STATIC drivers/time.c drivers/chip.c)
nexus_link_io_domains(nexus_io_native ${NEXUS_REQUIRED_IO_DOMAINS})
add_library(
    nexus_native_model
    STATIC
    EXCLUDE_FROM_ALL
    drivers/can.c
    drivers/ethernet.c
    drivers/ethernet_frames.c
    drivers/usb_device.c
)
target_link_libraries(nexus_native_model PUBLIC nexus_io_native Nexus::IO)
target_include_directories(
    nexus_native_model
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
nexus_apply_target_policy(nexus_native_model)
add_library(Nexus::NativeModel ALIAS nexus_native_model)

# Each driver group is compiled once, either for this assembly or only for
# consumers that explicitly request the standalone fixtures.
function(nexus_native_driver)
    cmake_parse_arguments(
        PARSE_ARGV 0
        model
        ""
        "UART;SPI"
        "KINDS;SOURCES;DEPENDS"
    )
    set(owner nexus_native_model)
    foreach(kind IN LISTS model_KINDS)
        if(kind IN_LIST NEXUS_SELECTED_KINDS)
            set(owner nexus_io_native)
        endif()
    endforeach()
    if(model_UART IN_LIST uart_modes OR model_SPI IN_LIST spi_modes)
        set(owner nexus_io_native)
    endif()
    target_sources(${owner} PRIVATE ${model_SOURCES})
    if(model_DEPENDS)
        target_link_libraries(${owner} PUBLIC ${model_DEPENDS})
    endif()
endfunction()

include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
nexus_controller_modes(uart_modes uart)
nexus_controller_modes(spi_modes spi)
foreach(
    kind
    gpio
    i2c
    flash
    watchdog
    exti
    adc
)
    nexus_native_driver(KINDS ${kind} SOURCES "drivers/${kind}.c")
endforeach()
nexus_native_driver(KINDS pwm SOURCES drivers/timer.c)
nexus_native_driver(SPI short-poll SOURCES drivers/spi.c drivers/spi_async.c)
nexus_native_driver(SPI async-model SOURCES drivers/spi_dma_transaction.c)
nexus_native_driver(UART irq-words SOURCES drivers/uart_word.c
    DEPENDS Nexus::IOUARTWord
)
nexus_native_driver(UART irq-byte-event SOURCES drivers/uart.c)
nexus_native_driver(UART irq-byte-event KINDS adc
    SOURCES drivers/stream.c
    DEPENDS Nexus::IOStream
)
nexus_native_driver(KINDS rtc lptim SOURCES drivers/rtc_lptim.c
    DEPENDS Nexus::IORTC
)

set(native_ip_includes
    "${NEXUS_SOURCE_DIR}/io/private/bxcan"
    "${NEXUS_SOURCE_DIR}/io/private/dwmac"
    "${NEXUS_SOURCE_DIR}/io/private/dwc_otg_device"
)
add_library(nexus_native_startup_usage INTERFACE)
target_include_directories(
    nexus_native_startup_usage
    INTERFACE
        ${native_ip_includes}
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/drivers"
)
set_property(
    TARGET nexus_io_native
    PROPERTY NEXUS_STARTUP_USAGE_TARGET nexus_native_startup_usage
)
foreach(target nexus_io_native nexus_native_model)
    target_link_libraries(
        ${target}
        PUBLIC nexus_arch
        PRIVATE nexus_build_options nexus_owned_warnings
    )
    target_include_directories(
        ${target}
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${NEXUS_SOURCE_DIR}/io/private"
            ${native_ip_includes}
    )
endforeach()

# Register access definitions belong to each private IP translation unit.
function(nexus_native_engine target source)
    add_library(
        ${target}
        OBJECT
        EXCLUDE_FROM_ALL
        "${NEXUS_SOURCE_DIR}/io/private/${source}"
    )
    target_include_directories(
        ${target}
        PRIVATE
            "${NEXUS_SOURCE_DIR}/io/private"
            "${CMAKE_CURRENT_SOURCE_DIR}/drivers"
            ${native_ip_includes}
    )
    target_link_libraries(
        ${target}
        PRIVATE nexus_io nexus_arch nexus_build_options nexus_owned_warnings
    )
    target_sources(nexus_native_model PRIVATE $<TARGET_OBJECTS:${target}>)
endfunction()

nexus_native_engine(nexus_can_native_engine bxcan/can_controller.c)
target_compile_options(
    nexus_can_native_engine
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/drivers/can_access.h"
)
nexus_native_engine(nexus_eth_native_engine dwmac/eth_mac.c)
target_compile_definitions(nexus_eth_native_engine PRIVATE NX_ETH_NATIVE)
nexus_native_engine(nexus_eth_frames_native_engine dwmac/eth_frames_mac.c)
target_compile_definitions(
    nexus_eth_frames_native_engine
    PRIVATE NX_ETH_FRAMES_NATIVE
)
nexus_native_engine(
    nexus_usb_native_engine
    dwc_otg_device/usb_device_controller.c
)
target_compile_options(
    nexus_usb_native_engine
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/drivers/usb_device_access.h"
)
# The complete USB model retains the selected optional protocol contracts.
target_compile_definitions(
    nexus_usb_native_engine
    PRIVATE NEXUS_STM32F4_USB_REMOTE_WAKEUP=1
)
