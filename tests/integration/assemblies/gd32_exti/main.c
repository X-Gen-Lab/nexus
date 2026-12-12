/**
 * \file            main.c
 * \brief           Observe two GPIO lines on the same external interrupt vector
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/exti.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    nx_platform_start_result_t run = nx_platform_start();
    if (run.primary != NX_SUCCESS || run.cleanup != NX_SUCCESS)
        return 1;
    const nx_exti_port_t* a = nx_factory_exti_ref(NX_EXTI_REF_FIRST);
    const nx_exti_port_t* b = nx_factory_exti_ref(NX_EXTI_REF_SECOND);
    bool high = false;
    nx_exti_event_t sample;
    size_t count = 0U;
    if (nx_exti_port_level(a, &high) != NX_SUCCESS ||
        nx_exti_port_stop(a) != NX_SUCCESS)
        return 2;
    nx_result_t received = nx_exti_port_read(b, &sample, 1U, &count);
    if ((received != NX_SUCCESS && received != NX_ERROR_EMPTY) ||
        nx_exti_port_level(b, &high) != NX_SUCCESS)
        return 3;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
}
