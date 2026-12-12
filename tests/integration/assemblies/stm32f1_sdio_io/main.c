/**
 * \file            main.c
 * \brief           Consume the typed F103ZE SD I/O function-card port.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/block.h"
#include "nexus/io/sdio_io.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_sdio_io_port_t* control =
        nx_factory_sdio_io_ref(NX_BLOCK_REF_MEDIA);
    nx_time_us_t deadline;
    nx_sdio_io_info_t info;
    nx_sdio_io_limits_t limits;
#if defined(FIXTURE_MAX_BLOCK_BYTES)
    const nx_result_t limit_result = nx_sdio_io_limits(control, &limits);
    const bool reviewed =
        limit_result == NX_SUCCESS && limits.max_blocks == FIXTURE_MAX_BLOCKS &&
        limits.max_block_bytes == FIXTURE_MAX_BLOCK_BYTES &&
        limits.buffer_alignment == 4U &&
        limits.unit_bytes_multiple == FIXTURE_UNIT_BYTES_MULTIPLE &&
        limits.power_of_two_block_bytes && limits.power_of_two_byte_bytes;
#endif
    bool discovered = false;
    if (nx_deadline_finite_after(nx_time_now_us(), 1500000U, &deadline) ==
            NX_SUCCESS &&
        nx_block_port_geometry(nx_factory_block_ref(NX_BLOCK_REF_MEDIA)) ==
            NULL &&
#if defined(FIXTURE_MAX_BLOCK_BYTES)
        reviewed &&
#else
        nx_sdio_io_limits(control, &limits) == NX_ERROR_UNSUPPORTED &&
#endif
        nx_sdio_io_activate(control, deadline) == NX_SUCCESS)
        discovered =
            nx_sdio_io_inspect(control, &info, deadline) == NX_SUCCESS &&
            info.function_count != 0U && !info.memory_present;

    if (nx_deadline_finite_after(nx_time_now_us(), 1000000U, &deadline) !=
            NX_SUCCESS ||
        nx_sdio_io_stop(control, deadline) != NX_SUCCESS)
        return 2;
    return nx_platform_stop() == NX_SUCCESS && discovered ? 0 : 3;
}
