/**
 * \file main.c
 * \brief Public GD32 USB CDC ACM echo reference
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "class.h"
#include "nexus/arch/arch.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
static nx_gd_cdc_t cdc;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_usb_device_profile_t* profile =
        nx_factory_usb_profile(NX_USB_DEVICE_ID_FS);
    const nx_usb_device_profile_t* fallback =
        profile && profile->speed == NX_USB_PROFILE_HIGH_SPEED
            ? nx_factory_usb_profile_for_speed(NX_USB_DEVICE_ID_FS,
                                               NX_USB_PROFILE_FULL_SPEED)
            : NULL;
    nx_result_t r =
        nx_gd_cdc_init_dual(&cdc, profile, fallback,
                            nx_factory_usb_activation(NX_USB_DEVICE_ID_FS));
    if (r == NX_SUCCESS) {
        while ((r = nx_gd_cdc_step(&cdc)) == NX_SUCCESS) {
        }
        nx_result_t closed;
        do {
            closed = nx_gd_cdc_stop(&cdc);
        } while (closed == NX_ERROR_BUSY);
        if (closed != NX_SUCCESS) {
            for (;;) {
                nx_arch_dsb();
            }
        }
    }
    if (nx_platform_stop() != NX_SUCCESS) {
        for (;;) {
            nx_arch_dsb();
        }
    }
    return (int)r;
}
