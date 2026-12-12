/**
 * \file            debug_hold.c
 * \brief           Verified, reversible halt controls on two GD32 DBG layouts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/soc/gd32/debug_hold.h"
#include "nexus/arch/arch.h"
#if defined(GD32F403)
#include "gd32f403_dbg.h"
#define HOLD_REGISTER DBG_CTL0
#define HOLD_TIMEBASE DBG_CTL0_TIMER1_HOLD
#else
#include "gd32f4xx_dbg.h"
#define HOLD_REGISTER DBG_CTL1
#define HOLD_TIMEBASE DBG_CTL1_TIMER1_HOLD
#define HOLD_RTC      DBG_CTL1_RTC_HOLD
#endif
#ifndef NX_GD_HOLD_WRITE
#define NX_GD_HOLD_WRITE(value) (HOLD_REGISTER = (value))
#endif

/* One receipt for the optional cold diagnostic. Only the public entry points
 * access it, with local interrupts saved across the register transaction. */
static uint32_t owned;
static uint32_t prior;

static bool restore(void) {
    uint32_t value = HOLD_REGISTER;
    if ((value & owned) != prior)
        NX_GD_HOLD_WRITE((value & ~owned) | prior);
    if ((HOLD_REGISTER & owned) != prior)
        return false;
    owned = 0U;
    return true;
}

nx_result_t nx_gd32_debug_hold_begin(uint32_t sources) {
    if (sources == 0U ||
        (sources & ~(uint32_t)(NX_GD32_DEBUG_TIMEBASE | NX_GD32_DEBUG_RTC)))
        return NX_ERROR_INVALID;
    if (!nx_arch_is_privileged() || nx_arch_in_isr())
        return NX_ERROR_CONTEXT;
    uint32_t mask = (sources & NX_GD32_DEBUG_TIMEBASE) ? HOLD_TIMEBASE : 0U;
    if (sources & NX_GD32_DEBUG_RTC) {
#ifdef HOLD_RTC
        mask |= HOLD_RTC;
#else
        return NX_ERROR_UNSUPPORTED;
#endif
    }
    nx_arch_irq_state_t irq = nx_arch_irq_save();
    nx_result_t result = NX_ERROR_BUSY;
    if (owned == 0U) {
        uint32_t before = HOLD_REGISTER;
        owned = mask;
        prior = before & mask;
        if (prior != mask)
            NX_GD_HOLD_WRITE(before | mask);
        if ((HOLD_REGISTER & mask) == mask) {
            result = NX_SUCCESS;
        } else {
            (void)restore();
            result = NX_ERROR_IO;
        }
    }
    nx_arch_irq_restore(irq);
    return result;
}

nx_result_t nx_gd32_debug_hold_end(void) {
    if (!nx_arch_is_privileged() || nx_arch_in_isr())
        return NX_ERROR_CONTEXT;
    nx_arch_irq_state_t irq = nx_arch_irq_save();
    bool restored = owned == 0U || restore();
    nx_arch_irq_restore(irq);
    return restored ? NX_SUCCESS : NX_ERROR_IO;
}
