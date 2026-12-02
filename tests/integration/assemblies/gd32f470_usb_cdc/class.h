/**
 * \file class.h
 * \brief Static CDC ACM software consumer for the public USB device contract
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_CDC_FIXTURE_H
#define NX_GD_CDC_FIXTURE_H
#include "nexus/components/usb_acm.h"
#include "nexus/io/usb_activation.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_usb_device_profile_t* profile;
    const nx_usb_activation_port_t* activation;
    const nx_usb_endpoint_port_t* data_in;
    const nx_usb_endpoint_port_t* data_out;
    const nx_usb_endpoint_port_t* notification;
    nx_usb_control_t standard;
    nx_usb_acm_t acm;
    nx_usb_control_request_t reply;
    nx_usb_request_t rx, tx, notify;
    uint8_t data[512], descriptor[4][67];
    uint16_t packet_bytes;
    bool dual_speed, self_powered;
    size_t echo_bytes;
    uint64_t handled, transition;
    uint8_t configured, desired;
    bool class_active, moving, status_submitted, echo_ready, announced;
} nx_gd_cdc_t;
nx_result_t nx_gd_cdc_init_dual(nx_gd_cdc_t*, const nx_usb_device_profile_t*,
                                const nx_usb_device_profile_t*,
                                const nx_usb_activation_port_t*);
nx_result_t nx_gd_cdc_init(nx_gd_cdc_t*, const nx_usb_device_profile_t*,
                           const nx_usb_activation_port_t*);
nx_result_t nx_gd_cdc_step(nx_gd_cdc_t*);
nx_result_t nx_gd_cdc_stop(nx_gd_cdc_t*);
#ifdef __cplusplus
}
#endif
#endif
