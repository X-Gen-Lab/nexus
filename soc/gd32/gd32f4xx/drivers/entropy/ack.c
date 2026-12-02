/**
 * \file            ack.c
 * \brief           Selectively acknowledge the GD32 TRNG write-zero latches
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_entropy.h"
#include "gd32f4xx_trng.h"
void nx_gd32_trng_ack(uint32_t flags) {
    /* Writing one preserves the other W0C latch even if hardware sets it
     * between observing STAT and acknowledging the selected cause. */
    TRNG_STAT = (TRNG_STAT_SEIF | TRNG_STAT_CEIF) & ~flags;
}
