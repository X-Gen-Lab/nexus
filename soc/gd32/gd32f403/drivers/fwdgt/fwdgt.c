/**
 * \file            fwdgt.c
 * \brief           Irreversible F403 FWDGT and clock-bounded reload spacing
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/fwdgt/fwdgt.h"
#include "dispatch_checks.h"
#include "gd32f403_dbg.h"
#include "gd32f403_fmc.h"
#include "gd32f403_fwdgt.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"
#include "system.h"

enum {
    PREPARED = 1U,
    IRC_OWNED = 2U,
    DEBUG_OWNED = 4U,
    DEBUG_SAVED = 8U,
    STARTED = 16U,
    PROGRAMMED = 32U,
    GUARD_TICKS = 512U,
    START_LIMIT_TICKS = 4000U,
    POLL_LIMIT = 4096U,
    NOMINAL_MIN_US = 10000U,
    NOMINAL_MAX_US = 26208025U
};
#define SOFTWARE_OPTION ((uint32_t)OB_FWDGT_SW << 2U)
#define IRC_MASK        (RCU_RSTSCK_IRC40KEN | RCU_RSTSCK_IRC40KSTB)
#define FACTORY_TRIM    (0x10U << 3U)

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool output_valid(const nx_gd403_fwdgt_t* owner,
                         const nx_watchdog_state_t* out) {
    return owner != NULL && (owner->effects & PREPARED) != 0U &&
           nx_io_dispatch_span(out, sizeof(*out),
                               _Alignof(nx_watchdog_state_t)) &&
           !nx_io_dispatch_overlap(out, sizeof(*out), owner, sizeof(*owner)) &&
           !nx_io_dispatch_overlap(out, sizeof(*out),
                                   (const void*)(uintptr_t)0x40000000U,
                                   0x20000000U) &&
           !nx_io_dispatch_overlap(out, sizeof(*out),
                                   (const void*)(uintptr_t)0xe0000000U,
                                   0x00100000U);
}

static bool clock_ready(void) {
    return (RCU_RSTSCK & IRC_MASK) == IRC_MASK;
}

static bool factory_trim(void) {
    return (RCU_CTL & RCU_CTL_IRC8MADJ) == FACTORY_TRIM;
}

static bool programmed(const nx_gd403_fwdgt_t* owner) {
    return (owner->effects & PROGRAMMED) != 0U && clock_ready() &&
           FWDGT_STAT == 0U && FWDGT_PSC == owner->prescaler &&
           FWDGT_RLD == owner->reload;
}

static nx_watchdog_state_t observed(const nx_gd403_fwdgt_t* owner,
                                    uint32_t options) {
    const bool active = (owner->effects & STARTED) != 0U ||
                        (options & (FMC_OBSTAT_OBERR | SOFTWARE_OPTION)) == 0U;
    nx_watchdog_state_t state = {
        .enabled = active,
        .irreversible = active,
        .debug_freeze = (DBG_CTL0 & DBG_CTL0_FWDGT_HOLD) != 0U,
    };
    if (programmed(owner)) {
        /* UM3.3 Table14-1: RLD * divider + 1 clocks. Allow one full
         * prescaled count on either side for unknown prescaler phase. */
        const uint32_t divisor = 4U << owner->prescaler;
        const uint32_t clocks = owner->reload * divisor + 1U;
        state.minimum_timeout_us = ((clocks - divisor) * 50U) / 3U;
        state.maximum_timeout_us = (clocks + divisor) * 50U;
    }
    return state;
}

static nx_result_t snapshot(const nx_gd403_fwdgt_t* owner, uint32_t options,
                            nx_watchdog_state_t* out) {
    const bool invalid = (options & FMC_OBSTAT_OBERR) != 0U;
    if (!invalid || (owner->effects & STARTED) != 0U)
        *out = observed(owner, options);
    return invalid ? NX_ERROR_IO : NX_SUCCESS;
}

static void update_bits(volatile uint32_t* reg, uint32_t mask, uint32_t bits) {
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    *reg = (*reg & ~mask) | (bits & mask);
    nx_arch_dsb();
    nx_arch_irq_restore(irq);
}

