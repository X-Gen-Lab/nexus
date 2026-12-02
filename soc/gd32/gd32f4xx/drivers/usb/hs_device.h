/**
 * \file hs_device.h
 * \brief GD32F470 USBHS GPIO, clock and PHY ownership
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USBHS_DEVICE_H
#define NX_GD32_USBHS_DEVICE_H
#include "device.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t mode, type, pull, speed, af[2];
    bool claimed, gate;
} nx_gd32_usbhs_gpio_t;
typedef struct {
    nx_gd32_usbhs_gpio_t gpio[3];
    uint32_t timeout;
    uint8_t old_priority, core;
    bool gate, ulpi_gate, priority, phy, retained, session;
} nx_gd32_usbhs_owner_t;
typedef struct {
    nx_gd32_usbfs_config_t packets;
    uint8_t core;
    uint32_t ulpi_clock_hz;
    bool vbus_sensing;
} nx_gd32_usbhs_config_t;
nx_result_t nx_gd32_usbhs_configure(nx_usb_controller_t*,
                                    const nx_gd32_usbhs_config_t*,
                                    nx_gd32_usbhs_owner_t*);
nx_result_t nx_gd32_usbhs_close(nx_usb_controller_t*, nx_gd32_usbhs_owner_t*);
#ifdef __cplusplus
}
#endif
#endif
