# Optional pure descriptor validation and caller-owned EP0 orchestration.
add_library(nexus_usb_descriptors STATIC src/usb_descriptors.c)
target_include_directories(
    nexus_usb_descriptors
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_usb_descriptors
    PUBLIC Nexus::IOUSBProfile
    PRIVATE nexus_build_options nexus_owned_warnings
)
add_library(Nexus::USBDescriptors ALIAS nexus_usb_descriptors)
add_library(nexus_usb_control STATIC src/usb_control.c)
target_include_directories(
    nexus_usb_control
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_usb_control
    PUBLIC Nexus::IOUSBDevice
    PRIVATE Nexus::Arch Nexus::CoreTime nexus_build_options nexus_owned_warnings
)
add_library(Nexus::USBControl ALIAS nexus_usb_control)

# Explicit optional ACM control intent; unreferenced archive retains no instance.
add_library(nexus_usb_acm STATIC src/usb_acm.c)
target_include_directories(
    nexus_usb_acm
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_usb_acm
    PUBLIC Nexus::USBControl
    PRIVATE Nexus::Arch Nexus::CoreTime nexus_build_options nexus_owned_warnings
)
add_library(Nexus::USBACM ALIAS nexus_usb_acm)

add_library(nexus_usb_role STATIC src/usb_role.c)
target_include_directories(
    nexus_usb_role
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_usb_role
    PUBLIC Nexus::CoreTypes
    PRIVATE Nexus::Arch Nexus::CoreTime nexus_build_options nexus_owned_warnings
)
add_library(Nexus::USBRole ALIAS nexus_usb_role)

add_library(nexus_usb_msc STATIC EXCLUDE_FROM_ALL src/usb_msc.c)
target_include_directories(
    nexus_usb_msc
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_usb_msc
    PUBLIC Nexus::IOUSBDevice Nexus::IOBlock
    PRIVATE Nexus::Arch Nexus::CoreTime nexus_build_options nexus_owned_warnings
)
add_library(Nexus::USBMSC ALIAS nexus_usb_msc)
