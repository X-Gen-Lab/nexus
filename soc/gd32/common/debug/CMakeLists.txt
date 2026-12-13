# Debug-only public target. A normal image does not compile or retain it.
add_library(nexus_gd32_debug_hold STATIC EXCLUDE_FROM_ALL debug_hold.c)
add_library(Nexus::GD32DebugHold ALIAS nexus_gd32_debug_hold)
target_include_directories(
    nexus_gd32_debug_hold
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_gd32_debug_hold
    PUBLIC Nexus::CoreTypes
    PRIVATE
        ${gd_debug_usage}
        Nexus::Arch
        nexus_build_options
        nexus_owned_warnings
)
