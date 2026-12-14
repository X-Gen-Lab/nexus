# Compile the same CRC word contract separately against both reviewed SPLs.
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
foreach(gd_crc_part IN ITEMS GD32F403 GD32F470)
    if(gd_crc_part STREQUAL GD32F403)
        set(gd_crc_package gd32f403)
        set(gd_crc_device GD32F403)
    else()
        set(gd_crc_package gd32f4xx)
        set(gd_crc_device GD32F4xx)
    endif()
    set(gd_crc_soc "${NEXUS_SOURCE_DIR}/soc/gd32/${gd_crc_package}")
    set(gd_crc_common "${NEXUS_SOURCE_DIR}/soc/gd32/common/crc")
    set(gd_crc_sdk
        "${NEXUS_SOURCE_DIR}/vendors/gigadevice/${gd_crc_package}/Firmware"
    )
    set(gd_crc_spl "${gd_crc_sdk}/${gd_crc_device}_standard_peripheral")
    set(gd_crc_vendor "${gd_crc_spl}/Source/${gd_crc_package}_crc.c")
    set(gd_crc_rcu "${gd_crc_spl}/Source/${gd_crc_package}_rcu.c")
    set(gd_crc_test "nexus_${gd_crc_package}_crc_test")
    set(nexus_behavior_domain "soc;${gd_crc_package};crc")
    nexus_google_test(${gd_crc_test}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/crc_test.cpp"
            "${gd_crc_common}/crc.c" "${gd_crc_vendor}" "${gd_crc_rcu}"
        LIBRARIES Nexus::CoreTime Nexus::IOCRC Nexus::Arch
        INCLUDES "${gd_crc_soc}" "${gd_crc_soc}/private" "${gd_crc_common}" "${gd_crc_common}/include"
            "${NEXUS_SOURCE_DIR}/io/private"
    )
    nexus_use_cmsis_core(${gd_crc_test})
    target_compile_definitions(${gd_crc_test} PRIVATE ${gd_crc_part})
    target_include_directories(
        ${gd_crc_test}
        SYSTEM
        PRIVATE
            "${gd_crc_sdk}/CMSIS/GD/${gd_crc_device}/Include"
            "${gd_crc_spl}/Include"
    )
    target_compile_options(
        ${gd_crc_test}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/crc_model.h"
    )
    set_property(
        SOURCE "${gd_crc_vendor}"
        APPEND
        PROPERTY
            COMPILE_DEFINITIONS crc_single_data_calculate=nx_gd_test_spl_feed
    )
    set_property(
        SOURCE "${gd_crc_vendor}" "${gd_crc_rcu}"
        APPEND
        PROPERTY COMPILE_OPTIONS -Wno-conversion
    )
endforeach()
