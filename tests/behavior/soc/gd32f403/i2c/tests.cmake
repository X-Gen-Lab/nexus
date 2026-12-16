# Run the same message and bus-fault model against the distinct F403 SPL.
set(gd403_i2c_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_i2c_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_i2c_spl "${gd403_i2c_sdk}/GD32F403_standard_peripheral")
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
foreach(i2c_suite IN ITEMS gd32f403_i2c_test gd32f403_smbus_test)
    nexus_google_test(
        ${i2c_suite}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/../../gd32f4xx/i2c_test.cpp"
            "${gd403_i2c_soc}/../common/i2c/master.c"
            "${gd403_i2c_soc}/drivers/i2c/pins.c"
            "${gd403_i2c_spl}/Source/gd32f403_i2c.c"
            "${gd403_i2c_spl}/Source/gd32f403_gpio.c"
            "${gd403_i2c_spl}/Source/gd32f403_rcu.c"
        LIBRARIES Nexus::CoreTime Nexus::IOI2C Nexus::Arch
        INCLUDES "${gd403_i2c_soc}" "${gd403_i2c_soc}/../common/i2c" "${NEXUS_SOURCE_DIR}/io/private"
    )
    nexus_use_cmsis_core(${i2c_suite})
    nexus_gd32_scs(${i2c_suite})
    target_compile_definitions(${i2c_suite} PRIVATE GD32F403)
    target_include_directories(
        ${i2c_suite}
        SYSTEM
        PRIVATE
            "${gd403_i2c_sdk}/CMSIS/GD/GD32F403/Include"
            "${gd403_i2c_spl}/Include"
    )
    target_compile_options(
        ${i2c_suite}
        PRIVATE
            -ffunction-sections
            -fdata-sections
            "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
    )
    target_link_options(
        ${i2c_suite}
        PRIVATE
            -Wl,--gc-sections
            -Wl,--wrap=i2c_deinit,--wrap=i2c_start_on_bus,--wrap=i2c_stop_on_bus
            -Wl,--wrap=i2c_master_addressing,--wrap=i2c_flag_clear
            -Wl,--wrap=i2c_data_transmit,--wrap=i2c_data_receive
    )
endforeach()
target_link_libraries(gd32f403_i2c_test PRIVATE Nexus::AT24C02)
target_link_libraries(gd32f403_smbus_test PRIVATE Nexus::SMBusTransaction)
target_compile_definitions(gd32f403_smbus_test PRIVATE NX_GD32_SMBUS_HOST=1)
target_include_directories(
    gd32f403_smbus_test
    PRIVATE "${gd403_i2c_soc}/../common/i2c/include"
)
set_property(
    SOURCE
        "${gd403_i2c_spl}/Source/gd32f403_i2c.c"
        "${gd403_i2c_spl}/Source/gd32f403_gpio.c"
        "${gd403_i2c_spl}/Source/gd32f403_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)

target_link_options(
    gd32f403_smbus_test
    PRIVATE -Wl,--wrap=nx_gd32_smbus_alert_low
)
