/**
 * \file            ctc.c
 * \brief           Bounded, polled IRC48M automatic trim from retained LXTAL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_ctc.h"
#if defined(GD32F403)
#include "gd32f403_ctc.h"
#include "gd32f403_rcu.h"
#include "system.h"
#define system_ready nx_gd403_system_ready
#elif defined(GD32F470)
#include "gd32f4xx_ctc.h"
#include "gd32f4xx_provider.h"
#define system_ready nx_gd32_system_ready
#else
#error "No reviewed CTC integration for this device"
#endif

/* F403 RM ch.6 and F4xx RM ch.5. CK_REF = 32768/32 = 1024 Hz.
 * N-1 = 46874. At CKLIM=28
 * CKOK is the hardware in-band comparison; CKWARN and ERR take precedence. */
#define RELOAD (UINT32_C(48000000) / UINT32_C(1024) - UINT32_C(1))
/* 46875 counts times half the typical 0.12% trim step = 28.125. */
#define BASE_LIMIT UINT32_C(28)
#define CTC_PLAN                                                               \
    (RELOAD | (BASE_LIMIT << 16U) | CTC_REFSOURCE_LXTAL |                      \
     CTC_REFSOURCE_PSC_DIV32)
#define CTC_FIELDS                                                             \
    (CTC_CTL1_RLVALUE | CTC_CTL1_CKLIM | CTC_CTL1_REFPSC | CTC_CTL1_REFSEL |   \
     CTC_CTL1_REFPOL)
#define FLAGS                                                                  \
    (CTC_STAT_CKOKIF | CTC_STAT_CKWARNIF | CTC_STAT_ERRIF | CTC_STAT_EREFIF)
#define ERRORS                                                                 \
    (CTC_STAT_ERRIF | CTC_STAT_CKERR | CTC_STAT_REFMISS | CTC_STAT_TRIMERR)
#define SERVICE (CTC_CTL0_CNTEN | CTC_CTL0_AUTOTRIM)
#define INTERRUPTS                                                             \
    (CTC_CTL0_CKOKIE | CTC_CTL0_CKWARNIE | CTC_CTL0_ERRIE | CTC_CTL0_EREFIE)
#define IRC_BITS (RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_IRC48MSTB)

enum ctc_step { IDLE, GATE, OSCILLATOR, CONFIGURED, RUNNING };
static enum ctc_step s_step;
static uint32_t s_ctl1, s_trim;

