# The selected CPU implementation has no vendor or kernel include surface.
if(NEXUS_CPU_ARCH STREQUAL "native")
    set(nexus_arch_port native)
    set(nexus_arch_directory native)
elseif(NEXUS_CPU_ARCH MATCHES "^cortex-m(0|0plus|3|4|7|23|33|55|85)$")
    set(nexus_arch_port cortex_m)
    set(nexus_arch_directory arm/cortex_m)
else()
    message(FATAL_ERROR "Unsupported CPU architecture: ${NEXUS_CPU_ARCH}")
endif()
add_library(
    nexus_arch
    STATIC
    "${nexus_arch_directory}/nx_arch_${nexus_arch_port}.c"
    nx_arch_features.c
    arm/cortex_m/nx_arch_sleep.c
)
add_library(
    nexus_arch_cache
    STATIC
    EXCLUDE_FROM_ALL
    arm/cortex_m/nx_arch_cache.c
    arm/cortex_m/nx_arch_cache_control.c
)
add_library(
    nexus_arch_protection
    STATIC
    EXCLUDE_FROM_ALL
    arm/cortex_m/nx_arch_mpu.c
    arm/cortex_m/nx_arch_security.c
    arm/cortex_m/nx_arch_nonsecure.c
)
target_include_directories(
    nexus_arch
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(nexus_arch PUBLIC nexus_abi_options)
target_link_libraries(nexus_arch_cache PUBLIC nexus_arch)
target_link_libraries(nexus_arch_protection PUBLIC nexus_arch)
set(nexus_arch_capabilities
    NEXUS_ARCH_HAS_DWT_CYCCNT
    NEXUS_ARCH_DCACHE_LINE_BYTES
    NEXUS_ARCH_ICACHE_LINE_BYTES
    NEXUS_ARCH_MPU_VERSION
    NEXUS_ARCH_SECURITY_STATE
    NEXUS_ARCH_HAS_SAU
)
set(nexus_arch_definitions "")
foreach(capability IN LISTS nexus_arch_capabilities)
    if(nexus_arch_port STREQUAL "native")
        if(DEFINED ${capability} AND NOT "${${capability}}" STREQUAL "0")
            message(
                FATAL_ERROR
                "Native cannot declare CPU hardware: ${capability}"
            )
        endif()
        set(${capability} 0)
    elseif(NOT DEFINED ${capability})
        message(FATAL_ERROR "Missing reviewed CPU capability: ${capability}")
    endif()
    list(APPEND nexus_arch_definitions ${capability}=${${capability}})
endforeach()
if(
    NOT NEXUS_ARCH_HAS_DWT_CYCCNT MATCHES "^[01]$"
    OR NOT NEXUS_ARCH_HAS_SAU MATCHES "^[01]$"
    OR NOT NEXUS_ARCH_DCACHE_LINE_BYTES MATCHES "^(0|32)$"
    OR NOT NEXUS_ARCH_ICACHE_LINE_BYTES MATCHES "^(0|32)$"
    OR NOT NEXUS_ARCH_MPU_VERSION MATCHES "^(0|7|8)$"
    OR NOT NEXUS_ARCH_SECURITY_STATE MATCHES "^[012]$"
)
    message(FATAL_ERROR "Invalid reviewed CPU mechanism capability")
endif()
set(nexus_arch_targets nexus_arch nexus_arch_cache nexus_arch_protection)
if(nexus_arch_port STREQUAL "native")
    add_library(Nexus::ArchCycle ALIAS nexus_arch)
else()
    add_library(
        nexus_arch_cycle
        STATIC
        EXCLUDE_FROM_ALL
        arm/cortex_m/nx_arch_cycle.c
    )
    target_link_libraries(nexus_arch_cycle PUBLIC nexus_arch)
    add_library(Nexus::ArchCycle ALIAS nexus_arch_cycle)
    list(APPEND nexus_arch_targets nexus_arch_cycle)
endif()
foreach(target IN LISTS nexus_arch_targets)
    target_compile_definitions(${target} PRIVATE ${nexus_arch_definitions})
    target_link_libraries(
        ${target}
        PRIVATE nexus_build_options nexus_owned_warnings
    )
endforeach()
if(nexus_arch_port STREQUAL "native" AND NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(nexus_arch PRIVATE Threads::Threads)
endif()
add_library(Nexus::Arch ALIAS nexus_arch)
add_library(Nexus::ArchCache ALIAS nexus_arch_cache)
add_library(Nexus::ArchProtection ALIAS nexus_arch_protection)
if(NEXUS_CPU_ARCH STREQUAL "cortex-m7")
    target_compile_definitions(
        nexus_arch_cache
        PRIVATE NEXUS_ARCH_CACHE_CONTROL_M7=1
    )
else()
    target_compile_definitions(
        nexus_arch_cache
        PRIVATE NEXUS_ARCH_CACHE_CONTROL_M7=0
    )
endif()