static bool select_irc(bool enable) {
    const uint32_t selected = enable ? RCU_RSTSCK_IRC40KEN : 0U;
    update_bits(&RCU_RSTSCK, RCU_RSTSCK_IRC40KEN | RCU_RSTSCK_RSTFC, selected);
    return (RCU_RSTSCK & RCU_RSTSCK_IRC40KEN) == selected;
}

static bool select_debug(bool freeze) {
    const uint32_t selected = freeze ? DBG_CTL0_FWDGT_HOLD : 0U;
    update_bits(&DBG_CTL0, DBG_CTL0_FWDGT_HOLD, selected);
    return (DBG_CTL0 & DBG_CTL0_FWDGT_HOLD) == selected;
}

static bool release_preparation(nx_gd403_fwdgt_t* owner) {
    if ((owner->effects & DEBUG_OWNED) != 0U) {
        if (!select_debug((owner->effects & DEBUG_SAVED) != 0U))
            return false;
        owner->effects &= (uint8_t) ~(DEBUG_OWNED | DEBUG_SAVED);
    }
    if ((owner->effects & IRC_OWNED) != 0U) {
        if (!select_irc(false))
            return false;
        owner->effects &= (uint8_t)~IRC_OWNED;
    }
    return true;
}

nx_result_t nx_gd403_fwdgt_prepare(nx_gd403_fwdgt_t* owner) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (owner == NULL)
        return NX_ERROR_INVALID;
    if (owner->effects != 0U)
        return NX_ERROR_BUSY;
    const uint32_t options = FMC_OBSTAT;
    owner->effects = PREPARED;
    if ((options & FMC_OBSTAT_OBERR) != 0U)
        return NX_ERROR_IO;
    return (options & SOFTWARE_OPTION) != 0U ? NX_SUCCESS
                                             : NX_ERROR_UNSUPPORTED;
}

nx_result_t nx_gd403_fwdgt_close(nx_gd403_fwdgt_t* owner) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (owner == NULL)
        return NX_ERROR_INVALID;
    if (owner->effects == 0U)
        return NX_SUCCESS;
    const uint32_t options = FMC_OBSTAT;
    if ((owner->effects & STARTED) != 0U)
        return NX_ERROR_UNSUPPORTED;
    if ((options & FMC_OBSTAT_OBERR) != 0U)
        return NX_ERROR_IO;
    if ((options & SOFTWARE_OPTION) == 0U)
        return NX_ERROR_UNSUPPORTED;
    if (!release_preparation(owner))
        return NX_ERROR_IO;
    *owner = (nx_gd403_fwdgt_t){0};
    return NX_SUCCESS;
}

static bool in_budget(nx_time_us_t base, nx_time_us_t now) {
    return now != NX_DEADLINE_NEVER && now >= base &&
           now - base < START_LIMIT_TICKS;
}

static bool stabilize_irc(void) {
    const nx_time_us_t base = nx_time_now_us();
    for (uint32_t n = 0U; n < POLL_LIMIT; ++n) {
        if (!in_budget(base, nx_time_now_us()))
            break;
        if (clock_ready())
            return true;
    }
    return false;
}

static bool guard_elapsed(nx_time_us_t base, nx_time_us_t now) {
    /* DS3.5 Tables 4-17,4-18: TIMER1 <= 1.021 MHz and IRC40K >= 20 kHz.
     * 511 actual tick periods exceed 500 us even at the fastest TIMER1.
     * The extra margin is above UM3.3's seven (350 us worst-case) periods. */
    return now != NX_DEADLINE_NEVER && now >= base && now - base >= GUARD_TICKS;
}

static bool wait_for_shadow(nx_time_us_t start, uint32_t mask,
                            uint32_t minimum_ticks) {
    for (uint32_t n = 0U; n < POLL_LIMIT; ++n) {
        const nx_time_us_t now = nx_time_now_us();
        if (!in_budget(start, now) || !clock_ready() || !factory_trim())
            return false;
        if ((FWDGT_STAT & mask) == 0U && now - start >= minimum_ticks)
            return true;
    }
    return false;
}

static bool reload(nx_gd403_fwdgt_t* owner) {
    fwdgt_counter_reload();
    nx_arch_dsb();
    owner->guard_from = nx_time_now_us();
    return owner->guard_from != NX_DEADLINE_NEVER;
}

