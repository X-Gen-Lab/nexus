/**
 * \file            scalar.c
 * \brief           Standalone IDF application with a scalar CRC.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/algorithms/crc.h"

static volatile uint32_t checksum;

/** \brief Exercise the linked scalar implementation. */
void app_main(void) {
    uint32_t state = nx_crc32_iso_hdlc.initial;
    uint32_t finished;
    if (nx_crc_update(&nx_crc32_iso_hdlc, "123456789", 9, &state) ==
            NX_SUCCESS &&
        nx_crc_finish(&nx_crc32_iso_hdlc, state, &finished) == NX_SUCCESS) {
        checksum = finished;
    }
}
