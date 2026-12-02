/**
 * \file            can.c
 * \brief           GD32 classic CAN clock, filter-domain and vector ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_classic_can.h"

#if defined(GD32F403)
#include "gd32f403_can.h"
#include "system.h"
#define GD_CAN_READY()  nx_gd403_system_ready()
#define GD_CAN_APB1_HZ  8000000U
#define GD_CAN_LAST_IRQ USBFS_IRQn
#else
#include "gd32f4xx_can.h"
#include "gd32f4xx_provider.h"
#define GD_CAN_READY() nx_gd32_system_ready()
#define GD_CAN_APB1_HZ 16000000U
#if defined(GD32F450) || defined(GD32F470)
#define GD_CAN_LAST_IRQ IPA_IRQn
#else
#define GD_CAN_LAST_IRQ FPU_IRQn
#endif
#endif

#ifndef NEXUS_CLOCK_APB1_HZ
#include "nexus_config.h"
#endif
_Static_assert(NEXUS_CLOCK_APB1_HZ == GD_CAN_APB1_HZ,
               "Reviewed GD32 CAN APB1 rate");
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
#ifndef NX_GD_CAN1_BASE
#define NX_GD_CAN1_BASE ((uintptr_t)CAN1)
#endif
#ifndef NX_GD_CAN_IRQ_BUSY
#define NX_GD_CAN_IRQ_BUSY(irq)                                                \
    (NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq) || NVIC_GetActive(irq))
#endif
#ifndef NX_GD_CAN_IRQ_CLEAR
#define NX_GD_CAN_IRQ_CLEAR(irq) NVIC_ClearPendingIRQ(irq)
#endif
#ifndef NX_GD_CAN_IRQ_GROUP
#define NX_GD_CAN_IRQ_GROUP() NVIC_GetPriorityGrouping()
#endif
#ifndef NX_GD_CAN_RESET_POLL
#define NX_GD_CAN_RESET_POLL() ((void)0)
#endif
#define CAN0_LEASE UINT8_C(1)
#define CAN1_LEASE UINT8_C(2)
static const IRQn_Type s_irqs[][4] = {
    {CAN0_TX_IRQn, CAN0_RX0_IRQn, CAN0_RX1_IRQn, CAN0_EWMC_IRQn},
    {CAN1_TX_IRQn, CAN1_RX0_IRQn, CAN1_RX1_IRQn, CAN1_EWMC_IRQn}};

static bool vectors_idle(uint8_t index) {
    for (size_t i = 0U; i < 4U; ++i) {
        if (NX_GD_CAN_IRQ_BUSY(s_irqs[index][i]))
            return false;
    }
    return true;
}

static bool withdraw_vectors(uint8_t index) {
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    for (size_t i = 0U; i < 4U; ++i) {
        NX_GD_CAN_IRQ_CLEAR(s_irqs[index][i]);
    }
    nx_arch_dsb();
    const bool retired = vectors_idle(index);
    nx_arch_irq_restore(saved);
    return retired;
}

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

/** \brief Inspect reset transport without reading CAN1's reserved region. */
static bool cold_transport(uintptr_t base) {
    return (NX_CAN_READ(base, 0U) & UINT32_C(0xffff)) == CAN_CTL_SLPWMOD &&
           (NX_CAN_READ(base, 4U) & (CAN_STAT_IWS | CAN_STAT_SLPWS)) ==
               CAN_STAT_SLPWS &&
           NX_CAN_READ(base, 8U) ==
               (CAN_TSTAT_TME0 | CAN_TSTAT_TME1 | CAN_TSTAT_TME2) &&
           (NX_CAN_READ(base, 0x0cU) &
            (CAN_RFIFO0_RFL0 | CAN_RFIFO0_RFF0 | CAN_RFIFO0_RFO0)) == 0U &&
           (NX_CAN_READ(base, 0x10U) &
            (CAN_RFIFO1_RFL1 | CAN_RFIFO1_RFF1 | CAN_RFIFO1_RFO1)) == 0U &&
           NX_CAN_READ(base, 0x14U) == 0U;
}

