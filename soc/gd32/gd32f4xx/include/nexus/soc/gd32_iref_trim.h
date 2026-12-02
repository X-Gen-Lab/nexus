/**
 * \file            gd32_iref_trim.h
 * \brief           GD32 current reference digital precision trim
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_GD32_IREF_TRIM_H
#define NEXUS_GD32_IREF_TRIM_H
#include "nexus/io/current_ref.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief Write the five-bit CPT code and verify its digital readback.
 * \param[in] port Prepared GD32 current reference. Serialize with set and stop.
 * \param[in] code Raw value 0 through 31; 15 is the peripheral reset setting.
 * \return BUSY while output is enabled, INVALID for an out-of-range code,
 * UNSUPPORTED for another provider, or a context, state or hardware error.
 * Close restores the initial trim. Actual output requires external measurement.
 */
nx_result_t nx_gd32_iref_trim_write(const nx_current_ref_port_t* port,
                                    uint32_t code);
/** \brief Read the disabled reference's digital CPT code; publish on success.
 */
nx_result_t nx_gd32_iref_trim_read(const nx_current_ref_port_t* port,
                                   uint32_t* code);
#ifdef __cplusplus
}
#endif
#endif
