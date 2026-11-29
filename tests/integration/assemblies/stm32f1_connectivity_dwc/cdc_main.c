/**
 * \file            cdc_main.c
 * \brief           Explicit F107 CDC ACM fixture with bounded teardown.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "cdc_acm.h"
#include "nexus/arch/arch.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static _Noreturn void retain_on_unfinished_stop(void) {
    for (;;)
        nx_arch_dsb();
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.cleanup != NX_SUCCESS)
        retain_on_unfinished_stop();
    if (started.primary != NX_SUCCESS)
        return (int)started.primary;
    nx_result_t result =
        nx_test_f107_cdc_start(nx_factory_usb_profile(NX_USB_DEVICE_ID_FS),
                               nx_factory_usb_activation(NX_USB_DEVICE_ID_FS));
    while (result == NX_SUCCESS)
        result = nx_test_f107_cdc_step();
    for (size_t attempt = 0U; attempt < 10000U; ++attempt) {
        const nx_result_t stopped = nx_test_f107_cdc_stop();
        if (stopped == NX_SUCCESS) {
            if (nx_platform_stop() != NX_SUCCESS)
                retain_on_unfinished_stop();
            return (int)result;
        }
        if (stopped != NX_ERROR_BUSY)
            break;
    }
    retain_on_unfinished_stop();
}
