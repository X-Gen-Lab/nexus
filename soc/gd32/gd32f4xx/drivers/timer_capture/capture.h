/**
 * \file capture.h
 * \brief TIMER3 CH0 capture on PB6 with a caller-borrowed ring.
 * \author Nexus Team
 */
#ifndef NX_GD32_TIMER_CAPTURE_H
#define NX_GD32_TIMER_CAPTURE_H
#include "drivers/timer_input/timer_input.h"
#include "timer_capture/controller.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_timer_capture_controller_t capture;
    nx_gd_timer_input_lease_t lease;
} nx_gd_capture_t;
nx_result_t nx_gd_capture_prepare(nx_gd_capture_t* p,
                                  const nx_timer_capture_config_t* config,
                                  uint8_t priority);
nx_result_t nx_gd_capture_close(nx_gd_capture_t* p);
void nx_gd_capture_irq(nx_gd_capture_t* p);
extern const nx_timer_capture_ops_t nx_gd_capture_ops;
#ifdef __cplusplus
}
#endif
#endif
