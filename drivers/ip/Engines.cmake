# Consumers compile the selected engine with their own access model and ABI.
# Startup bindings use private declarations only, never a second implementation.
include_guard(GLOBAL)

foreach(ip IN ITEMS bxcan dwmac dwc_otg_device timer)
    add_library(nexus_ip_${ip}_headers INTERFACE)
    target_include_directories(
        nexus_ip_${ip}_headers
        INTERFACE "${CMAKE_CURRENT_LIST_DIR}/${ip}"
    )
endforeach()

# Shared checks stay in I/O. They are implementation details of these IPs.
foreach(ip IN ITEMS bxcan dwmac)
    target_include_directories(
        nexus_ip_${ip}_headers
        INTERFACE "${NEXUS_SOURCE_DIR}/io/private"
    )
endforeach()

function(_nexus_ip_engine name ip source)
    add_library(nexus_ip_${name} INTERFACE)
    target_sources(
        nexus_ip_${name}
        INTERFACE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${ip}/${source}"
    )
    target_link_libraries(nexus_ip_${name} INTERFACE nexus_ip_${ip}_headers)
endfunction()

_nexus_ip_engine(bxcan bxcan can_controller.c)
_nexus_ip_engine(dwmac dwmac eth_mac.c)
_nexus_ip_engine(dwmac_frames dwmac eth_frames_mac.c)
_nexus_ip_engine(dwc_otg_device dwc_otg_device usb_device_controller.c)
target_link_libraries(
    nexus_ip_dwc_otg_device
    INTERFACE Nexus::IODMA Nexus::IOWake
)
