/**
 * \file device.h
 * \brief GD32F470 USBFS B-device pin, PHY and clock receipts
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USBFS_DEVICE_H
#define NX_GD32_USBFS_DEVICE_H
#include "usb_device_controller.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t pin_mode, pin_type, pin_pull, pin_speed, pin_af;
    uint32_t clock_timeout_us;
    uint8_t previous_priority;
    bool gate, gpio_gate, pins, phy, retained, priority_owned;
} nx_gd32_usbfs_owner_t;
typedef struct {
    nx_usb_endpoint_t* endpoints;
    const nx_usb_endpoint_config_t* plan;
    nx_usb_event_t* events;
    size_t endpoint_count;
    size_t capacity;
    nx_irq_policy_t irq_policy;
    uint32_t poll_limit;
    uint32_t drain_timeout_us;
    uint32_t clock_timeout_us;
    uint16_t rx_fifo_words;
    uint8_t priority;
} nx_gd32_usbfs_config_t;

nx_result_t nx_gd32_usbfs_configure(nx_usb_controller_t*,
                                    const nx_gd32_usbfs_config_t*,
                                    nx_gd32_usbfs_owner_t*);
nx_result_t nx_gd32_usbfs_close(nx_usb_controller_t*, nx_gd32_usbfs_owner_t*);
#ifdef __cplusplus
}
#endif
#endif
