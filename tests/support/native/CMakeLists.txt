include("${NEXUS_SOURCE_DIR}/drivers/ip/Engines.cmake")
# Platform owns only the assembled models. NativeModel adds independent
# fixtures, sharing every selected translation unit with the Platform.
add_library(nexus_native_clock STATIC drivers/time.c)
target_link_libraries(nexus_native_clock PRIVATE Nexus::IOContract)
add_library(nexus_io_native STATIC drivers/chip.c)
target_link_libraries(nexus_io_native PRIVATE nexus_native_clock)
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
# Fixed public model ports and the IP engines below are explicit consumers.
# A helper with no model (such as RS485) belongs to its own test target.
target_link_libraries(
    nexus_native_model
    PUBLIC
        nexus_io_native
        Nexus::IOGPIO
        Nexus::IOUART
        Nexus::IOSPITransaction
        Nexus::IOI2C
        Nexus::IOFlash
        Nexus::IOWatchdog
        Nexus::IOEXTI
        Nexus::IOTimer
        Nexus::IOADC
        Nexus::IOCAN
        Nexus::IOEthernetFrames
        Nexus::IOUSBDevice
)
target_include_directories(
    nexus_native_model
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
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
    if(model_SOURCES)
        target_sources(${owner} PRIVATE ${model_SOURCES})
    endif()
    if(model_DEPENDS)
        target_link_libraries(${owner} PUBLIC ${model_DEPENDS})
    endif()
endfunction()

include("${NEXUS_SOURCE_DIR}/cmake/platform/ControllerModes.cmake")
nexus_controller_modes(uart_modes uart)
nexus_controller_modes(spi_modes spi)
foreach(kind gpio exti)
    nexus_native_driver(KINDS ${kind} SOURCES "drivers/${kind}.c")
endforeach()
foreach(kind i2c flash watchdog adc)
    nexus_native_driver(KINDS ${kind} SOURCES "drivers/${kind}.c"
        DEPENDS Nexus::CoreTime
    )
endforeach()
nexus_native_driver(KINDS pwm SOURCES drivers/timer.c)
# The byte and interrupt methods share an ops table. The DMA model has a
# different face and is unnecessary for a polling transaction contract.
add_library(
    nexus_native_spi
    STATIC
    EXCLUDE_FROM_ALL
    drivers/spi.c
    drivers/spi_async.c
)
target_link_libraries(
    nexus_native_spi
    PRIVATE nexus_native_clock Nexus::CoreTime Nexus::IOWake Nexus::CoreRequest
)
nexus_native_driver(SPI short-poll DEPENDS nexus_native_spi Nexus::IOSPIAsync)
nexus_native_driver(SPI async-model SOURCES drivers/spi_dma_transaction.c
    DEPENDS Nexus::IOSPIDMATransaction
)
nexus_native_driver(UART irq-words SOURCES drivers/uart_word.c
    DEPENDS Nexus::IOUARTWord Nexus::CoreTime
)
nexus_native_driver(UART irq-byte-event SOURCES drivers/uart.c
    DEPENDS Nexus::CoreTime
)
nexus_native_driver(UART irq-byte-event KINDS adc
    SOURCES drivers/stream.c
    DEPENDS Nexus::IOStream
)
nexus_native_driver(KINDS rtc lptim SOURCES drivers/rtc_lptim.c
    DEPENDS Nexus::IORTC Nexus::CoreTime
)

add_library(nexus_native_startup_usage INTERFACE)
target_include_directories(
    nexus_native_startup_usage
    INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/drivers"
)
set_property(
    TARGET nexus_io_native
    PROPERTY NEXUS_STARTUP_USAGE_TARGET nexus_native_startup_usage
)
foreach(
    target
    nexus_io_native
    nexus_native_model
    nexus_native_clock
    nexus_native_spi
)
    nexus_apply_target_policy(${target})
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
    )
endforeach()

# Register access definitions belong to each private IP translation unit.
function(nexus_native_engine target engine)
    add_library(${target} OBJECT EXCLUDE_FROM_ALL)
    target_include_directories(
        ${target}
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/drivers"
    )
    target_link_libraries(
        ${target}
        PRIVATE
            ${engine}
            Nexus::IOContract
            nexus_arch
            nexus_build_options
            nexus_owned_warnings
    )
    target_sources(nexus_native_model PRIVATE $<TARGET_OBJECTS:${target}>)
endfunction()

target_link_libraries(
    nexus_native_model
    PRIVATE
        nexus_ip_bxcan_headers
        nexus_ip_dwmac_headers
        nexus_ip_dwc_otg_device_headers
)
nexus_native_engine(nexus_can_native_engine nexus_ip_bxcan)
target_compile_options(
    nexus_can_native_engine
    PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/drivers/can_access.h"
)
nexus_native_engine(nexus_eth_native_engine nexus_ip_dwmac)
target_compile_definitions(nexus_eth_native_engine PRIVATE NX_ETH_NATIVE)
nexus_native_engine(nexus_eth_frames_native_engine nexus_ip_dwmac_frames)
target_compile_definitions(
    nexus_eth_frames_native_engine
    PRIVATE NX_ETH_FRAMES_NATIVE
)
nexus_native_engine(
    nexus_usb_native_engine
    nexus_ip_dwc_otg_device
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
