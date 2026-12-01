# The resolver verifies the selected upstream source import before this target.
set(gd_target nexus_soc_gd32f4xx)
set(gd_engine "${CMAKE_CURRENT_LIST_DIR}")
set(gd_supplier "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx")
set(gd_sdk "${gd_supplier}/Firmware")
if(NOT NEXUS_VENDOR_DEVICE_DEFINE OR NOT NEXUS_VENDOR_DEVICE_STARTUP)
    message(
        FATAL_ERROR
        "Missing GD32 device catalogue compiler and startup selection"
    )
endif()
set(gd_define "${NEXUS_VENDOR_DEVICE_DEFINE}")
set(gd_startup "${gd_supplier}/${NEXUS_VENDOR_DEVICE_STARTUP}")
set(gd_identity "${NEXUS_SOURCE_DIR}/soc/gd32/common/identity/chip.c")
include("${gd_engine}/provider.cmake")
