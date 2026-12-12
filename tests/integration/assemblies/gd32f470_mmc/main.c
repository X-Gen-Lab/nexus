/**
 * \file            main.c
 * \brief           Read one sector through the exact MMC software reference.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint32_t s_sector[128];

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_block_port_t* const media =
        nx_factory_block_ref(NX_BLOCK_REF_MEDIA);
    if (!media || nx_block_port_state(media) != NX_BLOCK_STOPPED ||
        nx_block_port_geometry(media) != NULL)
        return 2;

    nx_time_us_t deadline;
    if (nx_deadline_finite_after(nx_time_now_us(), 2000000U, &deadline) !=
            NX_SUCCESS ||
        nx_block_port_activate(media, deadline) != NX_SUCCESS) {
        (void)nx_platform_stop();
        return 3;
    }
    const nx_block_io_result_t result =
        nx_block_port_read(media, 0U, s_sector, sizeof(s_sector), 1U, deadline);
    const nx_result_t stopped = nx_platform_stop();
    return stopped == NX_SUCCESS && result.result == NX_SUCCESS &&
                   result.completed_blocks == 1U
               ? 0
               : 4;
}
