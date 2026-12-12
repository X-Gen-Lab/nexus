/**
 * \file            msc.c
 * \brief           GD32F470 hardware MAC management counters, RM Rev3.5 §27.4
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/ethernet/msc.h"
#include "gd32f4xx_enet.h"
#include "gd32f4xx_rcu.h"
#include "system/pll240.h"

#define GATES (RCU_AHB1EN_ENETEN | RCU_AHB1EN_ENETTXEN | RCU_AHB1EN_ENETRXEN)
#define MODE                                                                   \
    (ENET_MSC_CTL_CTSR | ENET_MSC_CTL_RTOR | ENET_MSC_CTL_MCFZ |               \
     ENET_MSC_CTL_PMC | ENET_MSC_CTL_AFHPM)
#ifndef NX_ETH_MSC_READ
#define NX_ETH_MSC_READ(reg) (reg)
#endif
#ifndef NX_ETH_MSC_POLL
#define NX_ETH_MSC_POLL() ((void)0)
#endif

static bool active(const nx_eth_mac_t* mac) {
    return mac && mac->registers == ENET_BASE && mac->retained &&
           mac->snapshot.started && !mac->snapshot.closing &&
           (RCU_AHB1EN & GATES) == GATES &&
           !(RCU_AHB1RST & RCU_AHB1RST_ENETRST) && nx_gd32_pll240_ready();
}

nx_result_t nx_gd32_eth_msc_begin(nx_eth_mac_t* mac, nx_time_us_t deadline) {
    if (!active(mac))
        return NX_ERROR_STATE;
    mac->counters_ready = false;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    /* Hold the MAC offline until a reset establishes this session's origin.
     * Saturation replaces rollover. Counter reads keep their values. */
    ENET_MSC_CTL =
        (ENET_MSC_CTL & ~(uint32_t)MODE) | ENET_MSC_CTL_CTSR | ENET_MSC_CTL_CTR;
    nx_arch_dsb();
    while (ENET_MSC_CTL & ENET_MSC_CTL_CTR) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_ETH_MSC_POLL();
    }
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    mac->counters_ready = (ENET_MSC_CTL & MODE) == ENET_MSC_CTL_CTSR;
    return mac->counters_ready ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_gd32_eth_msc_read(void* context, nx_eth_counters_t* output) {
    if (!nx_arch_is_privileged() || nx_arch_in_isr() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    nx_eth_mac_t* mac = context;
    const uint32_t rx_mask = ENET_MSC_RINTMSK_RGUFIM | ENET_MSC_RINTMSK_RFCEIM |
                             ENET_MSC_RINTMSK_RFAEIM;
    const uint32_t tx_mask = ENET_MSC_TINTMSK_TGFIM | ENET_MSC_TINTMSK_TGFSCIM |
                             ENET_MSC_TINTMSK_TGFMSCIM;
    if (!active(mac) || !mac->counters_ready ||
        (ENET_MSC_RINTMSK & rx_mask) != rx_mask ||
        (ENET_MSC_TINTMSK & tx_mask) != tx_mask ||
        (ENET_MSC_CTL & (MODE | ENET_MSC_CTL_CTR)) != ENET_MSC_CTL_CTSR)
        return NX_ERROR_STATE;
    if (!nx_eth_mac_counter_output(mac, output, sizeof(*output)))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_eth_counters_t counts;
    counts.tx_single_collision_good = NX_ETH_MSC_READ(ENET_MSC_SCCNT);
    counts.tx_multiple_collision_good = NX_ETH_MSC_READ(ENET_MSC_MSCCNT);
    counts.tx_good = NX_ETH_MSC_READ(ENET_MSC_TGFCNT);
    counts.rx_crc_error = NX_ETH_MSC_READ(ENET_MSC_RFCECNT);
    counts.rx_alignment_error = NX_ETH_MSC_READ(ENET_MSC_RFAECNT);
    counts.rx_unicast_good = NX_ETH_MSC_READ(ENET_MSC_RGUFCNT);
    *output = counts;
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
