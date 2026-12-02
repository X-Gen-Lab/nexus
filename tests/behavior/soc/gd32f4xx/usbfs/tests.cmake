set(gd_usb_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_usb_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_usb_spl "${gd_usb_sdk}/GD32F4xx_standard_peripheral")
set(gd_usb_dwc "${NEXUS_SOURCE_DIR}/io/private/dwc_otg_device")
set(gd_usb_cdc
    "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/gd32f470_usb_cdc"
)
set(gd_usb_msc
    "${NEXUS_SOURCE_DIR}/tests/integration/assemblies/gd32f470_usb_msc"
)
nexus_google_test(gd32f470_usbfs_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/device_test.cpp" "${gd_usb_cdc}/class.c" "${gd_usb_msc}/device_class.c"
        "${gd_usb_soc}/drivers/usb/device.c" "${gd_usb_dwc}/usb_device_controller.c"
        "${NEXUS_SOURCE_DIR}/tests/support/native/drivers/usb_device.c"
        "${gd_usb_spl}/Source/gd32f4xx_rcu.c"
    INCLUDES "${gd_usb_cdc}" "${gd_usb_msc}" "${NEXUS_SOURCE_DIR}/tests/support/native/include" "${gd_usb_soc}" "${gd_usb_soc}/private" "${gd_usb_soc}/drivers/usb" "${gd_usb_dwc}"
        "${NEXUS_SOURCE_DIR}/tests/support/native/drivers"
    LIBRARIES Nexus::USBControl Nexus::USBACM Nexus::USBMSC Nexus::USBDescriptors Nexus::IO Nexus::Arch Nexus::IODMA Nexus::IOUSBDevice
)
nexus_use_cmsis_core(gd32f470_usbfs_test)
target_include_directories(
    gd32f470_usbfs_test
    SYSTEM
    PRIVATE
        "${gd_usb_sdk}/CMSIS/GD/GD32F4xx/Include"
        "${gd_usb_spl}/Include"
        "${gd_usb_sdk}/GD32F4xx_usb_library/driver/Include"
)
target_compile_definitions(
    gd32f470_usbfs_test
    PRIVATE GD32F470 NX_DWC_GD32F470_FS=1
)
target_compile_options(
    gd32f470_usbfs_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(gd32f470_usbfs_test PRIVATE -Wl,--gc-sections)
set_property(
    SOURCE "${gd_usb_spl}/Source/gd32f4xx_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
