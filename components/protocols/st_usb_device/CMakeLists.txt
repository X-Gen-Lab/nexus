include("${CMAKE_CURRENT_LIST_DIR}/../STUSB.cmake")

function(nexus_add_st_usb_device)
    _nexus_add_st_usb(Device "${CMAKE_CURRENT_FUNCTION_LIST_DIR}"
        usbd_core.c usbd_ctlreq.c usbd_ioreq.c
    )
endfunction()
