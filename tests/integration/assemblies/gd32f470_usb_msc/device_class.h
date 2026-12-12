/**
 * \file            device_class.h
 * \brief           Software reference EP0 policy for one MSC interface
 * \author          Nexus Team
 */
#ifndef GD32F470_USB_MSC_REFERENCE_H
#define GD32F470_USB_MSC_REFERENCE_H
#include "nexus/components/usb_control.h"
#include "nexus/components/usb_msc.h"
#include "nexus/io/usb_activation.h"

typedef enum {
    GD_MSC_SETUP_IDLE,
    GD_MSC_SELECT,
    GD_MSC_RESET,
    GD_MSC_HALT
} nx_gd_msc_setup_t;
typedef struct {
    nx_usb_control_t control;
    nx_usb_control_request_t reply;
    nx_usb_msc_t bot;
    const nx_usb_device_profile_t* profile;
    const nx_usb_activation_port_t* activation;
    uint8_t serial[50], value[2];
    uint64_t handled, epoch;
    nx_time_us_t deadline;
    nx_gd_msc_setup_t transition;
    bool configured, desired, submitted, deactivated, in, halt;
    bool link_reset_pending;
} nx_gd_msc_reference_t;

#ifdef __cplusplus
extern "C" {
#endif
nx_result_t nx_gd_msc_init(nx_gd_msc_reference_t* device,
                           const nx_usb_device_profile_t* profile,
                           const nx_usb_activation_port_t* activation,
                           const nx_block_port_t* media, uint8_t sector[512],
                           const uint8_t identity[12]);
nx_result_t nx_gd_msc_step(nx_gd_msc_reference_t* device);
nx_result_t nx_gd_msc_stop(nx_gd_msc_reference_t* device);
#ifdef __cplusplus
}
#endif
#endif
