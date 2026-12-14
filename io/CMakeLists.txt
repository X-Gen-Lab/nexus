include("${CMAKE_CURRENT_LIST_DIR}/../cmake/SharedSources.cmake")
# CMake owns source dependencies; these domains add no runtime dispatch.
add_library(nexus_io_contract INTERFACE)
target_include_directories(
    nexus_io_contract
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(nexus_io_contract INTERFACE Nexus::CoreTypes)
add_library(Nexus::IOContract ALIAS nexus_io_contract)

# Native and Runtime admit caller-supplied providers. Helper domains and
# opt-in extensions enter only through their own targets or dependencies.
set(_nexus_public_io "")
function(nexus_io_domain name)
    cmake_parse_arguments(
        IO
        "EXPLICIT"
        "ALIAS"
        "SOURCES;DEPENDS;PRIVATE_DEPENDS"
        ${ARGN}
    )
    if(IO_UNPARSED_ARGUMENTS OR NOT IO_ALIAS OR NOT IO_SOURCES)
        message(FATAL_ERROR "An I/O domain requires explicit sources and alias")
    endif()
    add_library(nexus_io_${name} STATIC EXCLUDE_FROM_ALL ${IO_SOURCES})
    target_include_directories(
        nexus_io_${name}
        PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/private"
    )
    target_link_libraries(
        nexus_io_${name}
        PUBLIC nexus_io_contract ${IO_DEPENDS}
        PRIVATE nexus_build_options nexus_owned_warnings ${IO_PRIVATE_DEPENDS}
    )
    add_library(Nexus::${IO_ALIAS} ALIAS nexus_io_${name})
    if(NOT IO_EXPLICIT)
        set(_nexus_public_io ${_nexus_public_io} ${name} PARENT_SCOPE)
    endif()
endfunction()

nexus_io_domain(wake EXPLICIT ALIAS IOWake SOURCES ${nx_io_wake_sources})
nexus_io_domain(dma EXPLICIT ALIAS IODMA SOURCES ${nx_io_dma_sources})
nexus_io_domain(stream EXPLICIT ALIAS IOStream
    SOURCES src/mechanisms/stream.c src/mechanisms/stream_budget.c
    DEPENDS nexus_io_dma nexus_io_wake
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(frame_stream EXPLICIT ALIAS IOFrameStream
    SOURCES src/mechanisms/frame_stream.c
    DEPENDS nexus_io_stream
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(stream_profile_storage EXPLICIT ALIAS IOStreamProfileStorage
    SOURCES src/mechanisms/stream_profile_storage.c DEPENDS nexus_io_stream
)
nexus_io_domain(adc_format EXPLICIT ALIAS IOADCFormat
    SOURCES src/mechanisms/adc_format.c
)
nexus_io_domain(gpio ALIAS IOGPIO SOURCES ${nx_io_gpio_sources})
nexus_io_domain(uart ALIAS IOUART
    SOURCES ${nx_io_uart_sources}
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(uart_word ALIAS IOUARTWord SOURCES src/api/uart_word.c
    DEPENDS nexus_io_uart Nexus::CoreRequest
)
nexus_io_domain(uart_stream ALIAS IOUARTStream
    SOURCES src/mechanisms/stream_profile.c
    DEPENDS nexus_io_uart nexus_io_stream_profile_storage
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(uart_rs485 ALIAS IOUARTRS485
    SOURCES src/mechanisms/uart_rs485.c
    DEPENDS nexus_io_uart nexus_io_gpio Nexus::CoreRequest Nexus::CoreTime
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(spi ALIAS IOSPI SOURCES ${nx_io_spi_sources})
nexus_io_domain(spi_async ALIAS IOSPIAsync
    SOURCES ${nx_io_spi_async_sources}
    DEPENDS nexus_io_spi nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(spi_frames ALIAS IOSPIFrames
    SOURCES ${nx_io_spi_frames_sources}
    DEPENDS Nexus::CoreRequest
)
nexus_io_domain(spi_transaction ALIAS IOSPITransaction
    SOURCES ${nx_io_spi_transaction_sources}
    DEPENDS nexus_io_spi
)
nexus_io_domain(spi_dma_transaction ALIAS IOSPIDMATransaction
    SOURCES ${nx_io_spi_dma_transaction_sources}
    DEPENDS nexus_io_spi nexus_io_wake Nexus::CoreRequest Nexus::CoreTime
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(i2c ALIAS IOI2C SOURCES ${nx_io_i2c_sources})
nexus_io_domain(i2c_async ALIAS IOI2CAsync
    SOURCES ${nx_io_i2c_async_sources}
    DEPENDS nexus_io_i2c nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(i2c_bus_clear ALIAS IOI2CBusClear
    SOURCES ${nx_io_i2c_bus_clear_sources}
)
nexus_io_domain(i2c_target ALIAS IOI2CTarget SOURCES src/api/i2c_target.c
    DEPENDS Nexus::CoreRequest
)
nexus_io_domain(flash ALIAS IOFlash
    SOURCES src/api/flash.c src/mechanisms/flash_region.c
)
nexus_io_domain(flash_maintenance ALIAS IOFlashMaintenance
    SOURCES src/api/flash_maintenance.c
    DEPENDS nexus_io_flash
)
nexus_io_domain(flash_async ALIAS IOFlashAsync SOURCES src/api/flash_async.c
    DEPENDS nexus_io_flash Nexus::CoreRequest
)
nexus_io_domain(nand ALIAS IONAND SOURCES src/api/nand.c
    DEPENDS Nexus::CoreRequest
)
nexus_io_domain(block ALIAS IOBlock SOURCES src/api/block.c)
nexus_io_domain(block_async ALIAS IOBlockAsync SOURCES src/api/block_async.c
    DEPENDS nexus_io_block Nexus::CoreRequest
)
nexus_io_domain(sdio_io ALIAS IOSDIO SOURCES src/api/sdio_io.c
    DEPENDS nexus_io_block Nexus::CoreRequest
)
nexus_io_domain(external_bus ALIAS IOExternalBus SOURCES src/api/external_bus.c)
nexus_io_domain(parallel16 ALIAS IOParallel16 SOURCES src/api/parallel16.c)
nexus_io_domain(memory_window ALIAS IOMemoryWindow
    SOURCES src/api/memory_window.c
)
nexus_io_domain(watchdog ALIAS IOWatchdog SOURCES ${nx_io_watchdog_sources})
nexus_io_domain(exti ALIAS IOEXTI SOURCES ${nx_io_exti_sources} DEPENDS nexus_io_wake)
nexus_io_domain(pwm ALIAS IOTimer SOURCES ${nx_io_pwm_sources})
nexus_io_domain(dac ALIAS IODAC SOURCES src/api/dac.c)
nexus_io_domain(crc ALIAS IOCRC SOURCES src/api/crc.c)
nexus_io_domain(cipher ALIAS IOCipher SOURCES src/api/cipher.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(hash ALIAS IOHash SOURCES src/api/hash.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(p256_signer ALIAS IOP256Signer SOURCES src/api/p256_signer.c)
nexus_io_domain(display ALIAS IODisplay SOURCES src/api/display.c
    DEPENDS nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(image ALIAS IOImage SOURCES src/api/image.c
    DEPENDS nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(dac_tx ALIAS IODACTx SOURCES src/api/dac_tx.c
    DEPENDS nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(adc ALIAS IOADC SOURCES src/api/adc.c
    DEPENDS nexus_io_adc_format
)
nexus_io_domain(adc_observer ALIAS IOADCObserver
    SOURCES src/mechanisms/adc_observer.c
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(adc_stream ALIAS IOADCStream
    SOURCES src/mechanisms/adc_stream_profile.c
    DEPENDS nexus_io_adc nexus_io_stream_profile_storage
    PRIVATE_DEPENDS Nexus::Arch
)
nexus_io_domain(can ALIAS IOCAN SOURCES src/api/can.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(cec ALIAS IOCEC SOURCES src/api/cec.c)
nexus_io_domain(usb_profile EXPLICIT ALIAS IOUSBProfile
    SOURCES src/mechanisms/usb_profile.c
)
nexus_io_domain(usb_device ALIAS IOUSBDevice SOURCES src/api/usb_device.c
    DEPENDS nexus_io_usb_profile nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(usb_host ALIAS IOUSBHost SOURCES src/api/usb_host.c
    DEPENDS nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(usb_otg EXPLICIT ALIAS IOUSBOTG SOURCES src/api/usb_otg.c
    DEPENDS nexus_io_usb_device nexus_io_usb_host
)
nexus_io_domain(mdio EXPLICIT ALIAS IOMDIO SOURCES src/api/mdio.c)
nexus_io_domain(eth ALIAS IOEthernet SOURCES src/api/ethernet.c
    DEPENDS nexus_io_mdio nexus_io_dma nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(eth_frames ALIAS IOEthernetFrames SOURCES src/api/ethernet_frames.c
    DEPENDS nexus_io_eth Nexus::CoreRequest
)
nexus_io_domain(timer_capture ALIAS IOTimerCapture SOURCES src/api/timer_capture.c
    DEPENDS nexus_io_wake
)
nexus_io_domain(advanced_pwm ALIAS IOAdvancedPWM SOURCES src/api/advanced_pwm.c
    DEPENDS nexus_io_wake
)
nexus_io_domain(pwm_group ALIAS IOPWMGroup SOURCES src/api/pwm_group.c
    DEPENDS nexus_io_wake
)
nexus_io_domain(encoder ALIAS IOEncoder SOURCES src/api/encoder.c)
nexus_io_domain(pwm_adc ALIAS IOPWMADC SOURCES src/api/pwm_adc.c
    DEPENDS nexus_io_adc Nexus::CoreRequest
)
nexus_io_domain(pwm_adc_loop ALIAS IOPWMADCLoop SOURCES src/api/pwm_adc_loop.c
    DEPENDS nexus_io_adc_format Nexus::CoreRequest
)
nexus_io_domain(power_stage ALIAS IOPowerStage SOURCES src/api/power_stage.c
    DEPENDS Nexus::CoreRequest
)
nexus_io_domain(can_fd ALIAS IOCANFD SOURCES src/api/can_fd.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(adc_group ALIAS IOADCGroup SOURCES src/api/adc_group.c
    DEPENDS nexus_io_adc Nexus::CoreRequest
)
nexus_io_domain(rtc ALIAS IORTC SOURCES src/api/rtc.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(lptim ALIAS IOLPTIM SOURCES src/api/lptim.c
    DEPENDS nexus_io_wake Nexus::CoreRequest
)
nexus_io_domain(current_ref ALIAS IOCurrentRef SOURCES src/api/current_ref.c)
nexus_io_domain(entropy ALIAS IOEntropy SOURCES src/api/entropy.c)
nexus_io_domain(audio ALIAS IOAudio SOURCES src/api/audio.c
    DEPENDS nexus_io_frame_stream
)
nexus_io_domain(capture ALIAS IOCapture SOURCES src/api/capture.c
    DEPENDS nexus_io_frame_stream
)
nexus_io_domain(timer_pulse ALIAS IOTimerPulse SOURCES src/api/timer_pulse.c
    DEPENDS Nexus::CoreRequest
)
nexus_io_domain(timer_sequence ALIAS IOTimerSequence SOURCES src/api/timer_sequence.c
    DEPENDS nexus_io_frame_stream
)

nexus_io_domain(cycle_probe EXPLICIT ALIAS IOCycleProbe
    SOURCES src/mechanisms/cycle_probe.c
    DEPENDS nexus_io_uart_word nexus_io_spi_dma_transaction
    PRIVATE_DEPENDS Nexus::ArchCycle
)

# Common observation is usable without a physical controller. Every other
# source is compiled only through a selected domain or explicit consumer target.
add_library(
    nexus_io_observation
    OBJECT
    src/mechanisms/diagnostic.c
    src/mechanisms/observation.c
)
target_link_libraries(
    nexus_io_observation
    PUBLIC nexus_io_contract Nexus::CoreTime
    PRIVATE nexus_build_options nexus_owned_warnings
)
# The explicit IO aggregate and a narrow Native assembly share these objects.
function(nexus_link_io_domains target)
    target_link_libraries(${target} PUBLIC nexus_io_observation)
    list(REMOVE_DUPLICATES ARGN)
    foreach(domain IN LISTS ARGN)
        if(NOT TARGET nexus_io_${domain})
            message(
                FATAL_ERROR
                "No I/O source contract for required domain ${domain}"
            )
        endif()
        target_link_libraries(${target} PUBLIC nexus_io_${domain})
    endforeach()
endfunction()

add_library(nexus_io STATIC)
if(
    _nexus_runtime_scope
    OR NOT DEFINED NEXUS_SOC_FAMILY
    OR NEXUS_SOC_FAMILY STREQUAL "native"
)
    nexus_link_io_domains(nexus_io ${_nexus_public_io})
else()
    if(NOT DEFINED NEXUS_REQUIRED_IO_DOMAINS)
        message(FATAL_ERROR "Missing resolved public I/O requirements")
    endif()
    nexus_link_io_domains(nexus_io ${NEXUS_REQUIRED_IO_DOMAINS})
endif()
add_library(Nexus::IO ALIAS nexus_io)
