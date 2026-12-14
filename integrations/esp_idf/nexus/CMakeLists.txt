# ESP-IDF owns project(), startup, linker scripts, scheduler and lwIP.
get_filename_component(nx_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# IDF expands dependencies before sdkconfig exists. Direct C consumers select
# these extensions through a build property available in both expansion passes.
idf_build_get_property(nx_extensions NEXUS_IDF_EXTENSIONS)
set(nx_driver_adc esp_adc)
set(nx_driver_counter esp_driver_pcnt)
set(nx_driver_partition esp_partition)
set(nx_driver_twai esp_driver_twai)
set(nx_driver_wave esp_driver_mcpwm esp_driver_rmt)
set(nx_driver_socket lwip)
set(nx_extra_sources "")
set(nx_extra_drivers "")
foreach(nx_extension IN LISTS nx_extensions)
    if(NOT nx_extension MATCHES "^(adc|counter|partition|twai|wave|socket)$")
        message(FATAL_ERROR "Unknown Nexus IDF extension '${nx_extension}'")
    endif()
    if(nx_extension STREQUAL "socket")
        set(nx_source "socket.c")
    else()
        set(nx_source "${nx_root}/soc/espressif/advanced/${nx_extension}.c")
    endif()
    if(nx_source IN_LIST nx_extra_sources)
        message(FATAL_ERROR "Repeated Nexus IDF extension '${nx_extension}'")
    endif()
    list(APPEND nx_extra_sources "${nx_source}")
    list(APPEND nx_extra_drivers ${nx_driver_${nx_extension}})
endforeach()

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
    # SPI2 and I2C0 use the polling ports only. GPTimer has no common facade.
    set(nx_io_spi_sources ${nx_io_spi_port_sources})
    set(nx_io_i2c_sources ${nx_io_i2c_port_sources})
    set(nx_io_timer_sources "")
    file(READ "${nx_gen}/resolved.json" nx_plan)
    string(JSON nx_count LENGTH "${nx_plan}" bindings)
    math(EXPR nx_last "${nx_count} - 1")
    set(nx_providers "")
    set(nx_io_sources ${nx_io_wake_sources})
    set(nx_provider_sources "")
    foreach(nx_index RANGE ${nx_last})
        string(JSON nx_kind GET "${nx_plan}" bindings ${nx_index} kind)
        list(APPEND nx_providers "${nx_kind}")
        list(APPEND nx_io_sources ${nx_io_${nx_kind}_sources})
        list(APPEND nx_provider_sources "${nx_root}/soc/espressif/${nx_kind}.c")
    endforeach()
    # Ninja follows links and only sees their target timestamps. Revalidate
    # inputs on every build. The bundle retains timestamps for identical bytes.
    add_custom_target(
        nexus_idf_bindings
        COMMAND ${nx_generate} --expect-providers ${nx_providers}
        BYPRODUCTS "${nx_gen}/nx_idf_bindings.c" "${nx_gen}/nx_idf_bindings.h"
        VERBATIM
    )
endif()

idf_component_register(
    SRCS "time.c"
        ${NX_IDF_ARCH_SOURCES}
        "${nx_gen}/nx_idf_bindings.c"
        ${nx_core_time_sources} ${nx_core_request_sources} ${nx_core_memory_region_sources}
        ${nx_core_lifecycle_sources} ${nx_os_wait_sources} ${nx_freertos_sources}
        ${nx_io_sources}
        "${nx_root}/soc/espressif/memory/nx_esp_memory.c"
        ${nx_provider_sources}
        "${nx_root}/platform/hosted/src/hosted.c"
        ${nx_extra_sources}
    PRIV_INCLUDE_DIRS "${nx_root}/io/private"
    INCLUDE_DIRS "include" "${nx_root}/platform/hosted/include" "${nx_gen}"
        "${nx_root}/core/include" "${nx_root}/arch/include"
        "${nx_root}/io/include" "${nx_root}/os/include"
        "${nx_root}/os/esp_idf/include" "${nx_root}/soc/espressif/include"
        "${nx_root}/soc/espressif/memory/include"
        "${nx_root}/soc/espressif/advanced/include"
        "${nx_root}/components/protocols/network/include"
    REQUIRES freertos esp_hw_support
    PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_uart esp_hal_uart hal soc
        esp_driver_i2c esp_driver_spi esp_driver_ledc esp_driver_gptimer esp_system
        ${nx_extra_drivers}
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
