/**
 * \file            gd32f470_ctc.h
 * \brief           F470 IRC48M calibration from a commissioned LXTAL crystal
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F470_CTC_H
#define NX_GD32F470_CTC_H
#include "nexus/core/platform_lifecycle.h"
#include "nexus/core/time.h"
#ifdef __cplusplus
extern "C" {
#endif

/** \brief One fresh hardware capture relative to the installed 32768 Hz
 * crystal. */
typedef struct {
    uint16_t capture_cycles;
    uint8_t trim;
    bool counting_up;
} nx_gd32f470_ctc_capture_t;

/** \brief Start automatic trim with a running external crystal and idle IRC48M.
 */
nx_platform_start_result_t nx_gd32f470_ctc_start(void);
/**
 * \brief Collect a fresh CKOK capture before a finite TIMER1 deadline.
 * \note A warning or hardware error returns IO. EREF alone cannot publish a
 * sample. The output is written only on success. The error threshold belongs
 * to the selected hardware comparator and its running external reference.
 */
nx_result_t nx_gd32f470_ctc_capture(nx_time_us_t deadline,
                                    nx_gd32f470_ctc_capture_t* sample);
/** \brief Stop the counter, restore trim and release the exclusively owned
 * IRC48M. */
nx_result_t nx_gd32f470_ctc_stop(void);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F470_CTC_H */
