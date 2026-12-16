# Optional enhanced SPI contracts exercise the production providers directly.
nexus_google_test(nexus_spi_transaction_test
    SOURCES "${nexus_google_root}/io/spi_transaction_test.cpp"
    LIBRARIES nexus_native_spi Nexus::IOSPITransaction
    INCLUDES
        "${NEXUS_SOURCE_DIR}/tests/support/native/drivers"
        "${NEXUS_SOURCE_DIR}/tests/support/native/include"
)

nexus_google_test(nexus_stm32_spi_transaction_test STM32F4_LL
    SOURCES "${nexus_google_root}/io/spi_transaction_provider_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/spi/spi.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    LIBRARIES nexus_native_clock Nexus::IOSPITransaction Nexus::CoreTime Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
)
target_include_directories(
    nexus_stm32_spi_transaction_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_spi_transaction_test)
target_compile_definitions(
    nexus_stm32_spi_transaction_test
    PRIVATE NEXUS_STM32_MODEL STM32F407xx NX_SPI_TRANSACTION_STM32
)
target_compile_options(
    nexus_stm32_spi_transaction_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/spi/spi_transaction_model.h"
)

nexus_google_test(nexus_stm32_spi_dma_sequence_test STM32F4_LL
    SOURCES "${nexus_google_root}/io/spi_dma_sequence_provider_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/spi/spi.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/spi/spi_dma.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    LIBRARIES Nexus::NativeModel Nexus::Arch
    INCLUDES "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/io/private"
)
target_include_directories(
    nexus_stm32_spi_dma_sequence_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32_spi_dma_sequence_test)
target_compile_definitions(
    nexus_stm32_spi_dma_sequence_test
    PRIVATE
        NEXUS_STM32_MODEL
        STM32F407xx
        NX_SPI_TRANSACTION_STM32
        NX_STM32F4_SPI_DMA_SEQUENCE=1
)
target_compile_options(
    nexus_stm32_spi_dma_sequence_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/spi/spi_dma_sequence_model.h"
)

# Owner contracts reuse each family's exact provider graph and register model.
function(nexus_spi_dma_owner_contract name reference)
    get_property(sources TARGET ${reference} PROPERTY SOURCES)
    get_property(libraries TARGET ${reference} PROPERTY LINK_LIBRARIES)
    get_property(includes TARGET ${reference} PROPERTY INCLUDE_DIRECTORIES)
    get_property(
        system_includes
        TARGET ${reference}
        PROPERTY SYSTEM_INCLUDE_DIRECTORIES
    )
    get_property(definitions TARGET ${reference} PROPERTY COMPILE_DEFINITIONS)
    get_property(options TARGET ${reference} PROPERTY COMPILE_OPTIONS)
    set(owned_includes)
    set(sdk_includes)
    foreach(directory IN LISTS includes)
        string(FIND "${directory}" "${NEXUS_SOURCE_DIR}/vendors/" sdk_prefix)
        if(sdk_prefix EQUAL 0)
            list(APPEND sdk_includes "${directory}")
        else()
            list(APPEND owned_includes "${directory}")
        endif()
    endforeach()
    nexus_google_test(${name} SOURCES ${sources}
        LIBRARIES ${libraries} Nexus::SPIDMATransactionOwner
        INCLUDES ${owned_includes}
    )
    target_include_directories(
        ${name}
        SYSTEM
        PRIVATE ${system_includes} ${sdk_includes}
    )
    target_compile_definitions(
        ${name}
        PRIVATE ${definitions} NX_SPI_DMA_OWNER_TEST
    )
    target_compile_options(${name} PRIVATE ${options})
endfunction()
nexus_spi_dma_owner_contract(nexus_stm32_spi_dma_owner_test
    nexus_stm32_spi_dma_sequence_test
)
