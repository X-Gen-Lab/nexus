set(gd_host_consumer
    "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/gd32f470_usbhost"
)
set(gd_host_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_host_fw "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_host_spl "${gd_host_fw}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f470_usbhost_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/host_test.cpp" "${gd_host_consumer}/probe.c"
        "${gd_host_soc}/drivers/usb/host.c" "${gd_host_soc}/drivers/usb/hs_io.c"
        "${gd_host_spl}/Source/gd32f4xx_rcu.c"
    INCLUDES "${gd_host_consumer}" "${gd_host_soc}" "${gd_host_soc}/private" "${gd_host_soc}/drivers/usb"
        "${NEXUS_SOURCE_DIR}/tests/support/native/include"
    LIBRARIES Nexus::CoreTime nexus_ip_dwc_otg_device_headers Nexus::IOUSBHost Nexus::Arch
)
nexus_use_cmsis_core(gd32f470_usbhost_test)
target_include_directories(
    gd32f470_usbhost_test
    SYSTEM
    PRIVATE
        "${gd_host_fw}/CMSIS/GD/GD32F4xx/Include"
        "${gd_host_spl}/Include"
        "${gd_host_fw}/GD32F4xx_usb_library/driver/Include"
)
target_compile_definitions(gd32f470_usbhost_test PRIVATE GD32F470)
target_compile_options(
    gd32f470_usbhost_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(gd32f470_usbhost_test PRIVATE -Wl,--gc-sections)
set_property(
    SOURCE "${gd_host_spl}/Source/gd32f4xx_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
