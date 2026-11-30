/**
 * \file            lowpower.c
 * \brief           Measured tick suppression with bounded catch-up
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/os/lowpower.h"
#include "FreeRTOS.h"
#include "nexus/arch/arch.h"
#include "nexus/arch/sleep.h"
#include "task.h"
#include <stddef.h>

__attribute__((weak)) const nx_freertos_lowpower_port_t*
nx_freertos_lowpower_port(void) {
    return NULL;
}

__attribute__((weak)) bool
nx_freertos_try_stop_idle(uint32_t expected_idle_ticks) {
    (void)expected_idle_ticks;
    return false;
}

#if configUSE_TICKLESS_IDLE != 0
_Static_assert(configTICK_RATE_HZ > 0 && 1000000u % configTICK_RATE_HZ == 0,
               "The tickless clock requires exact microsecond tick periods");

/** \brief Keep all timer effects behind a complete explicit implementation. */
static bool lowpower_port_valid(const nx_freertos_lowpower_port_t* port) {
    return port != NULL && port->now_us != NULL && port->pause_tick != NULL &&
           port->arm_deadline != NULL && port->disarm != NULL &&
           port->resume_tick != NULL;
}

/** \brief Reconcile elapsed ticks before committing a live SysTick phase. */
static void reconcile_wake(const nx_freertos_lowpower_port_t* port,
                           nx_freertos_tick_snapshot_t snapshot,
                           uint32_t expected, uint32_t period_us) {
    /* Keep a bounded gap between the final sample and the reload writes.
     * An unrelated wake can arrive arbitrarily close to a tick boundary. */
    const uint32_t guard_us = period_us / 4U < 16U ? period_us / 4U : 16U;
    uint64_t accounted = 0U;
    uint64_t previous = snapshot.time_us;
    for (unsigned poll = 0U; poll < 128U; ++poll) {
        const uint64_t now = port->now_us(port->context);
        configASSERT(now >= previous);
        previous = now;
        const uint64_t elapsed = now - snapshot.time_us;
        configASSERT(elapsed <= UINT64_MAX - snapshot.phase_us);
        const uint64_t phase = elapsed + snapshot.phase_us;
        const uint64_t due = phase / period_us;
        const uint32_t remaining = period_us - (uint32_t)(phase % period_us);
        configASSERT(due <= (uint64_t)expected + NX_FREERTOS_LATE_TICK_BUDGET);
        configASSERT(now <= UINT64_MAX - remaining);

        if (due == accounted) {
            if (remaining > guard_us) {
                port->resume_tick(port->context, now + remaining);
                return;
            }
            continue;
        }

        /* Step only before the earliest possible unblock. Every tick at or
         * after that boundary stays pending in the real suspended kernel. */
        const uint64_t step_to = due < expected ? due : expected - 1U;
        if (step_to > accounted) {
            vTaskStepTick((TickType_t)(step_to - accounted));
            accounted = step_to;
        }
        while (accounted < due) {
            (void)xTaskIncrementTick();
            ++accounted;
        }
        /* Accounting itself can cross the next tick. Observe again before
         * programming SysTick, without double-stepping or inventing time. */
    }
    configASSERT(false);
    for (;;) {
    }
}
#endif

void nx_freertos_suppress_ticks_and_sleep(uint32_t expected_idle_ticks) {
#if configUSE_TICKLESS_IDLE != 0
    if (nx_freertos_try_stop_idle(expected_idle_ticks))
        return;
    const nx_freertos_lowpower_port_t* port = nx_freertos_lowpower_port();
    if (!lowpower_port_valid(port) || expected_idle_ticks < 2u) {
        return;
    }
    if (!nx_arch_is_privileged() || nx_arch_exception_number() != 0) {
        return;
    }
    nx_arch_irq_masks_t masks = nx_arch_irq_masks();
    if (masks.primask != 0 || masks.basepri != 0 || masks.faultmask != 0) {
        return;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (eTaskConfirmSleepModeStatus() == eAbortSleep) {
        nx_arch_irq_restore(saved);
        return;
    }
    nx_freertos_tick_snapshot_t snapshot;
    if (port->pause_tick(port->context, &snapshot) != NX_SUCCESS) {
        nx_arch_irq_restore(saved);
        return;
    }
    const uint32_t period_us = 1000000u / configTICK_RATE_HZ;
    /* A broken clock/phase contract cannot be repaired by inventing a tick
     * epoch. Keep masks held and use the maintained fail-stop instead. */
    configASSERT(snapshot.phase_us < period_us);
    uint64_t idle_us =
        (uint64_t)expected_idle_ticks * period_us - snapshot.phase_us;
    configASSERT(snapshot.time_us <= UINT64_MAX - idle_us);
    uint64_t deadline_us = snapshot.time_us + idle_us;
    if (port->arm_deadline(port->context, deadline_us) == NX_SUCCESS) {
        (void)nx_arch_wait_for_interrupt();
        port->disarm(port->context);
    }
    reconcile_wake(port, snapshot, expected_idle_ticks, period_us);
    nx_arch_irq_restore(saved);
#else
    (void)expected_idle_ticks;
#endif
}
