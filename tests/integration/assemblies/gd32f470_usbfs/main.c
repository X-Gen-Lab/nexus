/**
 * \file main.c
 * \brief EP0-only, bus-powered USB software reference using the public API
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/usb_control.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
static nx_usb_control_t control;
static nx_usb_control_request_t reply;
/* pid.codes 1209:0001 is a shared test identity for non-distributed fixtures.
 */
static const uint8_t device[] = {18,   1, 0, 2, 0, 0, 0, 64, 0x09,
                                 0x12, 1, 0, 0, 1, 0, 0, 0,  1};
static const uint8_t configuration[] = {9, 2, 18, 0, 1, 1,    0, 0x80, 50,
                                        9, 4, 0,  0, 0, 0xff, 0, 0,    0};
static const uint8_t zero[2] = {0};
static const uint8_t configurations[] = {0, 1};
static uint8_t configured, pending_config;
static uint64_t config_epoch;
static nx_result_t respond(const nx_usb_device_profile_t* profile,
                           const nx_usb_setup_t* q) {
    nx_time_us_t end;
    nx_result_t r = nx_deadline_finite_after(nx_time_now_us(), 200000U, &end);
    if (r != NX_SUCCESS)
        return r;
    if (q->request_type == 0x80 && q->request == 6 && !q->index && q->length &&
        (q->value == 0x100U || q->value == 0x200U)) {
        const bool dev = q->value == 0x100U;
        r = nx_usb_control_in_prepare(
            &reply, dev ? device : configuration,
            dev ? sizeof(device) : sizeof(configuration), q->epoch, end);
    } else if (q->request_type == 0 && q->request == 5 && !q->index &&
               !q->length && q->value <= 127U && !configured) {
        r = nx_usb_device_address(profile->port, q->epoch, (uint8_t)q->value);
        if (r == NX_SUCCESS)
            r = nx_usb_control_status_prepare(&reply, q->epoch, end);
    } else if (q->request_type == 0 && q->request == 9 && !q->index &&
               !q->length && q->value <= 1) {
        r = nx_usb_control_status_prepare(&reply, q->epoch, end);
        if (r == NX_SUCCESS) {
            pending_config = (uint8_t)q->value;
            config_epoch = q->epoch;
        }
    } else if (q->request_type == 0x80 && q->request == 8 && !q->value &&
               !q->index && q->length == 1) {
        r = nx_usb_control_in_prepare(&reply, &configurations[configured], 1,
                                      q->epoch, end);
    } else if (q->request_type == 0x80 && !q->request && !q->value &&
               !q->index && q->length == 2) {
        r = nx_usb_control_in_prepare(&reply, zero, 2, q->epoch, end);
    } else if (q->request_type == 0x81 && q->request == 10 && !q->value &&
               !q->index && q->length == 1 && configured) {
        r = nx_usb_control_in_prepare(&reply, zero, 1, q->epoch, end);
    } else if (q->request_type == 1 && q->request == 11 && !q->value &&
               !q->index && !q->length && configured) {
        r = nx_usb_control_status_prepare(&reply, q->epoch, end);
    } else
        return nx_usb_setup_reject(&profile->setup_decision, q->epoch);
    return r == NX_SUCCESS ? nx_usb_control_begin(&control, &reply) : r;
}
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_usb_device_profile_t* profile =
        nx_factory_usb_profile(NX_USB_DEVICE_ID_FS);
    if (nx_factory_usb_activation(NX_USB_DEVICE_ID_FS) == NULL ||
        nx_usb_control_initialize(&control, profile) != NX_SUCCESS)
        return 2;
    nx_request_initialize(&reply.base);
    uint64_t handled = 0;
    for (;;) {
        nx_result_t work = nx_usb_device_service(profile->port);
        if (work != NX_SUCCESS && work != NX_ERROR_BUSY)
            break;
        (void)nx_usb_control_step(&control);
        nx_usb_control_snapshot_t s;
        if (nx_usb_control_snapshot(&control, &s) != NX_SUCCESS ||
            s.phase == NX_USB_CONTROL_NEEDS_DEVICE_STOP ||
            s.phase == NX_USB_CONTROL_CLOSED)
            break;
        if (!s.device.address) {
            configured = 0;
            config_epoch = 0;
        }
        if (config_epoch && !s.outer_active &&
            nx_request_state(&reply.base) == NX_REQUEST_SETTLED) {
            nx_result_t result;
            size_t bytes;
            if (nx_request_result(&reply.base, &result, &bytes) == NX_SUCCESS &&
                result == NX_SUCCESS && reply.setup_epoch == config_epoch &&
                s.device.address)
                configured = pending_config;
            config_epoch = 0;
        }
        if (!s.outer_active && s.phase == NX_USB_CONTROL_WAIT_REPLY &&
            s.device.setup.epoch != handled) {
            handled = s.device.setup.epoch;
            nx_result_t response = respond(profile, &s.device.setup);
            if (response != NX_SUCCESS && response != NX_ERROR_STATE)
                break;
        }
    }
    while (nx_platform_stop() == NX_ERROR_BUSY)
        (void)nx_usb_control_step(&control);
    return 3;
}
