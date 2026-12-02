/**
 * \file            main.c
 * \brief           USBFS mass-storage software reference over fixed RAM blocks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "device_class.h"
#include "nexus/arch/arch.h"
#include "nexus/io/chip.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
#include <string.h>

static nx_gd_msc_reference_t reference;
static _Alignas(4) uint8_t sector[512];
static const nx_block_geometry_t geometry = {4U, 512U, 4U, false};
static uint8_t disk[4][512] = {
    {1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}, {13, 14, 15, 16}};
static const nx_block_geometry_t* query(const void* context) {
    return context ? &geometry : NULL;
}
static nx_block_state_t state(const void* context) {
    return context ? NX_BLOCK_READY : NX_BLOCK_UNAVAILABLE;
}
static nx_block_io_result_t read(void* context, uint64_t first, void* data,
                                 size_t bytes, uint32_t count,
                                 nx_time_us_t deadline) {
    uint8_t(*rows)[512] = context;
    if (!rows || !data || first >= 4U || count != 1U || bytes < 512U)
        return (nx_block_io_result_t){NX_ERROR_INVALID, 0U};
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return (nx_block_io_result_t){NX_ERROR_TIMEOUT, 0U};
    memcpy(data, rows[first], 512U);
    return (nx_block_io_result_t){NX_SUCCESS, 1U};
}
static const nx_block_ops_t ops = {
    .geometry = query, .state = state, .read = read};
static const nx_block_port_t port = {&ops, disk};

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    uint8_t uid[12];
    size_t bytes = 0U;
    nx_result_t r = nx_chip_uid_read(uid, sizeof(uid), &bytes);
    if (r == NX_SUCCESS && bytes == sizeof(uid)) {
        r = nx_gd_msc_init(
            &reference, nx_factory_usb_profile(NX_USB_DEVICE_ID_FS),
            nx_factory_usb_activation(NX_USB_DEVICE_ID_FS), &port, sector, uid);
        if (r == NX_SUCCESS) {
            do {
                r = nx_gd_msc_step(&reference);
            } while (r == NX_SUCCESS);
            nx_result_t stopped;
            do {
                stopped = nx_gd_msc_stop(&reference);
            } while (stopped == NX_ERROR_BUSY);
            if (stopped != NX_SUCCESS) {
                for (;;) {
                    nx_arch_dsb();
                }
            }
        }
    } else if (r == NX_SUCCESS)
        r = NX_ERROR_IO;
    if (nx_platform_stop() != NX_SUCCESS) {
        for (;;) {
            nx_arch_dsb();
        }
    }
    return (int)r;
}
