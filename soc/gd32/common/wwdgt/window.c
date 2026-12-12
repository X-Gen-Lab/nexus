/**
 * \file window.c
 * \brief GD32 window watchdog on the selected fixed APB1 clock
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "window.h"
#include "nexus/arch/arch.h"
#if defined(GD32F470)
#include "gd32f4xx_dbg.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_wwdgt.h"
#define DBG_REG      DBG_CTL1
#define DBG_MASK     DBG_CTL1_WWDGT_HOLD
#define IRC_READY    (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB)
#define TICK_US      256U
#define SYSTEM_READY nx_gd32_system_ready
#elif defined(GD32F403)
#include "gd32f403_dbg.h"
#include "gd32f403_rcu.h"
#include "gd32f403_wwdgt.h"
#include "system.h"
#define DBG_REG      DBG_CTL0
#define DBG_MASK     DBG_CTL0_WWDGT_HOLD
#define IRC_READY    (RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB)
#define TICK_US      512U
#define SYSTEM_READY nx_gd403_system_ready
#else
#error Review WWDGT register, clock and debug semantics for this family
#endif
#if defined(NX_GD_WWDGT_WARNING)
#include "nexus/soc/gd32_wwdgt_warning.h"
static nx_gd_window_t* irq_owner;
void WWDGT_IRQHandler(void);
#endif

enum {
    GATE = 1U,
    READY = 2U,
    CONFIGURED = 4U,
    DEBUG_OWNED = 8U,
    ACTIVATED = 16U,
    VERIFIED = 32U
};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool storage(const void* p, size_t size, size_t align) {
    uintptr_t a = (uintptr_t)p;
    return a && a % align == 0U && size <= UINTPTR_MAX - a &&
           !(a < 0x60000000U && a + size > 0x40000000U) &&
           !(a < 0xf0000000U && a + size > 0xe0000000U);
}
static bool owner_ok(const nx_gd_window_t* p) {
    return storage(p, sizeof(*p), _Alignof(nx_gd_window_t));
}
static bool distinct(const nx_gd_window_t* p, const void* out, size_t bytes,
                     size_t align) {
    return owner_ok(p) && storage(out, bytes, align) &&
           ((uintptr_t)p + sizeof(*p) <= (uintptr_t)out ||
            (uintptr_t)out + bytes <= (uintptr_t)p);
}
static bool gate(void) {
    return (RCU_APB1EN & RCU_APB1EN_WWDGTEN) != 0U;
}
static bool accessible(void) {
    return gate() && !(RCU_APB1RST & RCU_APB1RST_WWDGTRST);
}
static bool clock_ok(void) {
    return SYSTEM_READY() && (RCU_CTL & IRC_READY) == IRC_READY &&
           !(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC |
                         RCU_CFG0_APB1PSC));
}
static bool irq_idle(void) {
    return !NVIC_GetEnableIRQ(WWDGT_IRQn) && !NVIC_GetPendingIRQ(WWDGT_IRQn) &&
           !NVIC_GetActive(WWDGT_IRQn);
}
static bool irq_owned(const nx_gd_window_t* p) {
#if defined(NX_GD_WWDGT_WARNING)
    return irq_owner == p && NVIC_GetEnableIRQ(WWDGT_IRQn) &&
           NVIC_GetPriority(WWDGT_IRQn) == p->priority;
#else
    (void)p;
    return irq_idle();
#endif
}
static bool seen_running(const nx_gd_window_t* p) {
    return (p->effects & ACTIVATED) || ((p->effects & GATE) && accessible() &&
                                        (WWDGT_CTL & WWDGT_CTL_WDGTEN));
}
static nx_watchdog_state_t observed(const nx_gd_window_t* p) {
    bool active = seen_running(p);
    return (nx_watchdog_state_t){.enabled = active,
                                 .irreversible = active,
                                 .debug_freeze = (DBG_REG & DBG_MASK) != 0U};
}
static void debug_write(bool value) {
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    if (value)
        DBG_REG |= DBG_MASK;
    else
        DBG_REG &= ~(uint32_t)DBG_MASK;
    nx_arch_dsb();
    nx_arch_irq_restore(lock);
}
nx_result_t nx_gd_window_admit(const nx_gd_window_t* p, uint32_t ticks) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!owner_ok(p) || ticks == 0U || ticks > 62U)
        return NX_ERROR_INVALID;
    return p->effects || gate() || (RCU_APB1RST & RCU_APB1RST_WWDGTRST) ||
                   !irq_idle()
               ? NX_ERROR_BUSY
               : NX_SUCCESS;
}
nx_result_t nx_gd_window_prepare(nx_gd_window_t* p, uint32_t ticks) {
    nx_result_t rc = nx_gd_window_admit(p, ticks);
    if (rc != NX_SUCCESS)
        return rc;
    if (!clock_ok())
        return NX_ERROR_STATE;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    if (gate() || (RCU_APB1RST & RCU_APB1RST_WWDGTRST) || !irq_idle()) {
        nx_arch_irq_restore(lock);
        return NX_ERROR_BUSY;
    }
    p->effects = GATE;
    rcu_periph_clock_enable(RCU_WWDGT);
    nx_arch_dsb();
    nx_arch_irq_restore(lock);
    if (!accessible())
        return NX_ERROR_IO;
    if (WWDGT_CTL & WWDGT_CTL_WDGTEN) {
        p->effects |= ACTIVATED;
        return NX_ERROR_BUSY;
    }
    if (WWDGT_CFG != 0x7fU || WWDGT_CTL != 0x7fU || WWDGT_STAT != 0U)
        return NX_ERROR_BUSY;
    p->ticks = (uint8_t)ticks;
    p->effects |= READY;
    return NX_SUCCESS;
}
#if defined(NX_GD_WWDGT_WARNING)
nx_result_t nx_gd_window_prepare_warning(nx_gd_window_t* p, uint32_t ticks,
                                         uint32_t priority) {
    if (priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    nx_result_t rc = nx_gd_window_prepare(p, ticks);
    if (rc == NX_SUCCESS)
        p->priority = (uint8_t)priority;
    return rc;
}
#endif
nx_result_t nx_gd_window_close(nx_gd_window_t* p) {
    if (!owner_ok(p))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->effects)
        return NX_SUCCESS;
    if ((p->effects & READY) && !(p->effects & ACTIVATED) && !accessible())
        return NX_ERROR_IO;
    if (seen_running(p)) {
        p->effects |= ACTIVATED;
        return NX_ERROR_STATE;
    }
    if (!irq_idle())
        return NX_ERROR_BUSY;
    if (p->effects & CONFIGURED) {
        if (!accessible())
            return NX_ERROR_IO;
        wwdgt_config(0x7fU, 0x7fU, 0U);
        nx_arch_dsb();
        if (!accessible() || WWDGT_CTL != 0x7fU || WWDGT_CFG != 0x7fU)
            return NX_ERROR_IO;
        p->effects &= (uint8_t)~CONFIGURED;
    }
    if (p->effects & DEBUG_OWNED) {
        debug_write(p->saved_debug);
        if (((DBG_REG & DBG_MASK) != 0U) != p->saved_debug)
            return NX_ERROR_IO;
        p->effects &= (uint8_t)~DEBUG_OWNED;
    }
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    rcu_periph_clock_disable(RCU_WWDGT);
    nx_arch_dsb();
    nx_arch_irq_restore(lock);
    if (gate())
        return NX_ERROR_IO;
    *p = (nx_gd_window_t){0};
    return NX_SUCCESS;
}
static bool select_window(nx_gd_window_t* p, uint32_t us) {
    for (uint32_t shift = 0; shift < 4U; ++shift) {
        uint32_t tick = TICK_US << shift;
        uint32_t count = 1U + (us - 1U) / tick;
        if (count <= 64U && count >= p->ticks + 2U) {
            p->reload = (uint8_t)(63U + count);
            p->configuration =
                (uint16_t)((shift << 7U) | (p->reload - p->ticks + 1U));
            return true;
        }
    }
    return false;
}
static nx_result_t enable(void* ctx, uint32_t us, bool freeze,
                          nx_watchdog_state_t* out) {
    nx_gd_window_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!distinct(p, out, sizeof(*out), _Alignof(nx_watchdog_state_t)))
        return NX_ERROR_INVALID;
    *out = observed(p);
    if (p->effects != (GATE | READY) || seen_running(p))
        return NX_ERROR_STATE;
    if (!us || !select_window(p, us))
        return NX_ERROR_INVALID;
    if (!clock_ok() || !accessible() || !irq_idle() || WWDGT_CTL != 0x7fU ||
        WWDGT_CFG != 0x7fU || WWDGT_STAT != 0U)
        return NX_ERROR_STATE;
    p->saved_debug = (DBG_REG & DBG_MASK) != 0U;
    if (p->saved_debug != freeze) {
        p->effects |= DEBUG_OWNED;
        debug_write(freeze);
    }
    *out = observed(p);
    if (((DBG_REG & DBG_MASK) != 0U) != freeze || !clock_ok() || !accessible())
        return NX_ERROR_IO;
    const uint16_t wide =
        (uint16_t)((p->configuration & WWDGT_CFG_PSC) | 0x7fU);
    p->effects |= CONFIGURED;
    wwdgt_config(p->reload, 0x7fU, p->configuration & WWDGT_CFG_PSC);
    nx_arch_dsb();
    if (!accessible() || !clock_ok() || WWDGT_CTL != p->reload ||
        WWDGT_CFG != wide || !irq_idle())
        return NX_ERROR_IO;
    p->effects |= ACTIVATED;
    wwdgt_enable();
    nx_arch_dsb();
    *out = observed(p);
    if (!accessible() || !clock_ok() || !(WWDGT_CTL & WWDGT_CTL_WDGTEN))
        return NX_ERROR_IO;
    /* Only CFG narrows the window. wwdgt_config would also refresh CNT. */
    WWDGT_CFG = p->configuration;
    nx_arch_dsb();
    if (!accessible() || !clock_ok() || WWDGT_CFG != p->configuration ||
        !(WWDGT_CTL & WWDGT_CTL_WDGTEN))
        return NX_ERROR_IO;
