# Trusted header usage is private to the selected power and lifecycle owners.
# Author: Nexus Team
add_library(nexus_clock_domain_guard INTERFACE)
target_include_directories(
    nexus_clock_domain_guard
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/private/guard"
)
add_library(nexus_clock_domain_lifecycle INTERFACE)
target_include_directories(
    nexus_clock_domain_lifecycle
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/private/lifecycle"
)

add_library(nexus_clock_domain STATIC EXCLUDE_FROM_ALL src/clock_domain.c)
target_include_directories(
    nexus_clock_domain
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_clock_domain
    PUBLIC Nexus::CoreTypes
    PRIVATE
        nexus_clock_domain_guard
        nexus_clock_domain_lifecycle
        Nexus::Arch
        nexus_build_options
        nexus_owned_warnings
)
add_library(Nexus::ClockDomain ALIAS nexus_clock_domain)
