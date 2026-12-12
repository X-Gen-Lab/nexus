function(nexus_gd_window_warning target)
    if("watchdog/WWDGT/window-early-warning" IN_LIST NEXUS_SELECTED_CONTROLLERS)
        target_compile_definitions(${target} PRIVATE NX_GD_WWDGT_WARNING=1)
        target_include_directories(
            ${target}
            PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
        )
        add_library(nexus_gd_window_warning INTERFACE)
        target_include_directories(
            nexus_gd_window_warning
            INTERFACE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
        )
        target_link_libraries(
            nexus_gd_window_warning
            INTERFACE ${target} Nexus::IOWatchdog
        )
        add_library(Nexus::GD32WindowWarning ALIAS nexus_gd_window_warning)
    endif()
endfunction()
