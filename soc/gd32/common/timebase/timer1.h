/**
 * \file            timer1.h
 * \brief           Monotonic TIMER1 sampling and terminal epoch withdrawal.
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_TIMEBASE_TIMER1_H
#define NEXUS_GD32_TIMEBASE_TIMER1_H

#include "nexus/arch/arch.h"
#include "nexus/core/fault.h"
#include "nexus/core/time.h"

/** \brief The selected SPL supplies TIMER1 and its run configuration.
 * \note Read the counter registers only after gate and reset admission.
 */
static inline bool nx_gd_timer1_ready(uint32_t prescaler, uint32_t reload) {
    return (RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_TIMER1RST) == 0U &&
           TIMER_CTL0(TIMER1) == TIMER_CTL0_CEN && TIMER_SMCFG(TIMER1) == 0U &&
           (TIMER_DMAINTEN(TIMER1) & TIMER_DMAINTEN_UPIE) != 0U &&
           TIMER_PSC(TIMER1) == prescaler && TIMER_CAR(TIMER1) == reload &&
           NVIC_GetEnableIRQ(TIMER1_IRQn) != 0U &&
           NVIC_GetPriority(TIMER1_IRQn) == 0U;
}

/** \brief A lost epoch invalidates outstanding deadlines even after isolation.
 */
static _Noreturn void nx_gd_timer1_park(volatile bool* live,
                                        nx_result_t reason) {
    (void)nx_arch_irq_save();
    *live = false;
    timer_interrupt_disable(TIMER1, TIMER_INT_UP);
    NVIC_DisableIRQ(TIMER1_IRQn);
    nx_arch_dsb();
    nx_arch_isb();
    nx_fault_observe(NX_FAULT_PLATFORM, reason,
                     "soc/gd32/common/timebase/timer1.h", __LINE__);
    for (;;) {
        nx_arch_dsb();
    }
}

/** \brief Reserve UINT64_MAX and refuse wraparound in every accounting path. */
static inline uint64_t nx_gd_timer1_extend(volatile bool* live, uint64_t base,
                                           uint64_t elapsed) {
    if (elapsed >= UINT64_MAX - base)
        nx_gd_timer1_park(live, NX_ERROR_EXHAUSTED);
    return base + elapsed;
}

/** \brief Account one latched update only after its acknowledgement is proven.
 */
static inline void nx_gd_timer1_interrupt(volatile bool* live,
                                          volatile uint64_t* base,
                                          uint64_t period) {
    if (*live && timer_interrupt_flag_get(TIMER1, TIMER_INT_FLAG_UP) != RESET) {
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_FLAG_UP);
        nx_arch_dsb();
        if ((TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U)
            nx_gd_timer1_park(live, NX_ERROR_IO);
        *base = nx_gd_timer1_extend(live, *base, period);
    }
    nx_arch_dsb();
}

/** \brief Snapshot under the owner's IRQ mask without consuming the update.
 * \note A wrap after the first read requires a fresh low word. The selected
 *       period is at most 2^32 ticks, so period plus CNT fits in 64 bits.
 */
static inline uint64_t nx_gd_timer1_snapshot(volatile bool* live, uint64_t base,
                                             uint64_t period) {
    uint64_t elapsed = timer_counter_read(TIMER1);
    if ((TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U)
        elapsed = period + timer_counter_read(TIMER1);
    return nx_gd_timer1_extend(live, base, elapsed);
}

#endif /* NEXUS_GD32_TIMEBASE_TIMER1_H */
