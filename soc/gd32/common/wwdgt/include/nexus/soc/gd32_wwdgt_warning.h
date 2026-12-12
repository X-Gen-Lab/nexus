/**
 * \file gd32_wwdgt_warning.h
 * \brief Consume a selected window-watchdog early-warning event
 * \author Nexus Team
 */
#ifndef NEXUS_GD32_WWDGT_WARNING_H
#define NEXUS_GD32_WWDGT_WARNING_H
#include "nexus/io/watchdog.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Consume the IRQ's RAM latch during this boot. The ISR never feeds.
 * A delayed task may reset before it observes the warning. After reset query
 * nx_reset_cause for NX_RESET_WWDG. An unavailable clock or IRQ leaves the
 * latch and output unchanged. Requires the window-early-warning mode.
 */
nx_result_t nx_gd32_wwdgt_warning_take(const nx_watchdog_port_t* port,
                                       bool* observed);
#ifdef __cplusplus
}
#endif
#endif
