# Each exact cold wrapper executes through its actual generated public factory.
foreach(
    cold_uart_mode
    irq
    irq-wire
    irq-words
    irq-blocks
    dma-tx
    rx-dma-idle
    rx-dma-continuous
    dma-duplex
    dma-duplex-continuous
)
    if(cold_uart_mode STREQUAL "irq-words")
        set(cold_uart_input
            "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/io_evolution_assembly/f407-uart9n1.toml"
        )
    else()
        set(cold_uart_input
            "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/uart_rx_compact_assembly/f407-${cold_uart_mode}.toml"
        )
    endif()
    set(cold_uart_bundle
        "${CMAKE_CURRENT_BINARY_DIR}/f407-uart-cold-${cold_uart_mode}"
    )
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${NEXUS_SOURCE_DIR}/tools/configure/configure.py" --test-support
            --source-root "${NEXUS_SOURCE_DIR}" --assembly "${cold_uart_input}"
            --output "${cold_uart_bundle}"
        RESULT_VARIABLE cold_uart_generated
        OUTPUT_VARIABLE cold_uart_output
        ERROR_VARIABLE cold_uart_error
    )
    if(NOT cold_uart_generated EQUAL 0)
        message(
            FATAL_ERROR
            "UART cold fixture rejected: ${cold_uart_output}${cold_uart_error}"
        )
    endif()
    nexus_google_configuration_inputs("${cold_uart_bundle}")
    set(cold_uart_sources
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_lifecycle.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_coordinator.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/system_lifecycle.c"
    )
    if(cold_uart_mode STREQUAL "irq-wire")
        list(
            APPEND cold_uart_sources
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_wire.c"
        )
    endif()
    set(cold_uart_rx 0)
    set(cold_uart_tx 0)
    set(cold_uart_hal FALSE)
    if(cold_uart_mode MATCHES "^(rx-dma|dma-duplex)")
        set(cold_uart_rx 1)
        list(
            APPEND cold_uart_sources
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_receive.c"
        )
    endif()
    if(cold_uart_mode MATCHES "^(dma-tx|dma-duplex)")
        set(cold_uart_tx 1)
        if(cold_uart_mode STREQUAL "dma-tx")
            set(cold_uart_hal TRUE)
            list(
                APPEND cold_uart_sources
                "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hal.c"
            )
        else()
            list(
                APPEND cold_uart_sources
                "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_dma.c"
            )
        endif()
    endif()
    if(cold_uart_mode MATCHES "^dma-duplex")
        list(
            APPEND cold_uart_sources
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_duplex.c"
        )
    elseif(cold_uart_mode STREQUAL "irq-words")
        list(
            APPEND cold_uart_sources
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_word.c"
        )
    elseif(cold_uart_mode STREQUAL "irq-blocks")
        list(
            APPEND cold_uart_sources
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_stream.c"
        )
    endif()
    string(REPLACE "-" "_" cold_uart_label "${cold_uart_mode}")
    set(cold_uart_target
        "nexus_stm32_uart_${cold_uart_label}_cold_factory_test"
    )
    nexus_google_test(${cold_uart_target} STM32F4_LL
        SOURCES "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_cold_factory_test.cpp" "${cold_uart_bundle}/bindings.c"
            ${cold_uart_sources}
        LIBRARIES Nexus::CoreTime Nexus::IOStream Nexus::IOUARTWord
        INCLUDES "${cold_uart_bundle}"
            "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
            "${NEXUS_SOURCE_DIR}/arch/include"
    )
    if(cold_uart_rx OR cold_uart_tx)
        target_link_libraries(${cold_uart_target} PRIVATE Nexus::IODMA)
    endif()
    if(NOT cold_uart_hal)
        target_include_directories(
            ${cold_uart_target}
            PRIVATE "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
        )
    endif()
    target_include_directories(
        ${cold_uart_target}
        SYSTEM
        PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
    )
    target_compile_definitions(
        ${cold_uart_target}
        PRIVATE
            STM32F407xx
            NX_COLD_RX=${cold_uart_rx}
            NX_COLD_TX=${cold_uart_tx}
            _init=nx_uart_cold_fixture_init
            _fini=nx_uart_cold_fixture_fini
    )
    if(cold_uart_mode STREQUAL "irq-words")
        target_compile_definitions(${cold_uart_target} PRIVATE NX_COLD_WORDS)
    elseif(cold_uart_mode STREQUAL "irq-blocks")
        target_compile_definitions(${cold_uart_target} PRIVATE NX_COLD_BLOCKS)
    endif()
    if(cold_uart_mode STREQUAL "irq-wire")
        target_compile_definitions(
            ${cold_uart_target}
            PRIVATE NX_COLD_WIRE_CASES
        )
    endif()
    set(cold_uart_model
        "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_cold_factory_model.h"
    )
    target_compile_options(
        ${cold_uart_target}
        PRIVATE "-include${cold_uart_model}"
    )
    if(cold_uart_hal)
        target_compile_definitions(${cold_uart_target} PRIVATE NX_COLD_HAL)
        # Official DMA flag helpers encode the mapped 32-bit silicon address.
        target_compile_options(
            ${cold_uart_target}
            PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-pointer-to-int-cast>"
        )
        nexus_use_cmsis_core(${cold_uart_target})
        nexus_stm32f407_uart_transport(${cold_uart_target})
        target_link_libraries(
            ${cold_uart_target}
            PRIVATE nexus_f407_uart_support
        )
        target_link_options(${cold_uart_target} PRIVATE -Wl,--gc-sections)
        set(cold_uart_vendor ${cold_uart_target}_stm32f407_hal)
        target_include_directories(
            ${cold_uart_vendor}
            PRIVATE "${nexus_google_root}/soc/stm32/stm32f4/uart"
        )
        target_compile_options(
            ${cold_uart_vendor}
            BEFORE
            PRIVATE "-include${cold_uart_model}"
        )
        target_compile_options(
            ${cold_uart_vendor}
            PRIVATE -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast
        )
        nexus_use_cmsis_host_model(${cold_uart_vendor})
    endif()
