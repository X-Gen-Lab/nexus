/**
 * \file            timestamp.c
 * \brief           Observe RX/TX hardware timestamps on one local RMII
 * request/reply. \author          Nexus Team \version         1.0.0 \date
 * 2026-12-01 \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/ethernet_frames.h"
#include <string.h>

/* The submitted request, fragment record and bytes survive a timed-out stop. */
static _Alignas(4) uint8_t reply[60];
static const nx_eth_fragment_t fragment = {reply, sizeof(reply)};
static nx_eth_frames_tx_request_t request;

nx_result_t nx_gd32_fixture_timestamps(const nx_eth_frames_port_t* mac,
                                       nx_time_us_t deadline);

nx_result_t nx_gd32_fixture_timestamps(const nx_eth_frames_port_t* mac,
                                       nx_time_us_t deadline) {
    static const uint8_t station[6] = {2U, 12U, 52U, 0U, 0U, 2U};
    nx_io_timestamp_t sample;
    nx_result_t result = nx_eth_frames_port_clock(mac, &sample);
    if (result != NX_SUCCESS)
        return result;
    while (!nx_deadline_expired(deadline, nx_time_now_us())) {
        nx_eth_frames_rx_loan_t loan;
        nx_eth_fragment_t views[2];
        result = nx_eth_frames_port_acquire(mac, &loan, views, 2U);
        if (result == NX_ERROR_EMPTY)
            continue;
        if (result != NX_SUCCESS)
            return result;
        const uint8_t* bytes = views[0].data;
        const size_t type = loan.vlan.present ? 16U : 12U;
        const bool selected =
            views[0].length > type + 2U && !memcmp(bytes, station, 6U) &&
            !(bytes[6] & 1U) && memcmp(bytes + 6U, station, 6U) &&
            bytes[type] == 0x88U && bytes[type + 1U] == 0xb5U &&
            bytes[type + 2U] == 1U;
        const nx_io_timestamp_t arrival = loan.stamp;
        if (selected) {
            memcpy(reply, bytes + 6U, 6U);
            memcpy(reply + 6U, station, 6U);
            memcpy(reply + 12U, bytes + 12U, type - 12U + 2U);
            reply[type + 2U] = 2U;
        }
        result = nx_eth_frames_port_release(mac, &loan);
        if (result != NX_SUCCESS)
            return result;
        if (!selected)
            continue;
        if (arrival.source != NX_IO_TIMESTAMP_HARDWARE_EVENT ||
            arrival.domain != sample.domain || arrival.epoch != sample.epoch)
            return NX_ERROR_IO;
        nx_request_initialize(&request.base);
        result =
            nx_eth_frames_tx_prepare(&request, &fragment, 1U, true, deadline);
        if (result == NX_SUCCESS)
            result = nx_eth_frames_port_submit(mac, &request);
        while (result == NX_SUCCESS &&
               nx_request_state(&request.base) != NX_REQUEST_SETTLED &&
               !nx_deadline_expired(deadline, nx_time_now_us()))
            result = nx_eth_frames_port_service(mac);
        if (result != NX_SUCCESS)
            return result;
        if (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
            (void)nx_eth_frames_port_cancel(mac, &request);
            return NX_ERROR_TIMEOUT;
        }
        if (request.base.result != NX_SUCCESS)
            return request.base.result;
        return request.stamp.source == NX_IO_TIMESTAMP_HARDWARE_EVENT &&
                       request.stamp.domain == arrival.domain &&
                       request.stamp.epoch == arrival.epoch &&
                       request.stamp.ticks >= arrival.ticks
                   ? NX_SUCCESS
                   : NX_ERROR_IO;
    }
    return NX_ERROR_TIMEOUT;
}
