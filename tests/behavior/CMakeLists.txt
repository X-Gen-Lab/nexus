# Host behavior tests use the ordinary platform targets and pinned framework.
# Author: Nexus Team
if(CMAKE_CROSSCOMPILING OR NOT NEXUS_SOC_FAMILY STREQUAL "native")
    message(FATAL_ERROR "GoogleTest/GoogleMock require the Native test profile")
endif()
include("${NEXUS_SOURCE_DIR}/tests/cmake/GoogleTest.cmake")
include("${NEXUS_SOURCE_DIR}/tests/cmake/CMSISHostModel.cmake")
nexus_host_google_test()
set(nexus_google_root "${CMAKE_CURRENT_SOURCE_DIR}")
include("${NEXUS_SOURCE_DIR}/tests/cmake/BehaviorTest.cmake")
add_custom_target(nexus_google_contracts)

# Include domain entries in one scope so model source properties stay explicit.
foreach(
    nexus_behavior_domain
    core
    arch
    platform
    components
    io
    os
    esp_advanced
    esp_arch
    esp_connect
    esp_io
    esp_memory
    esp_network
    esp_os
)
    include("${nexus_google_root}/${nexus_behavior_domain}/tests.cmake")
endforeach()
# Map only the GD32 fixtures that use the Cortex register page. Select the
# CMSIS virtual vector header before the device header expands its inlines.
function(nexus_gd32_scs target)
    # Use the CMSIS default cmsis_vectab_virtual.h so the compiler and
    # project analyzers resolve the bridge through the same include path.
    target_compile_definitions(${target} PRIVATE CMSIS_VECTAB_VIRTUAL=1)
endfunction()

# Include one family and group at a time. A leaf can refine its labels
# without leaking them into the next suite in this directory.
foreach(
    group
    can
    crc
    watchdog
    pwm
    identity
    debug_hold
    spi_words
    wwdgt
)
    block()
        set(nexus_behavior_domain "soc;gd32f4xx;${group}")
        include("${nexus_google_root}/soc/gd32/${group}/tests.cmake")
    endblock()
endforeach()

foreach(
    group
    gpio
    exti
    spi_quad
    system
    fwdgt
    stop
    uart
    flash
    i2c
    adc
    audio
    rtc
)
    block()
        set(nexus_behavior_domain "soc;gd32f403;${group}")
        include("${nexus_google_root}/soc/gd32f403/${group}/tests.cmake")
    endblock()
endforeach()

include("${nexus_google_root}/soc/gd32f4xx/tests.cmake")
include("${nexus_google_root}/soc/stm32/stm32f4/tests.cmake")
include("${nexus_google_root}/soc/stm32/stm32f4/shared_models.cmake")
include("${nexus_google_root}/soc/stm32/stm32f1/tests.cmake")
# Check the public CTest selectors after all includes. Keep this independent
# of the domain used to register each test, including mixed-family suites.
get_property(contracts DIRECTORY PROPERTY TESTS)
foreach(contract IN LISTS contracts)
    if(contract MATCHES "^(nexus_)?gd(32f)?403_")
        set(family gd32f403)
    elseif(contract MATCHES "^(nexus_)?gd32f4([0-9][0-9]|xx)_")
        set(family gd32f4xx)
    else()
        continue()
    endif()
    get_property(labels TEST "${contract}" PROPERTY LABELS)
    list(FILTER labels INCLUDE REGEX "^(gd32|stm32)")
    if(NOT labels STREQUAL family)
        message(
            FATAL_ERROR
            "${contract} requires exactly the family label ${family}, got '${labels}'"
        )
    endif()
endforeach()

include("${NEXUS_SOURCE_DIR}/tests/cmake/GooglePlan.cmake")
