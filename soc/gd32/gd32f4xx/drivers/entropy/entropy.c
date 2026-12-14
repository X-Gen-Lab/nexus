/**
 * \file            entropy.c
 * \brief           Polled GD32F470 TRNG with first-word and continuous checks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "../../include/nexus/soc/gd32_trng_recovery.h"
#include "dispatch_checks.h"
#include "gd32f4xx_entropy.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_trng.h"
#include "nexus/arch/arch.h"

#define TRNG_REQUIRES_STOP 0x80U
#define CK48M_LIVE                                                             \
    (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_IRC48MSTB)
#define TRNG_ERRORS                                                            \
    (TRNG_STAT_SECS | TRNG_STAT_CECS | TRNG_STAT_SEIF | TRNG_STAT_CEIF)

/** \brief Source operations serialize on a privileged task with IRQ delivery
 * enabled. */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief USBHS, USBFS and SDIO share CK48M with this generator. */
static bool shared_clock_active(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_USBHSEN) ||
           (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) ||
           (RCU_APB2EN & RCU_APB2EN_SDIOEN);
}

/** \brief CTC depends directly on IRC48M, independently of the CK48M mux. */
static bool owns_oscillator_elsewhere(void) {
    return (RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) ||
           (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIE);
}

/** \brief A disabled gate or asserted reset invalidates peripheral register
 * observations. */
static bool accessible(void) {
    return (RCU_AHB2EN & RCU_AHB2EN_TRNGEN) &&
           !(RCU_AHB2RST & RCU_AHB2RST_TRNGRST);
}

/** \brief Only polled access is owned; a live vector or peripheral interrupt
 * belongs elsewhere. */
static bool foreign_irq(void) {
    return NVIC_GetEnableIRQ(TRNG_IRQn) || NVIC_GetPendingIRQ(TRNG_IRQn) ||
           NVIC_GetActive(TRNG_IRQn);
}

