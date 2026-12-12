/**
 * \file            main.c
 * \brief           Checksum a header and payload with one hardware reset
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/soc/gd32_crc_blocks.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    static const uint32_t header = 0x01234567U, payload = 0x89abcdefU;
    const nx_gd_crc_block_t blocks[] = {{&header, sizeof(header)},
                                        {&payload, sizeof(payload)}};
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_crc_port_t* crc = nx_factory_crc_ref(NX_CRC_REF_CHECKSUM);
    uint32_t value = 0U;
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (result == NX_SUCCESS)
        result = nx_gd_crc_compute_blocks(crc, blocks, 2U, deadline, &value);
    const nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS && value == 0x09eede06U
               ? 0
               : 2;
}
