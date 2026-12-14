# ESP-IDF owns project(), startup, linker scripts, scheduler and lwIP.
get_filename_component(nx_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

set(nx_gen "${CMAKE_CURRENT_BINARY_DIR}/bindings")
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    if(NOT IDF_TARGET MATCHES "^(esp32|esp32s3|esp32c3|esp32c6)$")
        message(FATAL_ERROR "Unsupported Nexus IDF_TARGET '${IDF_TARGET}'")
    endif()
    if(NOT IS_ABSOLUTE "${NEXUS_ASSEMBLY}")
        message(FATAL_ERROR "Pass an absolute NEXUS_ASSEMBLY TOML path")
    endif()
    idf_build_get_property(nx_python PYTHON)
    set(Python3_EXECUTABLE "${nx_python}")
    set(NEXUS_SOURCE_DIR "${nx_root}")
    set(nx_manifest "${nx_root}/.nexus-source-sdk.json")
    if(NOT EXISTS "${nx_root}/.git" AND NOT EXISTS "${nx_manifest}")
        message(
            FATAL_ERROR
            "Nexus requires a checkout or a verified Source SDK"
        )
    endif()
    include("${nx_root}/cmake/platform/SDK.cmake")
    if(EXISTS "${nx_manifest}")
        file(READ "${nx_manifest}" nx_identity)
        string(JSON nx_backend GET "${nx_identity}" profile backend)
        if(NOT nx_backend STREQUAL "idf_freertos")
            message(FATAL_ERROR "Nexus SDK lacks the hosted backend")
        endif()
        file(GLOB_RECURSE nx_inputs CONFIGURE_DEPENDS "${nx_root}/*")
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS ${nx_inputs}
        )
    endif()
    idf_build_get_property(nx_idf IDF_PATH)
    execute_process(
        COMMAND
            "${nx_python}" -B "${nx_root}/tools/esp_idf/identity.py" --sdk
            "${nx_idf}" --compiler "${CMAKE_C_COMPILER}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    include("${nx_root}/arch/esp_idf/sources.cmake")
    include("${nx_root}/cmake/SharedSources.cmake")
    idf_build_get_property(nx_sdkconfig SDKCONFIG_JSON)
    set(nx_generator "${nx_root}/tools/esp_idf/generate.py")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                # Reconfigure after withdrawal before Ninja creates an unowned output directory.
                "${nx_gen}/.nx-idf"
                "${nx_generator}"
                "${NEXUS_ASSEMBLY}"
                "${nx_sdkconfig}"
                "${nx_root}/dependencies/esp-idf.lock.json"
                "${nx_root}/tools/esp_idf/identity.py"
                "${nx_root}/tools/esp_idf/facts.py"
                "${nx_root}/tools/esp_idf/emit.py"
                "${nx_root}/soc/espressif/facts/${IDF_TARGET}.json"
                "${nx_root}/boards/espressif/${IDF_TARGET}/board.json"
                "${nx_root}/tools/configure/bundle.py"
                "${nx_root}/tools/configure/metadata.py"
                "${nx_root}/tools/configure/validation.py"
                "${nx_root}/tools/configure/resource_graph.py"
                "${nx_root}/tools/configure/providers/common.py"
                "${nx_root}/tools/configure/generation/calls.py"
    )
    set(nx_generate
        "${nx_python}"
        -B
        "${nx_generator}"
        --target
        "${IDF_TARGET}"
        --config
        "${NEXUS_ASSEMBLY}"
        --sdkconfig
        "${nx_sdkconfig}"
        --output
        "${nx_gen}"
    )
    execute_process(COMMAND ${nx_generate} COMMAND_ERROR_IS_FATAL ANY)
    # Ninja follows links and only sees their target timestamps. Revalidate
    # inputs on every build. The bundle retains timestamps for identical bytes.
    add_custom_target(
        nexus_idf_bindings
        COMMAND ${nx_generate}
        BYPRODUCTS "${nx_gen}/nx_idf_bindings.c" "${nx_gen}/nx_idf_bindings.h"
        VERBATIM
    )
endif()

idf_component_register(
    SRCS "time.c" "socket.c"
        ${NX_IDF_ARCH_SOURCES}
        "${nx_gen}/nx_idf_bindings.c"
        ${nx_core_time_sources} ${nx_core_request_sources} ${nx_core_memory_region_sources}
        ${nx_core_lifecycle_sources} ${nx_os_wait_sources} ${nx_freertos_sources}
        ${nx_io_gpio_sources} ${nx_io_uart_sources} ${nx_io_wake_sources}
        ${nx_io_i2c_sources} ${nx_io_spi_sources} ${nx_io_pwm_sources}
        ${nx_io_exti_sources} ${nx_io_watchdog_sources} ${nx_io_dma_sources}
        "${nx_root}/soc/espressif/memory/nx_esp_memory.c"
        "${nx_root}/soc/espressif/gpio.c"
        "${nx_root}/soc/espressif/uart.c"
        "${nx_root}/soc/espressif/i2c.c"
        "${nx_root}/soc/espressif/spi.c"
        "${nx_root}/soc/espressif/pwm.c"
        "${nx_root}/soc/espressif/exti.c"
        "${nx_root}/soc/espressif/timer.c"
        "${nx_root}/soc/espressif/watchdog.c"
        "${nx_root}/platform/hosted/src/hosted.c"
        "${nx_root}/soc/espressif/advanced/adc.c"
        "${nx_root}/soc/espressif/advanced/counter.c"
        "${nx_root}/soc/espressif/advanced/partition.c"
        "${nx_root}/soc/espressif/advanced/twai.c"
        "${nx_root}/soc/espressif/advanced/wave.c"
    PRIV_INCLUDE_DIRS "${nx_root}/io/private"
    INCLUDE_DIRS "include" "${nx_root}/platform/hosted/include" "${nx_gen}"
        "${nx_root}/core/include" "${nx_root}/arch/include"
        "${nx_root}/io/include" "${nx_root}/os/include"
        "${nx_root}/os/esp_idf/include" "${nx_root}/soc/espressif/include"
        "${nx_root}/soc/espressif/memory/include"
        "${nx_root}/soc/espressif/advanced/include"
        "${nx_root}/components/protocols/network/include"
    REQUIRES freertos esp_hw_support
    PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_uart esp_hal_uart hal soc lwip
        esp_driver_i2c esp_driver_spi esp_driver_ledc esp_driver_gptimer esp_system
        esp_adc esp_driver_pcnt esp_driver_mcpwm esp_driver_twai esp_driver_rmt esp_partition
)
target_compile_definitions(
    ${COMPONENT_LIB}
    PUBLIC NX_ARCH_ESP_IDF=1
    PRIVATE
        NEXUS_ARCH_HAS_DWT_CYCCNT=0
        NEXUS_ARCH_DCACHE_LINE_BYTES=0
        NEXUS_ARCH_ICACHE_LINE_BYTES=0
        NEXUS_ARCH_MPU_VERSION=0
        NEXUS_ARCH_SECURITY_STATE=0
        NEXUS_ARCH_HAS_SAU=0
        NEXUS_ARCH_CACHE_CONTROL_M7=0
)

# IDF maps the component directory. Shared source units also live above it.
if(CONFIG_APP_REPRODUCIBLE_BUILD)
    target_compile_options(
        ${COMPONENT_LIB}
        PUBLIC "-ffile-prefix-map=${nx_root}=/NEXUS_SDK"
    )
endif()

if(CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC NX_ARCH_IDF_PSRAM=1)
endif()
