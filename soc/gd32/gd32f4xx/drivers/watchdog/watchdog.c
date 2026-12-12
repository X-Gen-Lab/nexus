/**
 * \file            watchdog.c
 * \brief           GD32 watchdog programming and retained preparation effects
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-16
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "watchdog.h"
#include "gd32f4xx_dbg.h"
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_fwdgt.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"

#if !defined(GD32F470)
#error "This watchdog mode requires the GD32F470 capture and oscillator review"
#endif

#ifndef NX_GD32_WATCHDOG_WRITE
#define NX_GD32_WATCHDOG_WRITE(address, value) (*(address) = (value))
#endif
#ifndef NX_GD32_WATCHDOG_POLL
#define NX_GD32_WATCHDOG_POLL(port) ((void)(port))
#endif
#ifndef NX_GD32_WATCHDOG_POLL_LIMIT
#define NX_GD32_WATCHDOG_POLL_LIMIT 1000000U
#endif

/** \brief Reject task operations before any register access. */
static bool task_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief Serialize shared register updates against local interrupt owners. */
static void update_bits(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    const nx_arch_irq_state_t incoming = nx_arch_irq_save();
    NX_GD32_WATCHDOG_WRITE(reg, (*reg & ~mask) | (value & mask));
    nx_arch_dsb();
    nx_arch_irq_restore(incoming);
}

/** \brief Reject output writes into provider storage or owned MMIO. */
static bool output_valid(const nx_gd32_watchdog_state_t* port,
                         const nx_watchdog_state_t* state) {
    uintptr_t out = (uintptr_t)state;
    size_t size = sizeof(*state);
    return state != NULL && out % _Alignof(nx_watchdog_state_t) == 0U &&
           out <= UINTPTR_MAX - size &&
           !(out < (uintptr_t)port + sizeof(*port) &&
             (uintptr_t)port < out + size) &&
           !(out < (uintptr_t)&FWDGT_CTL + 16U &&
             (uintptr_t)&FWDGT_CTL < out + size) &&
           !(out < (uintptr_t)&RCU_CTL + 256U &&
             (uintptr_t)&RCU_CTL < out + size) &&
           !(out < (uintptr_t)&FMC_WS + 256U &&
             (uintptr_t)&FMC_WS < out + size) &&
           !(out < (uintptr_t)&DBG_ID + 16U &&
             (uintptr_t)&DBG_ID < out + size) &&
           !(out < (uintptr_t)&TIMER_CTL0(TIMER4) + 0x54U &&
             (uintptr_t)&TIMER_CTL0(TIMER4) < out + size);
}

/** \brief Report effects without inventing guaranteed IRC32K bounds. */
static nx_watchdog_state_t observed(const nx_gd32_watchdog_state_t* port) {
    nx_watchdog_state_t state = port->state;
    if ((FMC_OBCTL0 & FMC_OBCTL0_NWDG_HW) == 0U) {
        state.enabled = true;
        state.irreversible = true;
    }
    /* DS Rev2.3 Table4-19 specifies only typ32kHz, no Min/Max. */
    state.minimum_timeout_us = 0U;
    state.maximum_timeout_us = 0U;
    state.debug_freeze = (DBG_CTL1 & DBG_CTL1_FWDGT_HOLD) != 0U;
    return state;
}

/* RM3.5 TIMER4_CH3 captures the internal IRC32K directly, on every eighth
 * rising edge. Disabling CH3 resets its input prescaler. Eight new edges
 * span at least seven full IRC32K periods regardless of the first edge phase.
 */
#define CAPTURE_MODE  (BIT(8) | TIMER_CHCTL1_CH3CAPPSC)
#define CAPTURE_FLAGS (TIMER_INTF_CH3IF | TIMER_INTF_CH3OF)

static bool capture_route(void) {
    return (RCU_APB1EN & RCU_APB1EN_TIMER4EN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_TIMER4RST) == 0U &&
           TIMER_IRMP(TIMER4) == TIMER4_CI3_RMP_IRC32K &&
           TIMER_CHCTL1(TIMER4) == CAPTURE_MODE &&
           TIMER_CTL0(TIMER4) == (TIMER_CTL0_CEN | TIMER_CTL0_UPDIS) &&
           TIMER_SMCFG(TIMER4) == 0U && TIMER_DMAINTEN(TIMER4) == 0U;
}

