/**
 * \file            assembly.c
 * \brief           Full generated hosted resource acquisition and withdrawal.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nx_idf_bindings.h"
#include "sdkconfig.h"

#if CONFIG_ESP_MAIN_TASK_AFFINITY_NO_AFFINITY
#error "Hosted shutdown must execute on the acquiring CPU"
#endif

static nx_lifecycle_state_t observation;

/** \brief Observe the actual primary and cleanup results. */
void app_main(void) {
    (void)nx_idf_attach();
    (void)nx_idf_detach();
    (void)nx_idf_snapshot(&observation);
}
