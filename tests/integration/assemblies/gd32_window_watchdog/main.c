/** \file main.c
 * \brief Exercise the exact window watchdog without starting its counter
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
#if defined(APP_WINDOW_WARNING)
#include "nexus/soc/gd32_wwdgt_warning.h"
#endif
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_watchdog_port_t* w =
        nx_factory_watchdog_ref(NX_WATCHDOG_REF_WINDOW);
    nx_watchdog_state_t current;
    uint32_t causes = nx_reset_cause();
    (void)causes;
    bool ok =
        nx_watchdog_port_state(w, &current) == NX_SUCCESS && !current.enabled &&
        nx_watchdog_port_enable(w, 0U, false, &current) == NX_ERROR_INVALID &&
        nx_watchdog_port_feed(w) == NX_ERROR_STATE;
#if defined(APP_WINDOW_WARNING)
    bool seen = false;
    ok = ok && nx_gd32_wwdgt_warning_take(w, &seen) == NX_ERROR_STATE;
#endif
    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 2;
}