/** \brief Start counting eight fresh edges after the latest reload key. */
static bool arm_capture(nx_gd32_watchdog_state_t* port) {
    port->capture_armed = false;
    if (!port->capture_owned || !port->capture_started || !capture_route())
        return false;
    NX_GD32_WATCHDOG_WRITE(&TIMER_CHCTL2(TIMER4), 0U);
    if (TIMER_CHCTL2(TIMER4) != 0U)
        return false;
    NX_GD32_WATCHDOG_WRITE(&TIMER_INTF(TIMER4), ~(uint32_t)CAPTURE_FLAGS);
    if ((TIMER_INTF(TIMER4) & CAPTURE_FLAGS) != 0U)
        return false;
    NX_GD32_WATCHDOG_WRITE(&TIMER_CHCTL2(TIMER4), TIMER_CHCTL2_CH3EN);
    nx_arch_dsb();
    port->capture_armed = TIMER_CHCTL2(TIMER4) == TIMER_CHCTL2_CH3EN;
    return port->capture_armed;
}

/** \brief Reserve the idle timer without altering a pre-existing timer owner.
 */
static nx_result_t claim_capture(nx_gd32_watchdog_state_t* port) {
    if ((RCU_APB1EN & RCU_APB1EN_TIMER4EN) != 0U ||
        (RCU_APB1RST & RCU_APB1RST_TIMER4RST) != 0U)
        return NX_ERROR_BUSY;
    port->capture_owned = true;
    update_bits(&RCU_APB1EN, RCU_APB1EN_TIMER4EN, RCU_APB1EN_TIMER4EN);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_TIMER4EN) == 0U)
        return NX_ERROR_IO;
    if (TIMER_CTL0(TIMER4) != 0U || TIMER_CTL1(TIMER4) != 0U ||
        TIMER_SMCFG(TIMER4) != 0U || TIMER_DMAINTEN(TIMER4) != 0U ||
        TIMER_INTF(TIMER4) != 0U || TIMER_CHCTL0(TIMER4) != 0U ||
        TIMER_CHCTL1(TIMER4) != 0U || TIMER_CHCTL2(TIMER4) != 0U ||
        TIMER_IRMP(TIMER4) != 0U)
        return NX_ERROR_BUSY;
    port->timer_count = TIMER_CNT(TIMER4);
    port->timer_period = TIMER_CAR(TIMER4);
    port->timer_capture = TIMER_CH3CV(TIMER4);
    port->capture_started = true;
    NX_GD32_WATCHDOG_WRITE(&TIMER_CAR(TIMER4), UINT32_MAX);
    NX_GD32_WATCHDOG_WRITE(&TIMER_IRMP(TIMER4), TIMER4_CI3_RMP_IRC32K);
    NX_GD32_WATCHDOG_WRITE(&TIMER_CHCTL1(TIMER4), CAPTURE_MODE);
    NX_GD32_WATCHDOG_WRITE(&TIMER_CTL0(TIMER4),
                           TIMER_CTL0_CEN | TIMER_CTL0_UPDIS);
    return arm_capture(port) ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Return the exact dormant timer state before withdrawing its gate. */
static nx_result_t release_capture(nx_gd32_watchdog_state_t* port) {
    if (port->capture_started) {
        if ((RCU_APB1EN & RCU_APB1EN_TIMER4EN) == 0U)
            return NX_ERROR_IO;
        NX_GD32_WATCHDOG_WRITE(&TIMER_CHCTL2(TIMER4), 0U);
        NX_GD32_WATCHDOG_WRITE(&TIMER_CTL0(TIMER4), 0U);
        if (TIMER_CHCTL2(TIMER4) != 0U || TIMER_CTL0(TIMER4) != 0U)
            return NX_ERROR_IO;
        NX_GD32_WATCHDOG_WRITE(&TIMER_CHCTL1(TIMER4), 0U);
        NX_GD32_WATCHDOG_WRITE(&TIMER_IRMP(TIMER4), 0U);
        NX_GD32_WATCHDOG_WRITE(&TIMER_CAR(TIMER4), port->timer_period);
        NX_GD32_WATCHDOG_WRITE(&TIMER_CNT(TIMER4), port->timer_count);
        NX_GD32_WATCHDOG_WRITE(&TIMER_CH3CV(TIMER4), port->timer_capture);
        NX_GD32_WATCHDOG_WRITE(&TIMER_INTF(TIMER4), 0U);
        nx_arch_dsb();
        if (TIMER_CHCTL1(TIMER4) != 0U || TIMER_IRMP(TIMER4) != 0U ||
            TIMER_CAR(TIMER4) != port->timer_period ||
            TIMER_CNT(TIMER4) != port->timer_count ||
            TIMER_CH3CV(TIMER4) != port->timer_capture ||
            TIMER_INTF(TIMER4) != 0U)
            return NX_ERROR_IO;
        port->capture_armed = false;
        port->capture_started = false;
    }
    if (port->capture_owned) {
        update_bits(&RCU_APB1EN, RCU_APB1EN_TIMER4EN, 0U);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_TIMER4EN) != 0U)
            return NX_ERROR_IO;
        port->capture_owned = false;
    }
    return NX_SUCCESS;
}

