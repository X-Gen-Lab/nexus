/**
 * \file            main.c
 * \brief           Link the opt-in F103RB first-fault record
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"

#if defined(NX_F103RB_FAULT_REFERENCE)
#include "nexus/io/watchdog.h"
#include "nexus/soc/stm32f103rb_fault.h"

static nx_fault_record_t sample;
static uint32_t stack_probe[8];

/** \brief Exercise observation from a known-good C execution path. */
static bool check_record(void) {
    const uint32_t reason = 42U;
    if (nx_stm32f103rb_fault_capture(&sample, 1U, reason, 0U) != NX_SUCCESS ||
        nx_stm32f103rb_fault_capture(&sample, 2U, 0U, 0U) != NX_ERROR_BUSY) {
        return false;
    }
    const uint32_t causes = nx_reset_cause();
    nx_reset_record_t boot;
    if (nx_reset_record_read(&sample, causes, &boot) != NX_SUCCESS ||
        boot.reset_causes != causes || !boot.has_fault ||
        boot.fault.sequence != 1U || boot.fault.reason != reason ||
        nx_fault_record_ack(&sample, 1U) != NX_SUCCESS)
        return false;

    /* A Thread call has no actual exception frame, despite numeric bounds. */
    const uintptr_t start = (uintptr_t)stack_probe;
    const nx_stm32f103rb_fault_stack_t stack = {start, start,
                                                start + sizeof(stack_probe)};
    return nx_stm32f103rb_fault_capture_stacked(&sample, 2U, reason,
                                                UINT32_C(0xfffffff9),
                                                stack) == NX_SUCCESS &&
           nx_fault_record_read(&sample, &boot.fault) == NX_SUCCESS &&
           boot.fault.sequence == 2U &&
           boot.fault.flags == NX_FAULT_STATUS_VALID;
}
#endif

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
#if defined(NX_F103RB_FAULT_REFERENCE)
    if (!check_record()) {
        return 2;
    }
#endif
    return nx_platform_stop() == NX_SUCCESS ? 0 : 3;
}
