include("${CMAKE_CURRENT_LIST_DIR}/../STUSB.cmake")

function(nexus_add_st_usb_host)
    _nexus_add_st_usb(Host "${CMAKE_CURRENT_FUNCTION_LIST_DIR}"
        usbh_core.c usbh_ctlreq.c usbh_ioreq.c usbh_pipes.c
    )
endfunction()
