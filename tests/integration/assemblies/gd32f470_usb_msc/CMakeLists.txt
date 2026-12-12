cmake_minimum_required(VERSION 3.31)
project(gd32f470_usb_msc LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_LIST_DIR}/assembly.toml")
nexus_add_firmware(gd32f470_usb_msc SOURCES main.c device_class.c)
nexus_target_warnings(gd32f470_usb_msc STRICT)
target_link_libraries(
    gd32f470_usb_msc
    PRIVATE Nexus::USBControl Nexus::USBDescriptors Nexus::USBMSC
)
