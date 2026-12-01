/**
 * \file            gd_crc.h
 * \brief           Private GD32 fixed-polynomial word CRC owner
 * \author          Nexus Team
 */
#ifndef NX_GD_CRC_H
#define NX_GD_CRC_H
#include "nexus/io/crc.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool live;
    bool gate_owned;
} nx_gd_crc_state_t;
extern const nx_crc_ops_t nx_gd_crc_ops;

/** \brief Acquire a clock receipt in a privileged unmasked task once the
 *         selected monotonic domain is live. IO retains the receipt for close.
 */
nx_result_t nx_gd_crc_prepare(nx_gd_crc_state_t* state);
/** \brief After all calls have joined, restore only this owner's clock gate.
 * \note A failed release retains the gate receipt for a task-context retry.
 */
nx_result_t nx_gd_crc_close(nx_gd_crc_state_t* state);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD_CRC_H */
