# Each family executes its original SPL and independent APB/GPIO-free owner.
set(gd_window_driver "${NEXUS_SOURCE_DIR}/soc/gd32/common/wwdgt")
foreach(window_family IN ITEMS gd32f403 gd32f4xx)
    if(window_family STREQUAL "gd32f403")
        set(window_macro GD32F403)
        set(window_firmware GD32F403)
    else()
        set(window_macro GD32F470)
        set(window_firmware GD32F4xx)
    endif()
    set(window_soc "${NEXUS_SOURCE_DIR}/soc/gd32/${window_family}")
    set(window_sdk
        "${NEXUS_SOURCE_DIR}/vendors/gigadevice/${window_family}/Firmware"
    )
    set(window_spl "${window_sdk}/${window_firmware}_standard_peripheral")
    foreach(window_mode IN ITEMS poll warning)
        set(suite "${window_family}_wwdgt_${window_mode}_test")
        set(nexus_behavior_domain "soc;${window_family};wwdgt")
        nexus_google_test(${suite} SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/window_test.cpp"
            "${gd_window_driver}/window.c"
            "${window_spl}/Source/${window_family}_wwdgt.c"
            "${window_spl}/Source/${window_family}_rcu.c"
            LIBRARIES Nexus::IOWatchdog Nexus::Arch
            INCLUDES "${gd_window_driver}" "${gd_window_driver}/include" "${window_soc}" "${window_soc}/private"
        )
        nexus_use_cmsis_core(${suite})
        nexus_gd32_scs(${suite})
        target_compile_options(${suite} PRIVATE -includegd32_debug.h)
        target_compile_definitions(${suite} PRIVATE ${window_macro})
        target_include_directories(
            ${suite}
            SYSTEM
            PRIVATE
                "${window_sdk}/CMSIS/GD/${window_firmware}/Include"
                "${window_spl}/Include"
        )
        target_compile_options(
            ${suite}
            PRIVATE
                -ffunction-sections
                -fdata-sections
                "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
        )
        target_link_options(
            ${suite}
            PRIVATE
                -Wl,--gc-sections,--wrap=wwdgt_enable,--wrap=wwdgt_counter_update
        )
        if(window_mode STREQUAL "warning")
            target_compile_definitions(${suite} PRIVATE NX_GD_WWDGT_WARNING=1)
            target_compile_options(
                ${suite}
                PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/nvic_model.h"
            )
        endif()
    endforeach()
    set_property(
        SOURCE
            "${window_spl}/Source/${window_family}_wwdgt.c"
            "${window_spl}/Source/${window_family}_rcu.c"
        APPEND
        PROPERTY COMPILE_OPTIONS -Wno-conversion
    )
endforeach()
