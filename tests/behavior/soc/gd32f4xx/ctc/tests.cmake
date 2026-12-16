set(ctc "${NEXUS_SOURCE_DIR}/soc/gd32/common/ctc")
foreach(device IN ITEMS GD32F403 GD32F470)
    string(TOLOWER "${device}" part)
    if(device STREQUAL "GD32F403")
        set(family gd32f403)
        set(sdk_family GD32F403)
        set(private "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
    else()
        set(family gd32f4xx)
        set(sdk_family GD32F4xx)
        set(private "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx/private")
    endif()
    set(vendor "${NEXUS_SOURCE_DIR}/vendors/gigadevice/${family}/Firmware")
    set(target "${part}_ctc_test")
    set(nexus_behavior_domain "soc;${family};ctc")
    nexus_google_test(
        ${target}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/ctc_test.cpp" "${ctc}/ctc.c"
        INCLUDES "${private}" "${ctc}/include"
        LIBRARIES Nexus::CoreTime Nexus::IOContract Nexus::Arch
    )
    nexus_use_cmsis_core(${target})
    nexus_gd32_scs(${target})
    target_compile_definitions(${target} PRIVATE ${device})
    target_compile_options(
        ${target}
        PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
    )
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${vendor}/CMSIS/GD/${sdk_family}/Include"
            "${vendor}/${sdk_family}_standard_peripheral/Include"
    )
endforeach()
