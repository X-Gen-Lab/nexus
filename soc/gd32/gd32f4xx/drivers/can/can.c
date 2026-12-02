/**
 * \file            can.c
 * \brief           GD32 CAN0 clock, filter-domain and vector ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/can/can.h"
#include "gd32f4xx_can.h"
#include "gd32f4xx_provider.h"
#ifndef NEXUS_CLOCK_APB1_HZ
#include "nexus_config.h"
#endif
_Static_assert(NEXUS_CLOCK_APB1_HZ == 16000000U, "reviewed GD32 IRC16/APB1");
/* The SDK defines lvalue register macros. GCC/Clang constant folding makes
 * their addresses testable without weakening pedantic C11 diagnostics. */
#define GD_CAN_OFFSET(reg, offset)                                             \
    _Static_assert(__builtin_constant_p((uintptr_t) & (reg))                   \
                       ? (uintptr_t) & (reg) == CAN0 + (offset)                \
                       : 0,                                                    \
                   "Actual GD32 CAN SDK register offset")
GD_CAN_OFFSET(CAN_CTL(CAN0), 0x00U);
GD_CAN_OFFSET(CAN_STAT(CAN0), 0x04U);
GD_CAN_OFFSET(CAN_TSTAT(CAN0), 0x08U);
GD_CAN_OFFSET(CAN_RFIFO0(CAN0), 0x0CU);
GD_CAN_OFFSET(CAN_RFIFO1(CAN0), 0x10U);
GD_CAN_OFFSET(CAN_INTEN(CAN0), 0x14U);
GD_CAN_OFFSET(CAN_ERR(CAN0), 0x18U);
GD_CAN_OFFSET(CAN_BT(CAN0), 0x1CU);
GD_CAN_OFFSET(CAN_TMI(CAN0, 0U), 0x180U);
GD_CAN_OFFSET(CAN_TMP(CAN0, 2U), 0x1A4U);
GD_CAN_OFFSET(CAN_TMDATA1(CAN0, 2U), 0x1ACU);
GD_CAN_OFFSET(CAN_RFIFOMI(CAN0, 0U), 0x1B0U);
GD_CAN_OFFSET(CAN_RFIFOMDATA1(CAN0, 1U), 0x1CCU);
GD_CAN_OFFSET(CAN_FCTL(CAN0), 0x200U);
GD_CAN_OFFSET(CAN_FMCFG(CAN0), 0x204U);
GD_CAN_OFFSET(CAN_FSCFG(CAN0), 0x20CU);
GD_CAN_OFFSET(CAN_FAFIFO(CAN0), 0x214U);
GD_CAN_OFFSET(CAN_FW(CAN0), 0x21CU);
GD_CAN_OFFSET(CAN_FDATA0(CAN0, 0U), 0x240U);
GD_CAN_OFFSET(CAN_FDATA1(CAN0, 27U), 0x31CU);
#undef GD_CAN_OFFSET
_Static_assert(CAN_CTL_IWMOD == 1U && CAN_STAT_IWS == 1U &&
                   CAN_CTL_ARD == 16U && CAN_CTL_RFOD == 8U &&
                   CAN_CTL_TFO == 4U && CAN_TSTAT_MTF0 == 1U &&
                   CAN_TSTAT_MTFNERR0 == 2U && CAN_TSTAT_MAL0 == 4U &&
                   CAN_TSTAT_MTE0 == 8U && CAN_TSTAT_MST0 == 128U &&
                   CAN_TSTAT_TME0 == (1U << 26U) && CAN_RFIFO0_RFD0 == 32U &&
                   CAN_RFIFO0_RFO0 == 16U && CAN_RFIFOMI_FF == 4U &&
                   CAN_RFIFOMI_FT == 2U && CAN_ERR_BOERR == 4U &&
                   CAN_FCTL_FLD == 1U && CAN_FCTL_HBC1F == 0x3F00U,
               "CAN mechanism masks must match actual SDK");
