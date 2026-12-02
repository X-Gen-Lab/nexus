/**
 * \file            main.c
 * \brief           Compile an independent watchdog public consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/watchdog.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Test the selected public face while keeping board reset observable.
 */
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_watchdog_port_t* watchdog =
        nx_factory_watchdog_ref(NX_WATCHDOG_REF_SUPERVISOR);
    nx_watchdog_state_t state;
    if (nx_watchdog_port_enable(watchdog, 100000U, false, &state) !=
            NX_SUCCESS ||
        !state.enabled || !state.irreversible || state.minimum_timeout_us == 0U)
        return 2;
    for (unsigned attempt = 0U; attempt < 20000U; ++attempt) {
        const nx_result_t result = nx_watchdog_port_feed(watchdog);
        if (result == NX_SUCCESS)
            return nx_platform_stop() == NX_ERROR_UNSUPPORTED ? 0 : 3;
        if (result != NX_ERROR_STATE)
            break;
    }
    return 4;
}
