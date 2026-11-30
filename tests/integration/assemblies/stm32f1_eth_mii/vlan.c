/**
 * \file            vlan.c
 * \brief           F107 MB784 software consumer of VLAN frames and MDIO.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;

    const nx_eth_frames_port_t* const lan =
        nx_factory_eth_frames_ref(NX_ETH_FRAMES_REF_MAC);
    const nx_mdio_port_t* const phy = nx_factory_mdio_ref(NX_MDIO_REF_MAC);
    nx_eth_frames_state_t state;
    nx_eth_frames_rx_loan_t loan;
    nx_eth_fragment_t view;
    uint16_t phy_id = 0U;
    const bool valid =
        nx_eth_frames_port_state(lan, &state) == NX_SUCCESS &&
        state.mac.started &&
        nx_eth_frames_port_acquire(lan, &loan, &view, 1U) == NX_ERROR_EMPTY &&
        nx_mdio_read(phy, 1U, 2U, &phy_id,
                     nx_deadline_after(nx_time_now_us(), 1000U)) ==
            NX_SUCCESS &&
        phy_id != 0U && phy_id != UINT16_MAX;

    nx_result_t stopped = NX_ERROR_BUSY;
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 5000U);
    do {
        stopped = nx_platform_stop();
    } while (stopped == NX_ERROR_BUSY &&
             !nx_deadline_expired(deadline, nx_time_now_us()));
    return valid && stopped == NX_SUCCESS ? 0 : 2;
}