nx_result_t nx_gd32_entropy_admit(const nx_gd32_entropy_state_t* state) {
    if (!nx_io_dispatch_span(state, sizeof(*state),
                             _Alignof(nx_gd32_entropy_state_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->running || state->generator || state->gate || state->mux ||
        state->oscillator)
        return NX_ERROR_BUSY;
    if (foreign_irq() || (RCU_AHB2RST & RCU_AHB2RST_TRNGRST))
        return NX_ERROR_BUSY;
    if (accessible() && (TRNG_CTL & (TRNG_CTL_TRNGEN | TRNG_CTL_TRNGIE)))
        return NX_ERROR_BUSY;
    if ((RCU_ADDCTL & RCU_ADDCTL_CK48MSEL) == 0U && shared_clock_active())
        return NX_ERROR_BUSY;
    if ((RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) == 0U &&
        (owns_oscillator_elsewhere() || shared_clock_active()))
        return NX_ERROR_BUSY;
    if ((RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) &&
        !(RCU_ADDCTL & RCU_ADDCTL_IRC48MSTB))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_entropy_prepare(nx_gd32_entropy_state_t* state) {
    nx_result_t result = nx_gd32_entropy_admit(state);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    nx_time_us_t end;
    result = nx_deadline_finite_after(nx_time_now_us(), 2000U, &end);
    if (result != NX_SUCCESS)
        return result;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!(RCU_AHB2EN & RCU_AHB2EN_TRNGEN)) {
        state->gate = true;
        rcu_periph_clock_enable(RCU_TRNG);
        nx_arch_dsb();
    }
    nx_arch_irq_restore(saved);
    if (!accessible())
        return NX_ERROR_IO;
    if ((TRNG_CTL & (TRNG_CTL_TRNGEN | TRNG_CTL_TRNGIE)) || foreign_irq())
        return NX_ERROR_BUSY;
    saved = nx_arch_irq_save();
    if (!(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN)) {
        state->oscillator = true;
        state->clear_ready_event = (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF) == 0U;
        rcu_osci_on(RCU_IRC48M);
        nx_arch_dsb();
    }
    nx_arch_irq_restore(saved);
    /* The iteration ceiling also bounds a stalled monotonic clock. */
    unsigned poll = 0U;
    for (;;) {
        const bool stable = (RCU_ADDCTL & RCU_ADDCTL_IRC48MSTB) != 0U;
        if (nx_deadline_expired(end, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        if (stable)
            break;
        if (++poll >= 4096U)
            return NX_ERROR_TIMEOUT;
        nx_arch_dsb();
    }
    saved = nx_arch_irq_save();
    if (!(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL)) {
        if (shared_clock_active()) {
            nx_arch_irq_restore(saved);
            return NX_ERROR_BUSY;
        }
        state->mux = true;
        rcu_ck48m_clock_config(RCU_CK48MSRC_IRC48M);
        nx_arch_dsb();
    }
    nx_arch_irq_restore(saved);
    if ((RCU_ADDCTL & CK48M_LIVE) != CK48M_LIVE || !accessible())
        return NX_ERROR_IO;
    if ((TRNG_STAT & (TRNG_STAT_CEIF | TRNG_STAT_SEIF)) != 0U ||
        (TRNG_CTL & (TRNG_CTL_TRNGEN | TRNG_CTL_TRNGIE)))
        return NX_ERROR_IO;
    /* DRDY clears on a DATA read; disabling the generator does not prove that
     * a retained word belongs to this enable cycle. */
    if (TRNG_STAT & TRNG_STAT_DRDY) {
        (void)trng_get_true_random_data();
        nx_arch_dsb();
        if (TRNG_STAT & (TRNG_STAT_DRDY | TRNG_STAT_SEIF | TRNG_STAT_CEIF))
            return NX_ERROR_IO;
    }
    state->generator = true;
    trng_enable();
    nx_arch_dsb();
    if (!(TRNG_CTL & TRNG_CTL_TRNGEN))
        return NX_ERROR_IO;
    state->running = true;
    state->primed = false;
    state->faulted = false;
    return NX_SUCCESS;
}

/** \brief Check the selected clock and generator again on both sides of the
 * data read. */
static bool healthy_clock(void) {
    return nx_gd32_system_ready() && accessible() && !foreign_irq() &&
           (RCU_ADDCTL & CK48M_LIVE) == CK48M_LIVE &&
           (TRNG_CTL & (TRNG_CTL_TRNGEN | TRNG_CTL_TRNGIE)) == TRNG_CTL_TRNGEN;
}

/** \brief The SPL DATA read consumes one DRDY event; publish only after all
 * checks. */
static nx_result_t read_word(void* context, uint32_t* out) {
    nx_gd32_entropy_state_t* state = context;
    if (!nx_io_dispatch_span(state, sizeof(*state),
                             _Alignof(nx_gd32_entropy_state_t)) ||
        !nx_io_dispatch_span(out, sizeof(*out), _Alignof(uint32_t)) ||
        nx_io_dispatch_overlap(out, sizeof(*out), state, sizeof(*state)) ||
        nx_io_dispatch_overlap(out, sizeof(*out), (const void*)TRNG_BASE,
                               0x400U) ||
        nx_io_dispatch_overlap(out, sizeof(*out), (const void*)RCU_BASE,
                               0x400U))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state->running)
        return NX_ERROR_STATE;
    if (state->faulted)
        return NX_ERROR_IO;
    if (!healthy_clock()) {
        state->faulted = TRNG_REQUIRES_STOP;
        return NX_ERROR_STATE;
    }
    uint32_t status = TRNG_STAT;
    if (status & TRNG_ERRORS) {
        state->faulted = (uint8_t)(status & TRNG_ERRORS);
        return NX_ERROR_IO;
    }
    if (!(status & TRNG_STAT_DRDY))
        return NX_ERROR_BUSY;
    uint32_t word = trng_get_true_random_data();
    nx_arch_dsb();
    if (!healthy_clock()) {
        state->faulted = TRNG_REQUIRES_STOP;
        return NX_ERROR_STATE;
    }
    status = TRNG_STAT;
    if (status & TRNG_ERRORS) {
        state->faulted = (uint8_t)(status & TRNG_ERRORS);
        return NX_ERROR_IO;
    }
    if (state->primed && word == state->previous) {
        state->faulted = TRNG_REQUIRES_STOP;
        return NX_ERROR_IO;
    }
    state->previous = word;
    if (!state->primed) {
        state->primed = true;
        return NX_ERROR_BUSY;
    }
    *out = word;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_trng_recover(const nx_entropy_port_t* port) {
    if (!nx_io_dispatch_span(port, sizeof(*port),
                             _Alignof(nx_entropy_port_t)) ||
        !nx_io_dispatch_span(port->context, sizeof(nx_gd32_entropy_state_t),
                             _Alignof(nx_gd32_entropy_state_t)))
        return NX_ERROR_INVALID;
    if (port->ops != &nx_gd32_entropy_ops)
        return NX_ERROR_UNSUPPORTED;
    if (!task())
        return NX_ERROR_CONTEXT;
    nx_gd32_entropy_state_t* state = port->context;
    if (!state->running || !state->faulted ||
        state->faulted == TRNG_REQUIRES_STOP || !healthy_clock())
        return NX_ERROR_STATE;
    uint32_t status = TRNG_STAT;
    state->faulted |= (uint8_t)(status & TRNG_ERRORS);
    /* The admitted sources are fixed IRC16M HCLK and stable IRC48M CK48M.
     * CECS is the hardware frequency monitor (< HCLK/16). */
    if (status & TRNG_STAT_CECS)
        return NX_ERROR_BUSY;
    bool seed = (state->faulted & (TRNG_STAT_SECS | TRNG_STAT_SEIF)) != 0U;
    uint32_t latched = status & (TRNG_STAT_SEIF | TRNG_STAT_CEIF);
    if (latched) {
        nx_gd32_trng_ack(latched);
        nx_arch_dsb();
    }
    if (seed) {
        trng_disable();
        nx_arch_dsb();
        if (TRNG_CTL & TRNG_CTL_TRNGEN)
            goto failed;
    }
    if (TRNG_STAT & TRNG_STAT_DRDY) {
        (void)trng_get_true_random_data();
        nx_arch_dsb();
        if (seed && (TRNG_STAT & TRNG_STAT_DRDY))
            goto failed;
    }
    if (seed) {
        state->primed = false;
        state->previous = 0U;
        trng_enable();
        nx_arch_dsb();
    }
    if (!healthy_clock())
        goto failed;
    status = TRNG_STAT & TRNG_ERRORS;
    state->faulted = (uint8_t)status;
    return status ? NX_ERROR_IO : NX_SUCCESS;
failed:
    state->faulted = TRNG_REQUIRES_STOP;
    return NX_ERROR_IO;
}

nx_result_t nx_gd32_entropy_close(nx_gd32_entropy_state_t* state) {
    if (!nx_io_dispatch_span(state, sizeof(*state),
                             _Alignof(nx_gd32_entropy_state_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    state->running = false;
    if (state->generator) {
        if (!accessible())
            return NX_ERROR_IO;
        if (TRNG_CTL & TRNG_CTL_TRNGIE)
            return NX_ERROR_BUSY;
        const uint32_t latched = TRNG_STAT & (TRNG_STAT_SEIF | TRNG_STAT_CEIF);
        if (latched)
            nx_gd32_trng_ack(latched);
        trng_disable();
        nx_arch_dsb();
        if ((TRNG_CTL & TRNG_CTL_TRNGEN) ||
            (TRNG_STAT & (TRNG_STAT_SEIF | TRNG_STAT_CEIF)))
            return NX_ERROR_IO;
        state->generator = false;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    if (state->mux) {
        if (shared_clock_active())
            result = NX_ERROR_BUSY;
        else {
            rcu_ck48m_clock_config(RCU_CK48MSRC_PLL48M);
            nx_arch_dsb();
            if (RCU_ADDCTL & RCU_ADDCTL_CK48MSEL)
                result = NX_ERROR_IO;
            else
                state->mux = false;
        }
    }
    if (result == NX_SUCCESS && state->oscillator) {
        if (owns_oscillator_elsewhere() ||
            ((RCU_ADDCTL & RCU_ADDCTL_CK48MSEL) && shared_clock_active()))
            result = NX_ERROR_BUSY;
        else {
            rcu_osci_off(RCU_IRC48M);
            nx_arch_dsb();
            if (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN)
                result = NX_ERROR_IO;
            else {
                if (state->clear_ready_event &&
                    (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF)) {
                    rcu_interrupt_flag_clear(RCU_INT_FLAG_IRC48MSTB_CLR);
                    nx_arch_dsb();
                    if (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF)
                        result = NX_ERROR_IO;
                }
                if (result == NX_SUCCESS)
                    state->oscillator = false;
            }
        }
    }
    if (result == NX_SUCCESS && state->gate) {
        rcu_periph_clock_disable(RCU_TRNG);
        nx_arch_dsb();
        if (RCU_AHB2EN & RCU_AHB2EN_TRNGEN)
            result = NX_ERROR_IO;
        else
            state->gate = false;
    }
    nx_arch_irq_restore(saved);
    if (result == NX_SUCCESS) {
        state->previous = 0U;
        state->primed = false;
        state->faulted = false;
    }
    return result;
}

const nx_entropy_ops_t nx_gd32_entropy_ops = {.try_read = read_word};
