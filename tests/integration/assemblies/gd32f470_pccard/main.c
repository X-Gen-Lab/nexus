/** \file main.c
 * \brief Explicit SanDisk CF activation, first and last LBA reads, and
 * shutdown. \author Nexus Team
 * shutdown. \version 1.0.0
 * shutdown. \date 2026-12-01
 * shutdown. \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/block.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static _Alignas(4) uint8_t sector[512];
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_block_port_t* port = nx_factory_block_ref(NX_BLOCK_REF_MEDIA);
    nx_time_us_t end;
    bool ok = nx_deadline_finite_after(nx_time_now_us(), 1500000, &end) ==
                  NX_SUCCESS &&
              nx_block_port_activate(port, end) == NX_SUCCESS;
    const nx_block_geometry_t* g = nx_block_port_geometry(port);
    ok = ok && g && !g->writable && g->block_count == 250880 &&
         g->block_bytes == sizeof(sector);
    for (unsigned i = 0; ok && i < 2; ++i) {
        uint64_t lba = i ? g->block_count - 1U : 0;
        nx_block_io_result_t r =
            nx_block_port_read(port, lba, sector, sizeof sector, 1, end);
        ok = r.result == NX_SUCCESS && r.completed_blocks == 1;
    }
    ok = ok && nx_block_port_sync(port, end) == NX_SUCCESS;
    if (nx_deadline_finite_after(nx_time_now_us(), 1000000, &end) !=
            NX_SUCCESS ||
        nx_block_port_stop(port, end) != NX_SUCCESS)
        return 2;
    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 3;
}