_Static_assert(CAN0_TX_IRQn == 19 && CAN0_RX0_IRQn == 20 &&
                   CAN0_RX1_IRQn == 21 && CAN0_EWMC_IRQn == 22 &&
                   CAN1_TX_IRQn == 63 && CAN1_RX0_IRQn == 64 &&
                   CAN1_RX1_IRQn == 65 && CAN1_EWMC_IRQn == 66 &&
                   CAN1 - CAN0 == 0x400U,
               "CAN exact vector/controller identities");
#ifndef NX_GD_CAN_BASE
#define NX_GD_CAN_BASE ((uintptr_t)CAN0)
#endif
#ifndef NX_GD_CAN_IRQ_BUSY
#define NX_GD_CAN_IRQ_BUSY(irq)                                                \
    (NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq) || NVIC_GetActive(irq))
#endif
#ifndef NX_GD_CAN_IRQ_GROUP
#define NX_GD_CAN_IRQ_GROUP() NVIC_GetPriorityGrouping()
#endif
#ifndef NX_GD_CAN_RESET_POLL
#define NX_GD_CAN_RESET_POLL() ((void)0)
#endif
#if defined(GD32F450) || defined(GD32F470)
#define GD_CAN_LAST_IRQ IPA_IRQn
#else
#define GD_CAN_LAST_IRQ FPU_IRQn
#endif
static const IRQn_Type s_irqs[] = {CAN0_TX_IRQn, CAN0_RX0_IRQn, CAN0_RX1_IRQn,
                                   CAN0_EWMC_IRQn};

static bool task_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief Change a single gate or reset without disturbing another APB owner.
 */
static bool set_bit(volatile uint32_t* reg, uint32_t bit, bool enable) {
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (enable)
        *reg |= bit;
    else
        *reg &= ~bit;
    nx_arch_dsb();
    const bool accepted = ((*reg & bit) != 0U) == enable;
    nx_arch_irq_restore(saved);
    return accepted;
}

/** \brief Inspect reset control, pending TX/RX and enabled filter banks. */
static bool cold_idle(void) {
    const uintptr_t base = NX_GD_CAN_BASE;
    return (NX_CAN_READ(base, 0U) & UINT32_C(0xffff)) == CAN_CTL_SLPWMOD &&
           (NX_CAN_READ(base, 4U) & (CAN_STAT_IWS | CAN_STAT_SLPWS)) ==
               CAN_STAT_SLPWS &&
           NX_CAN_READ(base, 8U) ==
               (CAN_TSTAT_TME0 | CAN_TSTAT_TME1 | CAN_TSTAT_TME2) &&
           (NX_CAN_READ(base, 0x0cU) &
            (CAN_RFIFO0_RFL0 | CAN_RFIFO0_RFF0 | CAN_RFIFO0_RFO0)) == 0U &&
           (NX_CAN_READ(base, 0x10U) &
            (CAN_RFIFO1_RFL1 | CAN_RFIFO1_RFF1 | CAN_RFIFO1_RFO1)) == 0U &&
           NX_CAN_READ(base, 0x14U) == 0U && NX_CAN_READ(base, 0x21cU) == 0U &&
           NX_CAN_READ(base, 0x204U) == 0U && NX_CAN_READ(base, 0x20cU) == 0U &&
           NX_CAN_READ(base, 0x214U) == 0U;
}

