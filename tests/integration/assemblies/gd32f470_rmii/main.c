/**
 * \file            main.c
 * \brief           F470 raw RMII session using a separately powered DP83848C
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/dp83848/dp83848.h"
#ifdef FIXTURE_ETH_MAGIC
#include "nexus/soc/gd32f470_eth_wake.h"
#endif
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#include <string.h>

#ifdef FIXTURE_ETH_PTP
typedef nx_eth_frames_port_t lan_port_t;
nx_result_t nx_gd32_fixture_timestamps(const lan_port_t* mac,
                                       nx_time_us_t deadline);
#else
typedef nx_eth_port_t lan_port_t;
#ifndef FIXTURE_ETH_MAGIC

/* The payload and request remain valid even if a closing DMA engine needs
 * another platform-stop call. The peer uses experimental EtherType 0x88B5. */
static _Alignas(4) uint8_t reply[60];
static nx_eth_tx_request_t request;

static nx_result_t exchange(const nx_eth_port_t* mac, nx_time_us_t deadline) {
    static const uint8_t station[6] = {2U, 12U, 52U, 0U, 0U, 2U};
    while (!nx_deadline_expired(deadline, nx_time_now_us())) {
        nx_eth_rx_frame_t frame;
        nx_result_t result = nx_eth_port_acquire(mac, &frame);
        if (result == NX_ERROR_EMPTY)
            continue;
        if (result != NX_SUCCESS)
            return result;
        bool selected =
            frame.length >= 15U && !memcmp(frame.data, station, 6U) &&
            !(frame.data[6] & 1U) && memcmp(frame.data + 6U, station, 6U) &&
            frame.data[12] == 0x88U && frame.data[13] == 0xb5U &&
            frame.data[14] == 1U;
        if (selected) {
            memcpy(reply, frame.data + 6U, 6U);
            memcpy(reply + 6U, station, 6U);
            reply[12] = 0x88U;
            reply[13] = 0xb5U;
            reply[14] = 2U;
        }
        result = nx_eth_port_release(mac, &frame);
        if (result != NX_SUCCESS)
            return result;
        if (!selected)
            continue;
        nx_request_initialize(&request.base);
        result = nx_eth_tx_prepare(&request, reply, sizeof(reply), deadline);
        if (result == NX_SUCCESS)
            result = nx_eth_port_submit(mac, &request);
        while (result == NX_SUCCESS &&
               nx_request_state(&request.base) != NX_REQUEST_SETTLED &&
               !nx_deadline_expired(deadline, nx_time_now_us()))
            result = nx_eth_port_service(mac);
        if (result != NX_SUCCESS)
            return result;
        if (nx_request_state(&request.base) == NX_REQUEST_SETTLED)
            return request.base.result;
        (void)nx_eth_port_cancel(mac, &request);
        return NX_ERROR_TIMEOUT;
    }
    return NX_ERROR_TIMEOUT;
}

#endif
#endif

int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
#ifdef FIXTURE_ETH_PTP
    const lan_port_t* mac = nx_factory_eth_frames_ref(NX_ETH_FRAMES_REF_LAN);
#else
    const lan_port_t* mac = nx_factory_eth_ref(NX_ETH_REF_LAN);
#endif
    nx_dp83848_t phy = {.mdio = nx_factory_mdio_ref(NX_MDIO_REF_LAN),
                        .expected_id = NX_DP83848_TI_ID,
                        .address = 1U};
    const nx_time_us_t negotiation =
        nx_deadline_after(nx_time_now_us(), 3000000U);
    nx_result_t result = nx_dp83848_probe(&phy, negotiation);
    const nx_dp83848_mode_t policy = {.advertisement = NX_DP83848_10_FULL |
                                                       NX_DP83848_100_FULL,
                                      .autonegotiation = true};
    if (result == NX_SUCCESS)
        result = nx_dp83848_configure(&phy, &policy, negotiation);
    nx_eth_link_t link = {0};
    while (result == NX_SUCCESS && !link.up &&
           !nx_deadline_expired(negotiation, nx_time_now_us()))
        result = nx_dp83848_link(&phy, &link, negotiation);
#ifdef FIXTURE_ETH_PTP
    if (result == NX_SUCCESS)
        result = link.up ? nx_eth_frames_port_apply_link(mac, &link)
                         : NX_ERROR_TIMEOUT;
    if (result == NX_SUCCESS)
        result = nx_gd32_fixture_timestamps(
            mac, nx_deadline_after(nx_time_now_us(), 2000000U));
#else
    if (result == NX_SUCCESS)
        result =
            link.up ? nx_eth_port_apply_link(mac, &link) : NX_ERROR_TIMEOUT;
#ifdef FIXTURE_ETH_MAGIC
    if (result == NX_SUCCESS)
        result = nx_gd32_eth_magic_arm(
            mac, nx_deadline_after(nx_time_now_us(), 5000U));
    if (result == NX_SUCCESS)
        result = nx_gd32_eth_magic_wait(
            mac, nx_deadline_after(nx_time_now_us(), 5000000U));
#else
    if (result == NX_SUCCESS)
        result = exchange(mac, nx_deadline_after(nx_time_now_us(), 2000000U));
    nx_eth_state_t state;
    if (result == NX_SUCCESS)
        result = nx_eth_port_state(mac, &state);
#endif
#endif
#ifdef FIXTURE_ETH_COUNTERS
    nx_eth_counters_t counts;
    if (result == NX_SUCCESS)
        result = nx_eth_counters_read(
            nx_factory_eth_counters_ref(NX_ETH_REF_LAN), &counts);
#endif
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 5000U);
    nx_result_t stop;
    do {
        stop = nx_platform_stop();
    } while (stop == NX_ERROR_BUSY &&
             !nx_deadline_expired(deadline, nx_time_now_us()));
    return result == NX_SUCCESS && stop == NX_SUCCESS ? 0 : 2;
}
