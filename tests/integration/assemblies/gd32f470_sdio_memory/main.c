/**
 * \file            main.c
 * \brief           Public bounded memory face without automatic media access
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/block.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_block_port_t* media = nx_factory_block_ref(NX_BLOCK_REF_MEDIA);
    const bool not_probed = nx_block_port_state(media) == NX_BLOCK_STOPPED &&
                            nx_block_port_geometry(media) == NULL;
    const nx_block_async_port_t* async =
        nx_factory_block_async_ref(NX_BLOCK_REF_MEDIA);
    if (async != NULL)
        nx_block_async_service(async);
    /* Product code explicitly chooses activation, data and writable LBAs.
     * This software link consumer never writes an unknown physical card. */
    return nx_platform_stop() == NX_SUCCESS && not_probed ? 0 : 2;
}