/** \brief Shared filter register space exists only in CAN0. */
static bool cold_filters(void) {
    const uintptr_t base = NX_GD_CAN_BASE;
    const uint32_t control = CAN_FCTL_HBC1F | CAN_FCTL_FLD;
    const uint32_t reset_control = (14U << 8U) | CAN_FCTL_FLD;
    return (NX_CAN_READ(base, 0x200U) & control) == reset_control &&
           NX_CAN_READ(base, 0x21cU) == 0U && NX_CAN_READ(base, 0x204U) == 0U &&
           NX_CAN_READ(base, 0x20cU) == 0U && NX_CAN_READ(base, 0x214U) == 0U;
}

static bool drop_gate(nx_gd_can_lease_t* lease, uint8_t owner, uint32_t gate) {
    if ((lease->gate & owner) == 0U)
        return true;
    if (!set_bit(&RCU_APB1EN, gate, false))
        return false;
    lease->gate &= (uint8_t)~owner;
    return true;
}

static nx_result_t reject_cold(nx_gd_can_lease_t* lease) {
    return drop_gate(lease, CAN1_LEASE, RCU_APB1EN_CAN1EN) &&
                   drop_gate(lease, CAN0_LEASE, RCU_APB1EN_CAN0EN)
               ? NX_ERROR_BUSY
               : NX_ERROR_IO;
}

/** \brief Claim one transport and its exclusive shared filter domain. */
nx_result_t nx_gd_can_prepare(nx_can_controller_t* port,
                              const nx_gd_can_config_t* config) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
#if defined(GD32F470)
    const uint8_t last_controller = 1U;
#else
    const uint8_t last_controller = 0U;
#endif
    if (port == NULL || config == NULL || config->domain == NULL ||
        config->lease == NULL || config->events == NULL ||
        config->capacity == 0U || config->index > last_controller ||
        config->fifo_order ||
        config->domain->split !=
            (config->index == 0U ? NX_CAN_SHARED_BANKS : 0U) ||
        config->irq_policy.priority_bits != __NVIC_PRIO_BITS ||
        config->irq_policy.external_irq_count != GD_CAN_LAST_IRQ + 1U ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (!GD_CAN_READY())
        return NX_ERROR_STATE;
    nx_can_filter_domain_t* d = config->domain;
    nx_gd_can_lease_t* lease = config->lease;
    if (lease->gate || port->snapshot.started || port->publishers ||
        d->configured || d->retained || d->active_mask ||
        (RCU_APB1EN & (RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN)) ||
        (RCU_APB1RST & (RCU_APB1RST_CAN0RST | RCU_APB1RST_CAN1RST)))
        return NX_ERROR_BUSY;
    if (!vectors_idle(0U) || !vectors_idle(1U))
        return NX_ERROR_BUSY;
    d->primary = NX_GD_CAN_BASE;
    d->clock_enable = &RCU_APB1EN;
    d->primary_clock_mask = RCU_APB1EN_CAN0EN;
    d->secondary_clock_mask = RCU_APB1EN_CAN1EN;
    if (!nx_can_filter_domain_valid(d))
        return NX_ERROR_INVALID;
    port->registers = config->index == 0U ? d->primary : NX_GD_CAN1_BASE;
    port->domain = d;
    port->events = config->events;
    port->capacity = config->capacity;
    port->timing = config->timing;
    port->irq_policy = config->irq_policy;
    port->clock_hz = NEXUS_CLOCK_APB1_HZ;
    port->drain_timeout_us = config->drain_timeout_us;
    port->poll_limit = config->poll_limit;
    port->mode = NX_CAN_SILENT_LOOPBACK;
    port->index = config->index;
    port->fifo_order = false;
    port->max_extended_id_mailbox0 = true;
    for (size_t i = 0U; i < 4U; ++i)
        port->sources[i] =
            (nx_irq_source_t){.irq_number = (int16_t)s_irqs[port->index][i],
                              .priority = config->priority,
                              .priority_group = (uint8_t)NX_GD_CAN_IRQ_GROUP()};
    lease->gate = CAN0_LEASE;
    if (!set_bit(&RCU_APB1EN, RCU_APB1EN_CAN0EN, true))
        return NX_ERROR_IO;
    if (!cold_transport(NX_GD_CAN_BASE) || !cold_filters())
        return reject_cold(lease);
    if (port->index == 1U) {
        lease->gate |= CAN1_LEASE;
        if (!set_bit(&RCU_APB1EN, RCU_APB1EN_CAN1EN, true))
            return NX_ERROR_IO;
        if (!cold_transport(NX_GD_CAN1_BASE))
            return reject_cold(lease);
    }
    lease->programmed = lease->gate;
    return nx_can_controller_initialize(port);
}