/** \brief Restore acquired fields; failed restoration keeps its owner. */
static nx_result_t restore_preparation(nx_gd32_watchdog_state_t* port) {
    if (release_capture(port) != NX_SUCCESS)
        return NX_ERROR_IO;
    if (port->debug_owned) {
        update_bits(&DBG_CTL1, DBG_CTL1_FWDGT_HOLD, port->saved_debug);
        nx_arch_dsb();
        if ((DBG_CTL1 & DBG_CTL1_FWDGT_HOLD) !=
            (port->saved_debug & DBG_CTL1_FWDGT_HOLD)) {
            return NX_ERROR_IO;
        }
        port->debug_owned = false;
    }
    if (port->lsi_owned) {
        update_bits(&RCU_RSTSCK, RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_RSTFC, 0U);
        nx_arch_dsb();
        if ((RCU_RSTSCK & RCU_RSTSCK_IRC32KEN) != 0U) {
            return NX_ERROR_IO;
        }
        port->lsi_owned = false;
    }
    port->preparation_retained = false;
    return NX_SUCCESS;
}

/** \brief Assemble one owner without enabling the irreversible counter. */
nx_result_t nx_gd32_watchdog_initialize(nx_gd32_watchdog_state_t* port) {
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->initialized) {
        return NX_ERROR_BUSY;
    }
    *port = (nx_gd32_watchdog_state_t){.initialized = true};
    port->state = observed(port);
    if (port->state.enabled) {
        nx_result_t result = claim_capture(port);
        if (result != NX_SUCCESS && release_capture(port) != NX_SUCCESS)
            return NX_ERROR_IO;
        return result;
    }
    return NX_SUCCESS;
}

