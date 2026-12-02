/**
 * \file encoder.h
 * \brief TIMER4 quadrature position on PA0 and PA1.
 * \author Nexus Team
 */
#ifndef NX_GD32_ENCODER_H
#define NX_GD32_ENCODER_H
#include "drivers/timer_input/timer_input.h"
#include "nexus/io/encoder.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_encoder_mode_t mode;
    uint8_t filter_a, filter_b;
    bool invert_a, invert_b;
} nx_gd_encoder_config_t;
typedef struct {
    nx_gd_timer_input_lease_t lease;
    const nx_gd_encoder_config_t* config;
    bool ready;
} nx_gd_encoder_t;
nx_result_t nx_gd_encoder_prepare(nx_gd_encoder_t* p,
                                  const nx_gd_encoder_config_t* cfg);
nx_result_t nx_gd_encoder_close(nx_gd_encoder_t* p);
extern const nx_encoder_ops_t nx_gd_encoder_ops;
#ifdef __cplusplus
}
#endif
#endif
