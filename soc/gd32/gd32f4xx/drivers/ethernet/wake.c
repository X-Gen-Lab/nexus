/** \file wake.c
 *  \brief GD32F470 MAC Magic Packet wake with an EXTI19 event.
 *  \author Nexus Team
 *  \version 1.0.0
 *  \date 2026-12-01
 *  \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/ethernet/wake.h"
#include "gd32f4xx_enet.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_rcu.h"
#include "nexus/soc/gd32f470_eth_wake.h"
#include "system/pll240.h"

#define LINE  (UINT32_C(1) << 19U)
#define GATES (RCU_AHB1EN_ENETEN | RCU_AHB1EN_ENETTXEN | RCU_AHB1EN_ENETRXEN)
#define CONTROLS                                                               \
    (ENET_MAC_WUM_MPEN | ENET_MAC_WUM_PWD | ENET_MAC_WUM_WFEN |                \
     ENET_MAC_WUM_GU | ENET_MAC_WUM_WUFFRPR)
#define RECEIVE_ACTIVITY                                                       \
    (ENET_MAC_DBG_MRNI | ENET_MAC_DBG_RXAFS | ENET_MAC_DBG_RXFW |              \
     ENET_MAC_DBG_RXFRS | ENET_MAC_DBG_RXFS)
#define FLAGS (ENET_MAC_WUM_MPKR | ENET_MAC_WUM_WUFR)
#ifndef NX_WUM_READ
#define NX_WUM_READ()       ENET_MAC_WUM
#define NX_WUM_WRITE(value) (ENET_MAC_WUM = (value))
#define NX_WUM_CLEAR_LINE() (EXTI_PD = LINE)
#define NX_WUM_STEP()       ((void)0)
#endif

/* One physical ENET, registered only after normal MAC initialization. */
static struct {
    nx_eth_mac_t* mac;
    enum { IDLE, DRAINING, CONFIGURING, ARMED, ACKNOWLEDGING } phase;
    bool event_owned;
    bool detector_owned;
    bool reset_pending;
    bool receive_owned;
    bool seen;
} session;

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool live(void) {
    return (RCU_AHB1EN & GATES) == GATES &&
           !(RCU_AHB1RST & RCU_AHB1RST_ENETRST) && nx_gd32_pll240_ready();
}
static nx_result_t admit(const nx_eth_port_t* port, nx_time_us_t deadline) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!port || port->ops != &nx_eth_mac_ops || !port->context ||
        port->context != session.mac || deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    return live() ? NX_SUCCESS : NX_ERROR_STATE;
}
static bool line_free(void) {
    return !((EXTI_INTEN | EXTI_EVEN | EXTI_RTEN | EXTI_FTEN | EXTI_PD) &
             LINE) &&
           !NVIC_GetEnableIRQ(ENET_WKUP_IRQn) &&
           !NVIC_GetPendingIRQ(ENET_WKUP_IRQn) &&
           !NVIC_GetActive(ENET_WKUP_IRQn);
}
static bool line_bit(volatile uint32_t* reg, bool on) {
    const uint32_t value = on ? LINE : 0U;
    *reg = (*reg & ~LINE) | value;
    nx_arch_dsb();
    return (*reg & LINE) == value;
}
static bool receiver(bool on) {
    const uint32_t wanted = on ? ENET_MAC_CFG_REN : 0U;
    ENET_MAC_CFG = (ENET_MAC_CFG & ~(uint32_t)ENET_MAC_CFG_REN) | wanted;
    nx_arch_dsb();
    /* Same 2 us control-write guard as the raw MAC, at 240 MHz HCLK. */
    for (unsigned i = 0; i < 480U; ++i)
        (void)ENET_MAC_CFG;
    return (ENET_MAC_CFG & (ENET_MAC_CFG_TEN | ENET_MAC_CFG_REN)) == wanted;
}
static uint32_t observe(void) {
    const uint32_t state = NX_WUM_READ();
    session.seen |= (state & ENET_MAC_WUM_MPKR) != 0U;
    return state;
}
static nx_result_t retire_detector(nx_time_us_t deadline) {
    /* WUM.PWD is read/set. Only a real wake or a completed core reset can
     * clear it. Never reset live tables, borrowed buffers, another PTP
     * clock or a newly active DMA engine. */
    if (!session.reset_pending &&
        ((observe() & ENET_MAC_WUM_PWD) || (ENET_MAC_DBG & RECEIVE_ACTIVITY))) {
        if (session.mac->retained || (RCU_AHB1EN & RCU_AHB1EN_ENETPTPEN) ||
            (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR) || ENET_DMA_RDTADDR ||
            ENET_DMA_TDTADDR ||
            (ENET_DMA_CTL &
             (ENET_DMA_CTL_STE | ENET_DMA_CTL_SRE | ENET_DMA_CTL_FTF)) ||
            (ENET_DMA_STAT & (ENET_DMA_STAT_TP | ENET_DMA_STAT_RP)) ||
            (ENET_MAC_CFG & (ENET_MAC_CFG_TEN | ENET_MAC_CFG_REN)))
            return NX_ERROR_BUSY;
        session.reset_pending = true;
        ENET_DMA_BCTL |= ENET_DMA_BCTL_SWR;
        nx_arch_dsb();
    }
    if (session.reset_pending) {
        while (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR) {
            if (nx_deadline_expired(deadline, nx_time_now_us()))
                return NX_ERROR_TIMEOUT;
            NX_WUM_STEP();
        }
        session.reset_pending = false;
    }
    NX_WUM_WRITE(0U);
    nx_arch_dsb();
    while (observe() & (CONTROLS | FLAGS)) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_WUM_STEP();
    }
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}
static nx_result_t withdraw(nx_time_us_t deadline) {
    if (session.phase == IDLE)
        return NX_SUCCESS;
    if (!live())
        return NX_ERROR_STATE;
    if (!session.reset_pending && (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR))
        return NX_ERROR_BUSY;
    if (session.receive_owned) {
        if (!receiver(false))
            return NX_ERROR_IO;
        session.receive_owned = false;
    }
    if (session.detector_owned) {
        nx_result_t result = retire_detector(deadline);
        if (result != NX_SUCCESS)
            return result;
        session.detector_owned = false;
    }
    if (session.event_owned) {
        const nx_arch_irq_state_t guard = nx_arch_irq_save();
        bool ok = line_bit(&EXTI_EVEN, false) && line_bit(&EXTI_RTEN, false);
        if (ok && (EXTI_PD & LINE)) {
            NX_WUM_CLEAR_LINE();
            nx_arch_dsb();
            ok = (EXTI_PD & LINE) == 0U;
        }
        nx_arch_irq_restore(guard);
        if (!ok)
            return NX_ERROR_IO;
        session.event_owned = false;
    }
    session.phase = IDLE;
    return NX_SUCCESS;
}
void nx_gd32_eth_magic_bind(nx_eth_mac_t* mac) {
    session.mac = mac;
}
nx_result_t nx_gd32_eth_magic_unbind(nx_eth_mac_t* mac, nx_time_us_t deadline) {
    if (session.mac != mac)
        return NX_SUCCESS;
    const nx_result_t result = withdraw(deadline);
    if (result == NX_SUCCESS)
        session.mac = NULL;
    return result;
}
nx_result_t nx_gd32_eth_magic_arm(const nx_eth_port_t* port,
                                  nx_time_us_t deadline) {
    nx_result_t result = admit(port, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (session.phase != IDLE)
        return NX_ERROR_BUSY;
    nx_eth_mac_t* mac = session.mac;
    if (!mac->retained || !mac->snapshot.started || mac->snapshot.closing ||
        !mac->snapshot.link.up || mac->snapshot.fatal_bus_error)
        return NX_ERROR_STATE;
    if ((RCU_AHB1EN & RCU_AHB1EN_ENETPTPEN) ||
        (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR) || mac->snapshot.held_rx ||
        mac->snapshot.pending_tx || mac->wake_publishers || !line_free() ||
        !(ENET_MAC_INTMSK & ENET_MAC_INTMSK_WUMIM) ||
        (ENET_MAC_INTF & ENET_MAC_INTF_WUM))
        return NX_ERROR_BUSY;
    if (NX_WUM_READ() & (CONTROLS | FLAGS))
        return NX_ERROR_BUSY;
    session.phase = DRAINING;
    session.seen = false;
    do {
        result = nx_eth_mac_ops.stop(mac);
        if (result != NX_ERROR_BUSY)
            break;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_WUM_STEP();
    } while (true);
    if (result != NX_SUCCESS)
        return result;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    /* MAC.stop proves both DMA process states, FIFOs and descriptor tables
     * idle and withdraws its IRQ before we change receive ownership. */
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!line_free()) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
    session.phase = CONFIGURING;
    session.event_owned = true;
    bool ok = line_bit(&EXTI_RTEN, true) && line_bit(&EXTI_EVEN, true);
    nx_arch_irq_restore(guard);
    if (!ok)
        return NX_ERROR_IO;
    session.detector_owned = true;
    NX_WUM_WRITE(ENET_MAC_WUM_MPEN);
    nx_arch_dsb();
    if ((observe() & CONTROLS) != ENET_MAC_WUM_MPEN)
        return NX_ERROR_IO;
    NX_WUM_WRITE(ENET_MAC_WUM_MPEN | ENET_MAC_WUM_PWD);
    nx_arch_dsb();
    if ((observe() & CONTROLS) != (ENET_MAC_WUM_MPEN | ENET_MAC_WUM_PWD))
        return NX_ERROR_IO;
    session.receive_owned = true;
    if (!receiver(true))
        return NX_ERROR_IO;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    session.phase = ARMED;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_eth_magic_wait(const nx_eth_port_t* port,
                                   nx_time_us_t deadline) {
    nx_result_t result = admit(port, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (session.phase == ACKNOWLEDGING)
        return withdraw(deadline);
    if (session.phase != ARMED)
        return NX_ERROR_STATE;
    while (!nx_deadline_expired(deadline, nx_time_now_us())) {
        if (!live() || (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR) ||
            (EXTI_RTEN & EXTI_EVEN & LINE) == 0U ||
            (ENET_MAC_CFG & (ENET_MAC_CFG_TEN | ENET_MAC_CFG_REN)) !=
                ENET_MAC_CFG_REN)
            return NX_ERROR_STATE;
        const uint32_t flags = observe();
        if (session.seen) {
            session.phase = ACKNOWLEDGING;
            return withdraw(deadline);
        }
        if ((flags & CONTROLS) != (ENET_MAC_WUM_MPEN | ENET_MAC_WUM_PWD))
            return NX_ERROR_IO;
        NX_WUM_STEP();
    }
    result = withdraw(deadline);
    return result == NX_SUCCESS ? NX_ERROR_TIMEOUT : result;
}
nx_result_t nx_gd32_eth_magic_cancel(const nx_eth_port_t* port,
                                     nx_time_us_t deadline) {
    const nx_result_t result = admit(port, deadline);
    return result == NX_SUCCESS ? withdraw(deadline) : result;
}