/** \brief Claim both-controller filter domain before starting CAN0 alone. */
nx_result_t nx_gd_can_prepare(nx_can_controller_t* port,
                              const nx_gd_can_config_t* config) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (port == NULL || config == NULL || config->domain == NULL ||
        config->lease == NULL || config->events == NULL ||
        config->capacity == 0U || config->index != 0U || config->fifo_order ||
        config->domain->split != NX_CAN_SHARED_BANKS ||
        config->irq_policy.priority_bits != __NVIC_PRIO_BITS ||
        config->irq_policy.external_irq_count != GD_CAN_LAST_IRQ + 1U ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    nx_can_filter_domain_t* d = config->domain;
    nx_gd_can_lease_t* lease = config->lease;
    if (lease->gate || port->snapshot.started || port->publishers ||
        d->configured || d->retained || d->active_mask ||
        (RCU_APB1EN & (RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN)) ||
        (RCU_APB1RST & (RCU_APB1RST_CAN0RST | RCU_APB1RST_CAN1RST)))
        return NX_ERROR_BUSY;
    for (size_t i = 0U; i < 4U; ++i)
        if (NX_GD_CAN_IRQ_BUSY(s_irqs[i]))
            return NX_ERROR_BUSY;
    d->primary = NX_GD_CAN_BASE;
    d->clock_enable = &RCU_APB1EN;
    d->primary_clock_mask = RCU_APB1EN_CAN0EN;
    d->secondary_clock_mask = RCU_APB1EN_CAN1EN;
    if (!nx_can_filter_domain_valid(d))
        return NX_ERROR_INVALID;
    port->registers = d->primary;
    port->domain = d;
    port->events = config->events;
    port->capacity = config->capacity;
    port->timing = config->timing;
    port->irq_policy = config->irq_policy;
    port->clock_hz = NEXUS_CLOCK_APB1_HZ;
    port->drain_timeout_us = config->drain_timeout_us;
    port->poll_limit = config->poll_limit;
    port->mode = NX_CAN_SILENT_LOOPBACK;
    port->index = 0U;
    port->fifo_order = false;
    port->max_extended_id_mailbox0 = true;
    for (size_t i = 0U; i < 4U; ++i)
        port->sources[i] =
            (nx_irq_source_t){.irq_number = (int16_t)s_irqs[i],
                              .priority = config->priority,
                              .priority_group = (uint8_t)NX_GD_CAN_IRQ_GROUP()};
    lease->gate = true;
    if (!set_bit(&RCU_APB1EN, RCU_APB1EN_CAN0EN, true))
        return NX_ERROR_IO;
    if (!cold_idle()) {
        if (!set_bit(&RCU_APB1EN, RCU_APB1EN_CAN0EN, false))
            return NX_ERROR_IO;
        lease->gate = false;
        return NX_ERROR_BUSY;
    }
    lease->programmed = true;
    return nx_can_controller_initialize(port);
}

/** \brief Reset only a proved, drained CAN0 while its peer remains idle. */
nx_result_t nx_gd_can_close(nx_can_controller_t* port,
                            nx_gd_can_lease_t* lease) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (port == NULL || lease == NULL)
        return NX_ERROR_INVALID;
    if (!lease->gate)
        return NX_SUCCESS;
    if ((RCU_APB1EN & RCU_APB1EN_CAN1EN) || (RCU_APB1RST & RCU_APB1RST_CAN1RST))
        return NX_ERROR_BUSY;
    if (port->snapshot.started) {
        nx_result_t stopped = nx_classic_can_ops.stop(port);
        if (stopped != NX_SUCCESS)
            return stopped;
    }
    if (lease->programmed) {
        if ((RCU_APB1EN & RCU_APB1EN_CAN0EN) == 0U)
            return NX_ERROR_IO;
        if (!set_bit(&RCU_APB1RST, RCU_APB1RST_CAN0RST, true))
            return NX_ERROR_IO;
        NX_GD_CAN_RESET_POLL();
        if (!set_bit(&RCU_APB1RST, RCU_APB1RST_CAN0RST, false) || !cold_idle())
            return NX_ERROR_IO;
        lease->programmed = false;
        port->domain->configured = false;
        port->domain->retained = false;
    }
    if (!set_bit(&RCU_APB1EN, RCU_APB1EN_CAN0EN, false))
        return NX_ERROR_IO;
    lease->gate = false;
    return NX_SUCCESS;
}
