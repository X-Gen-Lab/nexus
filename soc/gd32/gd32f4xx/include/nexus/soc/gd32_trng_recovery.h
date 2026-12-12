/**
 * \file            gd32_trng_recovery.h
 * \brief           Recover a faulted GD32 hardware random source
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_TRNG_RECOVERY_H
#define NEXUS_GD32_TRNG_RECOVERY_H
#include "nexus/io/entropy.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief Service a reported clock or seed error on the serialized owner task.
 * An active clock error returns BUSY until CK48M and HCLK are healthy. A seed
 * fault restarts the generator and withholds the next word. A clock-only fault
 * preserves the previous comparison word. Continuous-test or ownership faults
 * require stop and prepare. No data is returned by this operation.
 */
nx_result_t nx_gd32_trng_recover(const nx_entropy_port_t* port);
#ifdef __cplusplus
}
#endif
#endif