/** \brief Prepare reversible fields, then own activation before programming. */
nx_result_t nx_gd32_watchdog_enable(void* context, uint32_t timeout_us,
                                    bool debug_freeze,
                                    nx_watchdog_state_t* state) {
    nx_gd32_watchdog_state_t* port = context;
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == NULL || !port->initialized || !output_valid(port, state)) {
        return NX_ERROR_INVALID;
    }
    port->state = observed(port);
    *state = port->state;
    if (port->state.enabled) {
        return NX_ERROR_STATE;
    }
    if (port->preparation_retained) {
        return NX_ERROR_BUSY;
    }
    /* A nominal interval rounded to five IRC32K ticks expires before the
     * seven-period reload guard. 157 us is the first integral request that
     * rounds up to nine ticks with the minimum divider (RLD=2). */
    if (timeout_us < 157U || timeout_us > 32760031U) {
        return NX_ERROR_INVALID;
    }
    if (FWDGT_STAT != 0U) {
        return NX_ERROR_BUSY;
    }
    uint32_t divisor = 4U;
    uint8_t prescaler = 0U;
    uint64_t clocks = ((uint64_t)timeout_us * 32000U + 999999U) / 1000000U;
    uint32_t reload;
    for (;;) {
        /* UM Rev3.5 Table16-1: (RLD*divider+1)/IRC32K; not the
         * STM32 (RLR+1)*divider formula. Round nominal duration upward. */
        reload = (uint32_t)((clocks - 1U + divisor - 1U) / divisor);
        if (reload <= 4095U) {
            break;
        }
        divisor *= 2U;
        ++prescaler;
    }
    port->saved_debug = DBG_CTL1;
    port->lsi_owned = (RCU_RSTSCK & RCU_RSTSCK_IRC32KEN) == 0U;
    port->preparation_retained = true;
    if (port->lsi_owned)
        update_bits(&RCU_RSTSCK, RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_RSTFC,
                    RCU_RSTSCK_IRC32KEN);
    uint32_t remaining = NX_GD32_WATCHDOG_POLL_LIMIT;
    while ((RCU_RSTSCK & RCU_RSTSCK_IRC32KSTB) == 0U && remaining-- != 0U) {
        NX_GD32_WATCHDOG_POLL(port);
    }
    if ((RCU_RSTSCK & RCU_RSTSCK_IRC32KSTB) == 0U) {
        (void)restore_preparation(port);
        *state = observed(port);
        return NX_ERROR_IO;
    }
    uint32_t debug = DBG_CTL1;
    uint32_t selected = debug_freeze ? debug | DBG_CTL1_FWDGT_HOLD
                                     : debug & ~(uint32_t)DBG_CTL1_FWDGT_HOLD;
    port->debug_owned =
        (debug & DBG_CTL1_FWDGT_HOLD) != (selected & DBG_CTL1_FWDGT_HOLD);
    if (port->debug_owned)
        update_bits(&DBG_CTL1, DBG_CTL1_FWDGT_HOLD, selected);
    nx_arch_dsb();
    if ((DBG_CTL1 & DBG_CTL1_FWDGT_HOLD) != (selected & DBG_CTL1_FWDGT_HOLD)) {
        (void)restore_preparation(port);
        *state = observed(port);
        return NX_ERROR_IO;
    }
    nx_result_t capture = claim_capture(port);
    if (capture != NX_SUCCESS) {
        nx_result_t cleanup = restore_preparation(port);
        *state = observed(port);
        return cleanup == NX_SUCCESS ? capture : cleanup;
    }
    /* The official combined fwdgt_config starts the counter before setup.
     * Own that same irreversible enable explicitly instead of treating the
     * helper as reversible preparation. Disabled shadow progress is unproven.
     */
    port->state.enabled = true;
    port->state.irreversible = true;
    fwdgt_enable();
    ErrStatus programmed = fwdgt_prescaler_value_config(prescaler);
    if (programmed == SUCCESS)
        programmed = fwdgt_reload_value_config((uint16_t)reload);
    fwdgt_write_disable();
    nx_arch_dsb();
    port->state = observed(port);
    *state = port->state;
    if (programmed != SUCCESS || FWDGT_STAT != 0U || FWDGT_PSC != prescaler ||
        FWDGT_RLD != reload || port->state.debug_freeze != debug_freeze) {
        return NX_ERROR_IO;
    }
    fwdgt_counter_reload();
    return arm_capture(port) ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Feed a known owner, including hardware-option automatic enable. */
nx_result_t nx_gd32_watchdog_feed(void* context) {
    nx_gd32_watchdog_state_t* port = context;
    if (!nx_arch_is_privileged()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == NULL || !port->initialized) {
        return NX_ERROR_INVALID;
    }
    if (!observed(port).enabled) {
        return NX_ERROR_STATE;
    }
    if (!port->capture_armed) {
        (void)arm_capture(port);
        return NX_ERROR_STATE;
    }
    if (!capture_route() || TIMER_CHCTL2(TIMER4) != TIMER_CHCTL2_CH3EN ||
        (TIMER_INTF(TIMER4) & TIMER_INTF_CH3IF) == 0U)
        return NX_ERROR_STATE;
    fwdgt_counter_reload();
    return arm_capture(port) ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Unknown physical timeout never hides an observed enabled effect. */
nx_result_t nx_gd32_watchdog_state(const void* context,
                                   nx_watchdog_state_t* state) {
    const nx_gd32_watchdog_state_t* port = context;
    if (!nx_arch_is_privileged()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == NULL || !port->initialized || !output_valid(port, state)) {
        return NX_ERROR_INVALID;
    }
    *state = observed(port);
    return state->enabled ? NX_ERROR_UNSUPPORTED : NX_SUCCESS;
}

/** \brief Retry preparation cleanup, never erase an enabled effect. */
nx_result_t nx_gd32_watchdog_stop(nx_gd32_watchdog_state_t* port) {
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == NULL || !port->initialized) {
        return NX_ERROR_INVALID;
    }
    port->state = observed(port);
    if (port->state.enabled) {
        return NX_ERROR_UNSUPPORTED;
    }
    nx_result_t result = restore_preparation(port);
    if (result == NX_SUCCESS) {
        port->initialized = false;
    }
    return result;
}

/** \brief One shared immutable method table for this execution mode. */
const nx_watchdog_ops_t nx_gd32_watchdog_ops = {
    .enable = nx_gd32_watchdog_enable,
    .feed = nx_gd32_watchdog_feed,
    .state = nx_gd32_watchdog_state,
};
