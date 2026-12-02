/**
 * \file probe.c
 * \brief Fixed-host device descriptor probe through the public API
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "probe.h"
#include <string.h>
static nx_usb_host_request_t request;
static uint8_t packet[64];
static uint8_t descriptor[18];
static nx_result_t one(const nx_usb_host_port_t* host, uint8_t pipe,
                       size_t length, bool setup, bool data1, nx_time_us_t end,
                       size_t* count) {
    for (;;) {
        if (nx_time_now_us() >= end)
            return NX_ERROR_TIMEOUT;
        nx_result_t r = nx_usb_host_prepare(&request, packet, sizeof(packet),
                                            length, setup, data1, end);
        if (r != NX_SUCCESS)
            return r;
        r = nx_usb_host_submit(host, pipe, &request);
        if (r == NX_ERROR_BUSY) {
            (void)nx_usb_host_service(host);
            continue;
        }
        if (r != NX_SUCCESS)
            return r;
        while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
            r = nx_usb_host_service(host);
            if ((r != NX_SUCCESS && r != NX_ERROR_BUSY) ||
                nx_time_now_us() >= end) {
                (void)nx_usb_host_cancel(host, pipe, &request);
                return r == NX_SUCCESS || r == NX_ERROR_BUSY ? NX_ERROR_TIMEOUT
                                                             : r;
            }
        }
        nx_result_t wire;
        if (nx_request_result(&request.base, &wire, count) != NX_SUCCESS)
            return NX_ERROR_STATE;
        if (wire != NX_ERROR_NACK)
            return wire;
    }
}
static nx_result_t setup_request(const nx_usb_host_port_t* h, uint8_t address,
                                 uint16_t mps, nx_usb_host_speed_t speed,
                                 const uint8_t bytes[8], size_t length,
                                 nx_time_us_t end) {
    nx_usb_host_pipe_t p = {mps, address, 0, speed, NX_USB_HOST_CONTROL};
    nx_result_t r = nx_usb_host_open(h, 0, &p);
    if (r != NX_SUCCESS)
        return r;
    p.endpoint_address = 0x80;
    r = nx_usb_host_open(h, 1, &p);
    if (r != NX_SUCCESS) {
        (void)nx_usb_host_close(h, 0);
        return r;
    }
    size_t count = 0;
    memcpy(packet, bytes, 8);
    r = one(h, 0, 8, true, false, end, &count);
    if (r == NX_SUCCESS && count != 8U)
        r = NX_ERROR_IO;
    size_t received = 0;
    bool data1 = true;
    while (r == NX_SUCCESS && received < length) {
        size_t bytes_left = length - received,
               want = bytes_left < mps ? bytes_left : mps;
        r = one(h, 1, want, false, data1, end, &count);
        if (r != NX_SUCCESS)
            break;
        if (count > want || count > sizeof(descriptor) - received) {
            r = NX_ERROR_OVERFLOW;
            break;
        }
        memcpy(descriptor + received, packet, count);
        received += count;
        data1 = !data1;
        if (count < want)
            break;
    }
    if (r == NX_SUCCESS) {
        r = one(h, (uint8_t)(length ? 0U : 1U), 0, false, true, end, &count);
        if (r == NX_SUCCESS && (count || received != length))
            r = NX_ERROR_IO;
    }
    nx_result_t in = nx_usb_host_close(h, 1), out = nx_usb_host_close(h, 0);
    return r != NX_SUCCESS ? r : in != NX_SUCCESS ? in : out;
}
static nx_result_t stable(const nx_usb_host_port_t* host, nx_time_us_t end,
                          uint32_t us) {
    nx_time_us_t until;
    if (nx_deadline_finite_after(nx_time_now_us(), us + 1U, &until) !=
            NX_SUCCESS ||
        until >= end)
        return NX_ERROR_TIMEOUT;
    while (nx_time_now_us() < until) {
        nx_usb_host_state_t state;
        nx_result_t r = nx_usb_host_state(host, &state);
        if (r != NX_SUCCESS)
            return r;
        if (!state.connected || state.closing)
            return NX_ERROR_STATE;
    }
    return NX_SUCCESS;
}
nx_result_t gd_host_read_descriptor(const nx_usb_host_port_t* host) {
    nx_usb_host_state_t state = {0};
    nx_result_t r = NX_SUCCESS;
    nx_time_us_t end;
    nx_request_initialize(&request.base);
    if (nx_deadline_finite_after(nx_time_now_us(), 3000000U, &end) !=
        NX_SUCCESS)
        r = NX_ERROR_TIMEOUT;
    while (r == NX_SUCCESS) {
        r = nx_usb_host_state(host, &state);
        if (r != NX_SUCCESS || state.connected)
            break;
        if (nx_time_now_us() >= end)
            r = NX_ERROR_TIMEOUT;
    }
    if (r == NX_SUCCESS)
        r = stable(host, end, 100000U);
    if (r == NX_SUCCESS)
        r = nx_usb_host_reset(host, end);
    while (r == NX_SUCCESS) {
        r = nx_usb_host_state(host, &state);
        if (r != NX_SUCCESS || state.port_enabled)
            break;
        if (!state.connected || nx_time_now_us() >= end)
            r = NX_ERROR_TIMEOUT;
    }
    const uint8_t header[] = {0x80, 6, 0, 1, 0, 0, 8, 0},
                  set_address[] = {0, 5, 1, 0, 0, 0, 0, 0},
                  full[] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    if (r == NX_SUCCESS)
        r = stable(host, end, 10000U);
    uint16_t mps = state.speed == NX_USB_HOST_HIGH_SPEED ? 64U : 8U;
    if (r == NX_SUCCESS)
        r = setup_request(host, 0, mps, state.speed, header, 8, end);
    if (r == NX_SUCCESS) {
        mps = descriptor[7];
        if (descriptor[0] != 18U || descriptor[1] != 1U ||
            (mps != 8U && mps != 16U && mps != 32U && mps != 64U))
            r = NX_ERROR_IO;
    }
    if (r == NX_SUCCESS)
        r = setup_request(host, 0, mps, state.speed, set_address, 0, end);
    if (r == NX_SUCCESS) {
        nx_time_us_t settle;
        r = nx_deadline_finite_after(nx_time_now_us(), 2001U, &settle);
        while (r == NX_SUCCESS && nx_time_now_us() < settle) {
            r = nx_usb_host_service(host);
            if (nx_time_now_us() >= end)
                r = NX_ERROR_TIMEOUT;
        }
    }
    if (r == NX_SUCCESS)
        r = setup_request(host, 1, mps, state.speed, full, 18, end);
    return r;
}
