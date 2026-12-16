function(nexus_gd_ctc startup_usage part clock)
    if(
        NOT NEXUS_EXACT_PART STREQUAL part
        OR NOT NEXUS_SELECTED_CLOCK_PROFILE STREQUAL clock
        OR NOT NEXUS_BACKEND STREQUAL "baremetal"
        OR NEXUS_SELECTED_KINDS
        OR NOT "pin:PC14=lxtal" IN_LIST NEXUS_BOARD_RESERVED_PINS
        OR NOT "pin:PC15=lxtal" IN_LIST NEXUS_BOARD_RESERVED_PINS
    )
        message(
            FATAL_ERROR
            "CTC requires a dedicated 32768 Hz crystal assembly"
        )
    endif()

    target_compile_definitions(
        ${startup_usage}
        INTERFACE NX_GD32_CTC_SELECTED=1
    )
    add_library(
        nexus_gd32_ctc
        STATIC
        EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ctc.c"
    )
    target_include_directories(
        nexus_gd32_ctc
        PUBLIC
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
            "${NEXUS_SOURCE_DIR}/platform/include"
    )
    target_link_libraries(
        nexus_gd32_ctc
        PUBLIC Nexus::CoreTime
        PRIVATE
            ${startup_usage}
            Nexus::Arch
            Nexus::IOContract
            nexus_build_options
            nexus_owned_warnings
    )
    add_library(Nexus::GD32Ctc ALIAS nexus_gd32_ctc)
endfunction()
