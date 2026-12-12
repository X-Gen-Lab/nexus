/**
 * \file            main.c
 * \brief           Public static SDIO function host and copied profile facts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/sdio_io.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_sdio_io_port_t* io = nx_factory_sdio_io_ref(NX_BLOCK_REF_MEDIA);
    const nx_block_port_t* media = nx_factory_block_ref(NX_BLOCK_REF_MEDIA);
    const bool lifecycle_only =
        nx_block_port_state(media) == NX_BLOCK_STOPPED &&
        nx_block_port_geometry(media) == NULL;
    nx_sdio_io_limits_t limits;
    nx_result_t result = nx_sdio_io_limits(io, &limits);
    const bool valid =
        result == NX_ERROR_UNSUPPORTED ||
        (result == NX_SUCCESS && limits.max_blocks == 1U &&
         limits.unit_bytes_multiple == 4U && limits.power_of_two_block_bytes &&
         limits.power_of_two_byte_bytes);
    /* This software consumer does not discover, write or qualify a card. */
    return nx_platform_stop() == NX_SUCCESS && valid && lifecycle_only ? 0 : 2;
}
