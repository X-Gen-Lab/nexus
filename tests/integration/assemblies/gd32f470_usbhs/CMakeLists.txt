cmake_minimum_required(VERSION 3.31)
project(gd32f470_usbhs LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
if(NOT NEXUS_ASSEMBLY_FILE)
    set(NEXUS_ASSEMBLY_FILE "${CMAKE_CURRENT_LIST_DIR}/internal.toml")
endif()
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32f470_usbhs SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../gd32f470_usb_cdc/main.c" "${CMAKE_CURRENT_SOURCE_DIR}/../gd32f470_usb_cdc/class.c")
nexus_target_warnings(gd32f470_usbhs STRICT)
target_link_libraries(
    gd32f470_usbhs
    PRIVATE Nexus::USBControl Nexus::USBACM Nexus::USBDescriptors
)