#if defined(NX_GD_WWDGT_WARNING)
    if (!irq_idle())
        return NX_ERROR_IO;
    irq_owner = p;
    NVIC_SetPriority(WWDGT_IRQn, p->priority);
    nx_arch_dsb();
    if (NVIC_GetPriority(WWDGT_IRQn) != p->priority || !accessible())
        return NX_ERROR_IO;
    NVIC_EnableIRQ(WWDGT_IRQn);
    nx_arch_dsb();
    if (!NVIC_GetEnableIRQ(WWDGT_IRQn) || !accessible())
        return NX_ERROR_IO;
    p->configuration |= WWDGT_CFG_EWIE;
    wwdgt_interrupt_enable();
    nx_arch_dsb();
    if (!accessible() || !clock_ok() || WWDGT_CFG != p->configuration ||
        !irq_owned(p) || !(WWDGT_CTL & WWDGT_CTL_WDGTEN))
        return NX_ERROR_IO;
#endif
    p->effects |= VERIFIED;
    return NX_SUCCESS;
}
static nx_result_t feed(void* ctx) {
    nx_gd_window_t* p = ctx;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!owner_ok(p))
        return NX_ERROR_INVALID;
    nx_result_t rc = NX_ERROR_STATE;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    if ((p->effects & VERIFIED) && clock_ok() && accessible() && irq_owned(p) &&
        WWDGT_CFG == p->configuration) {
        uint32_t ctl = WWDGT_CTL, count = ctl & WWDGT_CTL_CNT;
        if ((ctl & WWDGT_CTL_WDGTEN) && count > 0x40U) {
            rc = NX_ERROR_BUSY;
            if (count < (p->configuration & WWDGT_CFG_WIN)) {
                wwdgt_counter_update(p->reload);
                nx_arch_dsb();
                rc = NX_ERROR_IO;
                if (accessible() && clock_ok()) {
                    const uint32_t after = WWDGT_CTL;
                    const uint32_t value = after & WWDGT_CTL_CNT;
                    /* One tick may elapse between a valid reload and readback.
                     * A dropped write cannot establish forward progress. */
                    if ((after & WWDGT_CTL_WDGTEN) && value > count &&
                        value <= p->reload && value + 1U >= p->reload &&
                        WWDGT_CFG == p->configuration && accessible() &&
                        irq_owned(p))
                        rc = NX_SUCCESS;
                }
            }
        }
    }
    nx_arch_irq_restore(lock);
    return rc;
}
static nx_result_t state(const void* ctx, nx_watchdog_state_t* out) {
    const nx_gd_window_t* p = ctx;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!distinct(p, out, sizeof(*out), _Alignof(nx_watchdog_state_t)))
        return NX_ERROR_INVALID;
    if (!p->effects)
        return NX_ERROR_STATE;
    if (!(p->effects & ACTIVATED) && !accessible())
        return NX_ERROR_IO;
    *out = observed(p);
    return out->enabled ? NX_ERROR_UNSUPPORTED : NX_SUCCESS;
}
const nx_watchdog_ops_t nx_gd_window_ops = {enable, feed, state};
#if defined(NX_GD_WWDGT_WARNING)
void WWDGT_IRQHandler(void) {
    nx_gd_window_t* p = irq_owner;
    if (!p || !accessible() || !clock_ok()) {
        NVIC_DisableIRQ(WWDGT_IRQn);
        return;
    }
    if ((WWDGT_CFG & WWDGT_CFG_EWIE) && wwdgt_flag_get() != RESET) {
        p->warning = true;
        wwdgt_flag_clear();
        nx_arch_dsb();
        if (!accessible() || wwdgt_flag_get() != RESET)
            NVIC_DisableIRQ(WWDGT_IRQn);
    }
}
nx_result_t nx_gd32_wwdgt_warning_take(const nx_watchdog_port_t* face,
                                       bool* out) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!storage(face, sizeof(*face), _Alignof(nx_watchdog_port_t)) ||
        face->ops != &nx_gd_window_ops ||
        !distinct(face->context, out, sizeof(*out), _Alignof(bool)) ||
        ((uintptr_t)out < (uintptr_t)face + sizeof(*face) &&
         (uintptr_t)out + sizeof(*out) > (uintptr_t)face) ||
        ((uintptr_t)out < (uintptr_t)face->ops + sizeof(*face->ops) &&
         (uintptr_t)out + sizeof(*out) > (uintptr_t)face->ops))
        return NX_ERROR_INVALID;
    nx_gd_window_t* p = face->context;
    if (irq_owner != p || !(p->effects & VERIFIED))
        return NX_ERROR_STATE;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    if (!accessible() || !clock_ok() || !irq_owned(p) ||
        WWDGT_CFG != p->configuration || !(WWDGT_CTL & WWDGT_CTL_WDGTEN)) {
        nx_arch_irq_restore(lock);
        return NX_ERROR_STATE;
    }
    *out = p->warning;
    p->warning = false;
    nx_arch_irq_restore(lock);
    return NX_SUCCESS;
}
#endif
