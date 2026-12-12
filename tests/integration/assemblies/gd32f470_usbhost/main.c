/**
 * \file main.c
 * \brief Fixed-host device descriptor probe through the public API
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "nexus/io/usb_host.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
#include "probe.h"
int main(void) {
    nx_platform_start_result_t s = nx_platform_start();
    if (s.primary != NX_SUCCESS || s.cleanup != NX_SUCCESS)
        return 1;
    const nx_usb_host_port_t* host = nx_factory_usb_host(NX_USB_HOST_ID_LINK);
    nx_result_t r = gd_host_read_descriptor(host);
    nx_result_t retired;
    do {
        retired = nx_usb_host_stop(host);
    } while (retired == NX_ERROR_BUSY);
    if (retired != NX_SUCCESS || nx_platform_stop() != NX_SUCCESS) {
        for (;;)
            nx_arch_dsb();
    }
    return (int)r;
}