static bool thread(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool lxtal(void) {
    return (RCU_BDCTL &
            (RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB | RCU_BDCTL_LXTALBPS)) ==
           (RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB);
}

static bool foreign_clock(void) {
    return (RCU_ADDCTL & RCU_ADDCTL_CK48MSEL) != 0U ||
           (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIE) != 0U ||
#if defined(GD32F403)
           (RCU_AHBEN & (RCU_AHBEN_USBFSEN | RCU_AHBEN_SDIOEN)) != 0U ||
#else
           (RCU_AHB2EN & (RCU_AHB2EN_TRNGEN | RCU_AHB2EN_USBFSEN)) != 0U ||
           (RCU_AHB1EN & RCU_AHB1EN_USBHSEN) != 0U ||
           (RCU_APB2EN & RCU_APB2EN_SDIOEN) != 0U ||
#endif
           NVIC_GetEnableIRQ(RCU_CTC_IRQn) ||
           NVIC_GetPendingIRQ(RCU_CTC_IRQn) || NVIC_GetActive(RCU_CTC_IRQn);
}

static bool acknowledge(volatile uint32_t* reg, uint32_t mask,
                        uint32_t expected) {
    for (unsigned i = 0U; i < 4096U; ++i) {
        nx_arch_dsb();
        if ((*reg & mask) == expected)
            return true;
    }
    return false;
}

static bool live(void) {
    return s_step == RUNNING && system_ready() && lxtal() &&
           (RCU_ADDCTL & IRC_BITS) == IRC_BITS &&
           (RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) != 0U &&
           (RCU_ADDAPB1RST & RCU_ADDAPB1RST_CTCRST) == 0U &&
           (CTC_CTL1 & CTC_FIELDS) == CTC_PLAN &&
           (CTC_CTL0 & (SERVICE | INTERRUPTS)) == SERVICE;
}

nx_result_t nx_gd32_ctc_stop(void) {
    if (!thread())
        return NX_ERROR_CONTEXT;
    if (s_step == IDLE)
        return NX_SUCCESS;
    if (s_step >= OSCILLATOR && foreign_clock())
        return NX_ERROR_BUSY;
    if (s_step >= CONFIGURED) {
        if ((RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) == 0U ||
            (RCU_ADDAPB1RST & RCU_ADDAPB1RST_CTCRST) != 0U)
            return NX_ERROR_IO;
        CTC_CTL0 &= ~(uint32_t)SERVICE;
        if (!acknowledge(&CTC_CTL0, SERVICE, 0U))
            return NX_ERROR_IO;
        CTC_CTL1 = (CTC_CTL1 & ~(uint32_t)CTC_FIELDS) | s_ctl1;
        CTC_CTL0 = (CTC_CTL0 & ~(uint32_t)CTC_CTL0_TRIMVALUE) | s_trim;
        CTC_INTC = FLAGS;
        if (!acknowledge(&CTC_CTL1, CTC_FIELDS, s_ctl1) ||
            !acknowledge(&CTC_CTL0, CTC_CTL0_TRIMVALUE, s_trim) ||
            !acknowledge(&CTC_STAT, FLAGS | ERRORS, 0U))
            return NX_ERROR_IO;
        s_step = OSCILLATOR;
    }
    if (s_step == OSCILLATOR) {
        RCU_ADDCTL &= ~(uint32_t)RCU_ADDCTL_IRC48MEN;
        if (!acknowledge(&RCU_ADDCTL, IRC_BITS, 0U))
            return NX_ERROR_IO;
        s_step = GATE;
    }
    RCU_ADDAPB1EN &= ~(uint32_t)RCU_ADDAPB1EN_CTCEN;
    if (!acknowledge(&RCU_ADDAPB1EN, RCU_ADDAPB1EN_CTCEN, 0U))
        return NX_ERROR_IO;
    s_step = IDLE;
    return NX_SUCCESS;
}

nx_platform_start_result_t nx_gd32_ctc_start(void) {
    nx_platform_start_result_t result = {NX_ERROR_BUSY, NX_SUCCESS, 0U};
    if (!thread()) {
        result.primary = NX_ERROR_CONTEXT;
        return result;
    }
    if (s_step != IDLE) {
        result.remaining_effects = 1U;
        return result;
    }
    if (!system_ready() || !lxtal()) {
        result.primary = NX_ERROR_STATE;
        return result;
    }
    if (foreign_clock() || (RCU_ADDCTL & IRC_BITS) != 0U ||
        (RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) != 0U ||
        (RCU_ADDAPB1RST & RCU_ADDAPB1RST_CTCRST) != 0U)
        return result;
    s_step = GATE;
    RCU_ADDAPB1EN |= RCU_ADDAPB1EN_CTCEN;
    result.primary = NX_ERROR_IO;
    if (!acknowledge(&RCU_ADDAPB1EN, RCU_ADDAPB1EN_CTCEN, RCU_ADDAPB1EN_CTCEN))
        goto rollback;
    if ((CTC_CTL0 & (SERVICE | INTERRUPTS)) || (CTC_STAT & (FLAGS | ERRORS))) {
        result.primary = NX_ERROR_BUSY;
        goto rollback;
    }
    s_ctl1 = CTC_CTL1 & CTC_FIELDS;
    s_trim = CTC_CTL0 & CTC_CTL0_TRIMVALUE;
    s_step = OSCILLATOR;
    RCU_ADDCTL |= RCU_ADDCTL_IRC48MEN;
    if (!acknowledge(&RCU_ADDCTL, IRC_BITS, IRC_BITS)) {
        result.primary = NX_ERROR_TIMEOUT;
        goto rollback;
    }
    s_step = CONFIGURED;
    CTC_CTL1 = (CTC_CTL1 & ~(uint32_t)CTC_FIELDS) | CTC_PLAN;
    if (!acknowledge(&CTC_CTL1, CTC_FIELDS, CTC_PLAN))
        goto rollback;
    CTC_CTL0 |= SERVICE;
    s_step = RUNNING;
    nx_arch_dsb();
    if (!live())
        goto rollback;
    result.primary = NX_SUCCESS;
    return result;
rollback:
    result.cleanup = nx_gd32_ctc_stop();
    result.remaining_effects = s_step == IDLE ? 0U : 1U;
    return result;
}

nx_result_t nx_gd32_ctc_capture(nx_time_us_t deadline,
                                nx_gd32_ctc_capture_t* sample) {
    if (!sample || deadline == UINT64_MAX)
        return NX_ERROR_INVALID;
    if (!thread())
        return NX_ERROR_CONTEXT;
    if (!live())
        return NX_ERROR_STATE;
    if (foreign_clock())
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    /* Discard all previous periods before waiting for a fresh external sync.
     * Never interpret the local expected-reference flag as a capture. */
    CTC_INTC = FLAGS;
    if (!acknowledge(&CTC_STAT, FLAGS | ERRORS, 0U))
        return NX_ERROR_IO;
    for (uint32_t i = 0U; i < UINT32_C(65536); ++i) {
        nx_arch_dsb();
        if (!live())
            return NX_ERROR_STATE;
        if (foreign_clock())
            return NX_ERROR_BUSY;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        const uint32_t stat = CTC_STAT;
        if (stat & (ERRORS | CTC_STAT_CKWARNIF))
            return NX_ERROR_IO;
        if (stat & CTC_STAT_CKOKIF) {
            nx_gd32_ctc_capture_t observed = {
                .capture_cycles = (uint16_t)((stat & CTC_STAT_REFCAP) >> 16U),
                .trim = (uint8_t)((CTC_CTL0 & CTC_CTL0_TRIMVALUE) >> 8U),
                .counting_up = (stat & CTC_STAT_REFDIR) == 0U};
            nx_arch_dsb();
            const uint32_t after = CTC_STAT;
            if ((after & (ERRORS | CTC_STAT_CKWARNIF)) ||
                observed.capture_cycles >= 3U * BASE_LIMIT)
                return NX_ERROR_IO;
            if (((after ^ stat) &
                 (CTC_STAT_CKOKIF | CTC_STAT_REFCAP | CTC_STAT_REFDIR)) != 0U)
                continue;
            if (!live())
                return NX_ERROR_STATE;
            if (foreign_clock())
                return NX_ERROR_BUSY;
            if (nx_deadline_expired(deadline, nx_time_now_us()))
                return NX_ERROR_TIMEOUT;
            *sample = observed;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}
