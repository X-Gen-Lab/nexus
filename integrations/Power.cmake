# Only composition may attach code that calls generated platform operations.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/platform/TargetPolicy.cmake")

function(_nexus_prepare_bridge owner role)
    if(NOT TARGET "${owner}")
        message(FATAL_ERROR "Provider requires a local ${role} object")
    endif()
    get_target_property(kind "${owner}" TYPE)
    get_target_property(imported "${owner}" IMPORTED)
    get_target_property(alias "${owner}" ALIASED_TARGET)
    if(imported OR alias OR NOT kind STREQUAL "OBJECT_LIBRARY")
        message(FATAL_ERROR "Provider requires a local ${role} object")
    endif()
    if(role STREQUAL "power" AND NOT NEXUS_BACKEND STREQUAL "baremetal")
        message(FATAL_ERROR "Provider requires a baremetal power bridge")
    endif()
    nexus_apply_target_policy("${owner}")
    target_include_directories(
        "${owner}"
        PRIVATE "${NEXUS_SOURCE_DIR}/platform/include"
    )
endfunction()

function(_nexus_bind_power platform provider)
    get_property(power TARGET "${provider}" PROPERTY NEXUS_POWER_BINDING)
    list(LENGTH power count)
    if(count)
        if(NOT count EQUAL 1)
            message(FATAL_ERROR "Provider requires exactly one power owner")
        endif()
        _nexus_prepare_bridge("${power}" power)
        target_include_directories("${power}" PRIVATE "${NEXUS_CONFIG_DIR}")
        target_sources("${platform}" PRIVATE "$<TARGET_OBJECTS:${power}>")
    endif()

    # The provider owns MMIO. Only the selected bridge sees the OS timer ABI.
    # The strong getter and SysTick entry must precede every weak archive.
    get_property(owner TARGET "${provider}" PROPERTY NEXUS_TIMEBASE_BINDING)
    list(LENGTH owner count)
    if(NOT NEXUS_OS_TIMEBASE_LOWPOWER)
        if(count)
            message(FATAL_ERROR "Provider has an unexpected timebase owner")
        endif()
        return()
    endif()
    if(
        NOT NEXUS_BACKEND STREQUAL "freertos"
        OR NOT TARGET nexus_freertos_timebase_port
    )
        message(FATAL_ERROR "Selected platform requires FreeRTOS timebase port")
    endif()
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Provider requires exactly one timebase owner")
    endif()
    _nexus_prepare_bridge("${owner}" timebase)
    target_link_libraries("${owner}" PRIVATE nexus_freertos_timebase_port)
    target_sources("${platform}" INTERFACE "$<TARGET_OBJECTS:${owner}>")
endfunction()
