/**
 * \file            gpio.h
 * \brief           Private GD32F403 bonded GPIO owners
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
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
    uint32_t output_type;
} nx_gd403_gpio_config_t;

typedef struct {
    uint32_t registers;
    uint32_t mask;
    uint32_t pull;
} nx_gd403_gpio_input_config_t;

typedef struct {
    const void* config;
    uint32_t registers;
    uint32_t mask;
    uint32_t shift;
    uint8_t bank;
    bool input;
    uint32_t saved_mode;
    uint32_t saved_output;
    bool pins_saved;
    bool ready;
} nx_gd403_gpio_state_t;

#ifdef NX_GD403_GPIO_PORT_MASK
bool nx_gd403_gpio_banks_held(void);
nx_result_t nx_gd403_gpio_banks_acquire(void);
nx_result_t nx_gd403_gpio_banks_release(void);
#endif
extern const nx_gpio_ops_t nx_gd403_gpio_ops;
extern const nx_gpio_ops_t nx_gd403_gpio_input_ops;
nx_result_t
nx_gd403_gpio_input_admit(nx_gd403_gpio_state_t* state,
                          const nx_gd403_gpio_input_config_t* config);
nx_result_t
nx_gd403_gpio_input_prepare(nx_gd403_gpio_state_t* state,
                            const nx_gd403_gpio_input_config_t* config);

/** \brief Validate bonded output metadata in an unmasked privileged task.
 * \note Rejection leaves the zero-initialized owner and hardware untouched.
 */
nx_result_t nx_gd403_gpio_admit(nx_gd403_gpio_state_t* state,
                                const nx_gd403_gpio_config_t* config);
/** \brief Acquire the port clock and enable a verified push-pull output.
 * \note One privileged lifecycle owner. Failed readback retains the receipt
 *       for close. Only successful preparation enables public port access.
 */
nx_result_t nx_gd403_gpio_prepare(nx_gd403_gpio_state_t* state,
                                  const nx_gd403_gpio_config_t* config);
/** \brief Restore the pad and its incoming gate after task/IRQ users have
 * joined. \note BUSY or IO retains restoration state for a privileged task to
 * retry.
 */
nx_result_t nx_gd403_gpio_close(nx_gd403_gpio_state_t* state);

#ifdef __cplusplus
}
#endif
#endif /* NX_GD403_GPIO_H */