endforeach()

# One actual six-instance factory proves byte faces retain separate contexts.
set(qiming_uart_bundle "${CMAKE_CURRENT_BINARY_DIR}/f407-qiming-six-uarts")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${NEXUS_SOURCE_DIR}/tools/configure/configure.py" --test-support
        --source-root "${NEXUS_SOURCE_DIR}" --assembly
        "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/qiming_uart_assembly/six-irq-uarts.toml"
        --output "${qiming_uart_bundle}"
    RESULT_VARIABLE qiming_uart_generated
    OUTPUT_VARIABLE qiming_uart_output
    ERROR_VARIABLE qiming_uart_error
)
if(NOT qiming_uart_generated EQUAL 0)
    message(
        FATAL_ERROR
        "Qiming UART factory rejected: ${qiming_uart_output}${qiming_uart_error}"
    )
endif()
nexus_google_configuration_inputs("${qiming_uart_bundle}")
nexus_google_test(nexus_stm32_qiming_multi_uart_cold_factory_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_cold_factory_test.cpp" "${qiming_uart_bundle}/bindings.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_hardware.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/uart/uart_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_cold.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_lifecycle.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/platform_coordinator.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/system/system_lifecycle.c"
    LIBRARIES Nexus::CoreTime Nexus::IOUART
    INCLUDES "${qiming_uart_bundle}"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${NEXUS_SOURCE_DIR}/tests/support/arm/stm32f4"
)
target_include_directories(
    nexus_stm32_qiming_multi_uart_cold_factory_test
    SYSTEM
    PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
)
target_compile_definitions(
    nexus_stm32_qiming_multi_uart_cold_factory_test
    PRIVATE
        STM32F407xx
        NX_COLD_RX=0
        NX_COLD_TX=0
        NX_COLD_MULTI
        _init=nx_uart_cold_fixture_init
        _fini=nx_uart_cold_fixture_fini
)
target_compile_options(
    nexus_stm32_qiming_multi_uart_cold_factory_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/uart/stm32_uart_cold_factory_model.h"
)
