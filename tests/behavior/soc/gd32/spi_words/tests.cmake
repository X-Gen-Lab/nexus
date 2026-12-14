include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
foreach(family IN ITEMS gd32f403 gd32f4xx)
    set(standard GD32F4xx)
    set(device GD32F470)
    if(family STREQUAL "gd32f403")
        set(standard GD32F403)
        set(device GD32F403)
    endif()
    set(owner "${NEXUS_SOURCE_DIR}/soc/gd32/common/spi_words")
    set(pads "${NEXUS_SOURCE_DIR}/soc/gd32/${family}/drivers/spi")
    set(soc "${NEXUS_SOURCE_DIR}/soc/gd32/${family}")
    set(firmware "${NEXUS_SOURCE_DIR}/vendors/gigadevice/${family}/Firmware")
    set(spl "${firmware}/${standard}_standard_peripheral")
    set(target "${family}_spi_words_test")
    set(nexus_behavior_domain "soc;${family};spi_words")
    nexus_google_test(${target}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/spi_words_test.cpp"
            "${owner}/spi.c" "${owner}/gd_spi_core_ops.c" "${pads}/pads.c"
            "${spl}/Source/${family}_spi.c" "${spl}/Source/${family}_rcu.c"
        LIBRARIES Nexus::IOSPITransaction Nexus::CoreTime Nexus::Arch
        INCLUDES "${owner}" "${pads}" "${soc}" "${soc}/private" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE "${firmware}/CMSIS/GD/${standard}/Include" "${spl}/Include"
    )
    nexus_use_cmsis_core(${target})
    nexus_gd32_scs(${target})
    target_compile_definitions(${target} PRIVATE ${device})
    target_link_options(
        ${target}
        PRIVATE
            -Wl,--wrap=rcu_periph_reset_disable,--wrap=spi_i2s_data_transmit,--wrap=spi_i2s_data_receive
    )
    set_property(
        SOURCE "${spl}/Source/${family}_spi.c" "${spl}/Source/${family}_rcu.c"
        APPEND
        PROPERTY COMPILE_OPTIONS -Wno-conversion
    )
endforeach()
