/**
 * \file            gpio.h
 * \brief           Private GD32F403 PF0 push-pull GPIO owner
 * \author          Nexus Team
 */
#ifndef NX_GD403_GPIO_H
#define NX_GD403_GPIO_H

#include "gd32f403_gpio.h"
#include "nexus/io/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t registers;
    uint32_t mask;
    uint32_t initial;
} nx_gd403_gpio_config_t;

typedef struct {
    const nx_gd403_gpio_config_t* config;
    uint32_t saved_mode;
    uint32_t saved_output;
    bool gate_owned;
    bool pins_saved;
    bool ready;
} nx_gd403_gpio_state_t;

extern const nx_gpio_ops_t nx_gd403_gpio_ops;

/** \brief Validate immutable PF0 metadata in an unmasked privileged task.
 * \note Rejection leaves the zero-initialized owner and hardware untouched.
 */
nx_result_t nx_gd403_gpio_admit(nx_gd403_gpio_state_t* state,
                                const nx_gd403_gpio_config_t* config);
/** \brief Acquire the PF0 bank clock and enable a verified push-pull output.
 * \note One privileged lifecycle owner. Failed readback retains the receipt
 *       for close. Only successful preparation enables public port access.
 */
nx_result_t nx_gd403_gpio_prepare(nx_gd403_gpio_state_t* state,
                                  const nx_gd403_gpio_config_t* config);
/** \brief Restore PF0 and its incoming gate after task/IRQ users have joined.
 * \note BUSY or IO retains restoration state for a privileged task to retry.
 */
nx_result_t nx_gd403_gpio_close(nx_gd403_gpio_state_t* state);

#ifdef __cplusplus
}
#endif
#endif /* NX_GD403_GPIO_H */