static bool reset_controller(uint32_t gate, uint32_t reset, uintptr_t base) {
    if ((RCU_APB1EN & gate) == 0U || !set_bit(&RCU_APB1RST, reset, true))
        return false;
    NX_GD_CAN_RESET_POLL();
    return set_bit(&RCU_APB1RST, reset, false) && cold_transport(base);
}

/** \brief Drain and release CAN1 before resetting the shared CAN0 filters. */
nx_result_t nx_gd_can_close(nx_can_controller_t* port,
                            nx_gd_can_lease_t* lease) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (port == NULL || lease == NULL)
        return NX_ERROR_INVALID;
    if (!lease->gate)
        return NX_SUCCESS;
    if ((lease->gate & CAN1_LEASE) == 0U &&
        ((RCU_APB1EN & RCU_APB1EN_CAN1EN) != 0U ||
         (RCU_APB1RST & RCU_APB1RST_CAN1RST) != 0U))
        return NX_ERROR_BUSY;
    if (port->snapshot.started) {
        uint32_t both =
            RCU_APB1EN_CAN0EN | (port->index == 1U ? RCU_APB1EN_CAN1EN : 0U);
        if ((RCU_APB1EN & both) != both)
            return NX_ERROR_IO;
        nx_result_t stopped = nx_classic_can_ops.stop(port);
        if (stopped != NX_SUCCESS)
            return stopped;
    }
    if (port->domain->active_mask != 0U)
        return NX_ERROR_BUSY;
    const uint8_t transport = port->index == 0U ? CAN0_LEASE : CAN1_LEASE;
    if ((lease->programmed & transport) != 0U) {
        const uint32_t gates =
            RCU_APB1EN_CAN0EN | (port->index == 1U ? RCU_APB1EN_CAN1EN : 0U);
        if ((RCU_APB1EN & gates) != gates)
            return NX_ERROR_IO;
        if (NX_CAN_READ(port->registers, 0x14U) != 0U ||
            !withdraw_vectors(port->index))
            return NX_ERROR_BUSY;
    }
    if ((lease->programmed & CAN1_LEASE) != 0U) {
        if (!reset_controller(RCU_APB1EN_CAN1EN, RCU_APB1RST_CAN1RST,
                              NX_GD_CAN1_BASE))
            return NX_ERROR_IO;
        lease->programmed &= (uint8_t)~CAN1_LEASE;
    }
    if (!drop_gate(lease, CAN1_LEASE, RCU_APB1EN_CAN1EN))
        return NX_ERROR_IO;
    if ((lease->programmed & CAN0_LEASE) != 0U) {
        if ((RCU_APB1EN & RCU_APB1EN_CAN0EN) == 0U)
            return NX_ERROR_IO;
        if (port->index == 1U &&
            (!vectors_idle(0U) || ((RCU_APB1RST & RCU_APB1RST_CAN0RST) == 0U &&
                                   !cold_transport(NX_GD_CAN_BASE))))
            return NX_ERROR_BUSY;
        if (!reset_controller(RCU_APB1EN_CAN0EN, RCU_APB1RST_CAN0RST,
                              NX_GD_CAN_BASE) ||
            !cold_filters())
            return NX_ERROR_IO;
        lease->programmed = 0U;
        port->domain->configured = false;
        port->domain->retained = false;
    }
    return drop_gate(lease, CAN0_LEASE, RCU_APB1EN_CAN0EN) ? NX_SUCCESS
                                                           : NX_ERROR_IO;
}
