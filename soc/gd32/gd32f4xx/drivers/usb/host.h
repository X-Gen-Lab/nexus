/**
 * \file host.h
 * \brief GD32F470 USBHS fixed-host control-pipe ownership
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USB_HOST_H
#define NX_GD32_USB_HOST_H
#include "hs_io.h"
#include "nexus/io/usb_host.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t init_timeout_us, drain_timeout_us, ulpi_clock_hz;
    uint16_t rx_fifo_words, nonperiodic_fifo_words, periodic_fifo_words;
    uint8_t core, priority, channel_count;
    const uint8_t* pipe_channels;
} nx_gd32_usb_host_config_t;
typedef struct {
    nx_gd32_usbhs_owner_t io;
    const nx_gd32_usb_host_config_t* config;
    nx_usb_host_pipe_t pipes[2];
    bool open[2];
    nx_usb_host_request_t* request;
    nx_usb_host_state_t state;
    uint32_t saved_power_mode, saved_power_pull, saved_power_type,
        saved_power_speed, saved_power_latch;
    nx_time_us_t drain_until, reset_until, role_until;
    size_t received;
    nx_result_t terminal;
    uint8_t active_pipe;
    bool forced, access_failed, ever_powered;
    bool power_gpio_gate, power_pins, power_on, queue_owned, terminal_set,
        halt_seen, rx_seen, irq;
} nx_gd32_usb_host_t;
extern const nx_usb_host_ops_t nx_gd32_usb_host_ops;
nx_result_t nx_gd32_usb_host_configure(nx_gd32_usb_host_t*,
                                       const nx_gd32_usb_host_config_t*);
void nx_gd32_usb_host_irq(nx_gd32_usb_host_t*);
nx_result_t nx_gd32_usb_host_close(nx_gd32_usb_host_t*);
#ifdef __cplusplus
}
#endif
#endif