static nx_result_t enable(void* context, uint32_t timeout, bool freeze,
                          nx_watchdog_state_t* out) {
    nx_gd403_fwdgt_t* owner = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!output_valid(owner, out))
        return NX_ERROR_INVALID;
    const uint32_t options = FMC_OBSTAT;
    const nx_result_t effect = snapshot(owner, options, out);
    if (effect != NX_SUCCESS)
        return effect;
    if (out->enabled || !nx_gd403_system_ready() || !factory_trim())
        return NX_ERROR_STATE;
    if (timeout < NOMINAL_MIN_US || timeout > NOMINAL_MAX_US)
        return NX_ERROR_INVALID;
    if (owner->effects != PREPARED || FWDGT_STAT != 0U)
        return NX_ERROR_BUSY;

    const uint32_t wanted = (timeout + 24U) / 25U;
    uint32_t divisor = 4U;
    uint8_t prescaler = 0U;
    while (wanted - 1U > 4095U * divisor) {
        divisor <<= 1U;
        ++prescaler;
    }
    owner->prescaler = prescaler;
    owner->reload = (uint16_t)((wanted + divisor - 2U) / divisor);

    if ((RCU_RSTSCK & RCU_RSTSCK_IRC40KEN) == 0U) {
        owner->effects |= IRC_OWNED;
        if (!select_irc(true)) {
            (void)release_preparation(owner);
            return NX_ERROR_IO;
        }
    }
    if (!stabilize_irc() || !factory_trim()) {
        (void)release_preparation(owner);
        return NX_ERROR_IO;
    }
    if (out->debug_freeze != freeze) {
        owner->effects |= DEBUG_OWNED;
        if (out->debug_freeze)
            owner->effects |= DEBUG_SAVED;
        if (!select_debug(freeze)) {
            (void)release_preparation(owner);
            *out = observed(owner, options);
            return NX_ERROR_IO;
        }
    }

    /* The command is write-only and can take effect despite later errors.
     * SPL starts first so shadow transfers have a running IRC40K domain. */
    owner->effects |= STARTED;
    fwdgt_enable();
    nx_arch_dsb();
    const nx_time_us_t started = nx_time_now_us();
    fwdgt_write_enable();
    FWDGT_PSC = owner->prescaler;
    nx_arch_dsb();
    const bool prescaler_set = wait_for_shadow(started, FWDGT_STAT_PUD, 0U) &&
                               FWDGT_PSC == owner->prescaler;
    if (prescaler_set)
        FWDGT_RLD = owner->reload;
    fwdgt_write_disable();
    nx_arch_dsb();
    if (!prescaler_set ||
        !wait_for_shadow(started, FWDGT_STAT_RUD, GUARD_TICKS) ||
        FWDGT_STAT != 0U || FWDGT_RLD != owner->reload || !reload(owner)) {
        *out = observed(owner, options);
        return NX_ERROR_IO;
    }
    owner->effects |= PROGRAMMED;
    *out = observed(owner, options);
    return out->minimum_timeout_us != 0U && out->debug_freeze == freeze
               ? NX_SUCCESS
               : NX_ERROR_IO;
}

static nx_result_t feed(void* context) {
    nx_gd403_fwdgt_t* owner = context;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (owner == NULL || (owner->effects & PREPARED) == 0U)
        return NX_ERROR_INVALID;
    if (!programmed(owner) || !factory_trim()) {
        owner->guard_from = NX_DEADLINE_NEVER;
        return NX_ERROR_STATE;
    }
    const nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER || now < owner->guard_from) {
        owner->guard_from = now;
        return NX_ERROR_STATE;
    }
    if (!guard_elapsed(owner->guard_from, now))
        return NX_ERROR_STATE;
    return reload(owner) ? NX_SUCCESS : NX_ERROR_IO;
}

static nx_result_t state(const void* context, nx_watchdog_state_t* out) {
    const nx_gd403_fwdgt_t* owner = context;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!output_valid(owner, out))
        return NX_ERROR_INVALID;
    const uint32_t options = FMC_OBSTAT;
    const nx_result_t effect = snapshot(owner, options, out);
    if (effect != NX_SUCCESS)
        return effect;
    return out->enabled && out->minimum_timeout_us == 0U ? NX_ERROR_UNSUPPORTED
                                                         : NX_SUCCESS;
}

const nx_watchdog_ops_t nx_gd403_fwdgt_ops = {
    .enable = enable,
    .feed = feed,
    .state = state,
};
