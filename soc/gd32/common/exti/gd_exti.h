/**
 * \file gd_exti.h
 * \brief Statically selected GD32 external interrupt ports.
 * \author Nexus Team
 */
#ifndef NX_GD_EXTI_H
#define NX_GD_EXTI_H
#include "exti_ring.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t gpio;
    nx_exti_event_t* storage;
    size_t capacity;
    nx_exti_edge_t edge;
    uint8_t gpio_index, line, priority, pull;
} nx_gd_exti_config_t;
typedef struct {
    const nx_gd_exti_config_t* config;
    nx_exti_ring_t ring;
    uint32_t saved_mode, saved_pull, saved_mux;
    bool saved, line_owned, live;
} nx_gd_exti_state_t;
nx_result_t nx_gd_exti_admit(nx_gd_exti_state_t* state,
                             const nx_gd_exti_config_t* config);
nx_result_t nx_gd_exti_prepare(nx_gd_exti_state_t* state,
                               const nx_gd_exti_config_t* config);
nx_result_t nx_gd_exti_close(nx_gd_exti_state_t* state);
void nx_gd_exti_dispatch(nx_gd_exti_state_t* const* ports, size_t count,
                         uint32_t mask);
nx_result_t nx_gd_exti_stop(void* context);
nx_result_t nx_gd_exti_read(void* context, nx_exti_event_t* events,
                            size_t capacity, size_t* count);
nx_result_t nx_gd_exti_level(const void* context, bool* high);
extern const nx_exti_ops_t nx_gd_exti_ops;
#ifdef __cplusplus
}
#endif
#endif
